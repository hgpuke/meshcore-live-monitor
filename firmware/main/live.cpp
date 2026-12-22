#include "live.hpp"
#include "memory.hpp"
#include "core/traffic.hpp"

#ifdef MESHMON_WIFI_DIAGNOSTICS
#include "wifi_diagnostics.hpp"
#define NET_LOG(...) ESP_LOGI(netdiag::tag, __VA_ARGS__)
#else
#define NET_LOG(...) do {} while (false)
#endif

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if !defined(CONFIG_MBEDTLS_HAVE_TIME_DATE) || !defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
#error "Use the etapp 2 sdkconfig with certificate bundle and certificate date checks"
#endif

#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace live {
namespace {
constexpr char wifi_file[] = "/sdcard/wifi.txt";
constexpr uint32_t retry_ms = 3000, suback_timeout_ms = 10'000;
enum class Link { Config, Connecting, Ready, Down, Error };
enum class Broker { Down, Connecting, Subscribing, Online };

std::atomic<Link> wifi{Link::Config};
std::atomic<Broker> broker{Broker::Down};
std::atomic<bool> time_ready{false};
std::atomic<uint32_t> link_generation{0}, mqtt_generation{0};
std::atomic<uint32_t> last_wifi_failure{0}, subscription_started{0}, reports{0};
std::atomic<uint32_t> filtered{0}, queue_full{0}, oversized{0}, malformed{0}, interrupted{0}, queue_peak{0};
std::atomic<bool> stopping{false};
esp_mqtt_client_handle_t client = nullptr; // Used by the app task only.
esp_netif_t* station = nullptr;
std::atomic<bool> disconnect_requested{false};
bool mqtt_paused = false;

// The MQTT callback runs on the client task. Fragment state lives there.
int subscribe_id = -1;
bool packet_pending = false;
bool message_pending = false;
int next_offset = 0;

constexpr size_t queue_size = 4;
struct Message {
    std::array<char, 256> topic;
    std::array<char, 1024> payload;
    size_t topic_size, payload_size;
    int64_t time_ms;
};
std::array<Message, queue_size> messages;
// The MQTT task publishes complete slots. The app releases a slot once its JSON has been read.
std::atomic<uint32_t> written{0}, read{0};

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

#ifdef MESHMON_WIFI_DIAGNOSTICS
std::atomic<uint32_t> wifi_attempt{0};
std::atomic<bool> sample_requested{true};
uint32_t mqtt_attempt = 0; // MQTT task only, including across client restarts.
bool mqtt_error_sampled = false;

const char* state_name(Link state) {
    constexpr const char* names[] = {"Config", "Connecting", "Ready", "Down", "Error"};
    return names[static_cast<unsigned>(state)];
}

const char* state_name(Broker state) {
    constexpr const char* names[] = {"Down", "Connecting", "Subscribing", "Online"};
    return names[static_cast<unsigned>(state)];
}

void on_netdiag(void*, esp_event_base_t base, int32_t event, void* data) {
    netdiag::event(station, base, event, data, wifi_attempt.load());
    if (base == IP_EVENT && event == IP_EVENT_STA_GOT_IP) sample_requested = true;
}

void poll_netdiag() {
    static uint32_t sampled_at = 0;
    constexpr auto interval_ms = 60'000;
    if (!station) return;
    const auto now = now_ms();
    if (!sample_requested.load() && now - sampled_at < interval_ms) return;
    sample_requested = false;
    sampled_at = now;
    NET_LOG("WiFi sample state=%s mqtt=%s time_ready=%d paused=%d generation=%" PRIu32,
            state_name(wifi.load()), state_name(broker.load()), time_ready.load(), stopping.load(), link_generation.load());
    netdiag::sample(station, "WiFi sample", wifi_attempt.load());
    // DNS getters run through the TCP/IP task. Keep them out of MQTT and Wi-Fi callbacks.
    netdiag::dns(station);
}

void sample_mqtt_network(const char* cause) {
    NET_LOG("MQTT %s attempt=%" PRIu32 " wifi=%s time_ready=%d paused=%d disconnect_pending=%d "
            "generation=%" PRIu32 "/%" PRIu32 " internal_free=%zu internal_largest=%zu internal_min=%zu",
            cause, mqtt_attempt, state_name(wifi.load()), time_ready.load(), stopping.load(), disconnect_requested.load(),
            mqtt_generation.load(), link_generation.load(), heap_caps_get_free_size(internal),
            heap_caps_get_largest_free_block(internal), heap_caps_get_minimum_free_size(internal));
    netdiag::sample(station, cause, mqtt_attempt);
}
#endif

template<class State>
void set_state(std::atomic<State>& state, State next, [[maybe_unused]] const char* layer,
               [[maybe_unused]] const char* cause) {
#ifdef MESHMON_WIFI_DIAGNOSTICS
    const auto previous = state.exchange(next);
    if (previous != next) NET_LOG("%s state %s -> %s cause=%s", layer, state_name(previous), state_name(next), cause);
#else
    state = next;
#endif
}

bool read_line(FILE* file, uint8_t* result, size_t capacity) {
    char line[67]; // Up to 64 bytes followed by CRLF and NUL.
    if (!std::fgets(line, sizeof line, file)) return false;
    size_t len = std::strlen(line);
    if (len && line[len - 1] == '\n') --len;
    else if (!std::feof(file)) return false;
    if (len && line[len - 1] == '\r') --len;
    if (len > capacity) return false;
    std::memcpy(result, line, len);
    return true;
}

bool load_wifi_flash(wifi_config_t& config) {
    if (nvs_flash_init_partition("wifi_cfg") != ESP_OK) return false;
    nvs_handle_t handle;
    if (nvs_open_from_partition("wifi_cfg", "meshmon_wifi", NVS_READONLY, &handle) != ESP_OK) return false;
    size_t ssid = sizeof config.sta.ssid, password = sizeof config.sta.password;
    const bool ok = nvs_get_blob(handle, "ssid", config.sta.ssid, &ssid) == ESP_OK && ssid && config.sta.ssid[0] &&
                    nvs_get_blob(handle, "password", config.sta.password, &password) == ESP_OK &&
                    (password == 1 || (password >= 8 && password <= 64));
    nvs_close(handle);
    return ok;
}

bool load_wifi(wifi_config_t& config) {
    if (board::flash_storage && load_wifi_flash(config)) return true;
    config = {};
    FILE* file = std::fopen(wifi_file, "r");
    if (!file) return false;
    const bool ok = read_line(file, config.sta.ssid, sizeof config.sta.ssid) &&
                    config.sta.ssid[0] &&
                    read_line(file, config.sta.password, sizeof config.sta.password);
    std::fclose(file);
    return ok;
}

void on_time(timeval*) {
    if (!time_ready.load()) {
        memory("NTP synchronized");
        time_ready = true;
    }
}

void on_wifi(void*, esp_event_base_t base, int32_t event, void* data) {
    const bool disconnected = base == WIFI_EVENT && event == WIFI_EVENT_STA_DISCONNECTED;
    const bool lost_ip = base == IP_EVENT && event == IP_EVENT_STA_LOST_IP && wifi == Link::Ready;
    if (disconnected || lost_ip) {
        ++link_generation;
        last_wifi_failure = now_ms();
        const char* cause = disconnected ? "STA_DISCONNECTED" : "STA_LOST_IP";
        set_state(wifi, Link::Down, "WiFi", cause);
        set_state(broker, Broker::Down, "MQTT", cause);
        if (disconnected) {
            ESP_LOGI(tag, "WiFi disconnected, reason=%u",
                     static_cast<unsigned>(static_cast<wifi_event_sta_disconnected_t*>(data)->reason));
        } else {
            ESP_LOGW(tag, "WiFi lost IPv4");
            [[maybe_unused]] const auto result = esp_wifi_disconnect();
            NET_LOG("WiFi disconnect requested by STA_LOST_IP result=%s", esp_err_to_name(result));
        }
        disconnect_requested = true;
    } else if (base == IP_EVENT && event == IP_EVENT_STA_GOT_IP) {
        if (wifi == Link::Ready) {
            NET_LOG("WiFi STA_GOT_IP while already Ready; no application state change");
            return;
        }
        ESP_LOGI(tag, "WiFi connected (IPv4)");
        memory("WiFi heap");
        if (!time_ready) {
            const auto result = esp_netif_sntp_start();
            if (result != ESP_OK) ESP_LOGE(tag, "NTP start: %s", esp_err_to_name(result));
        }
        set_state(wifi, Link::Ready, "WiFi", "STA_GOT_IP");
    }
}

bool current_link() {
    return wifi == Link::Ready && mqtt_generation == link_generation.load();
}

void log_packet_discard(std::string_view topic, std::string_view payload, const char* reason, int64_t rx_ms) {
    if (!diagnostics::enabled() || meshmon::topic_type(topic) != meshmon::Topic::Packets) return;
    // Diagnostic only. The accepted path still uses the JSON parser. This
    // extracts the usual raw field without allocating on the MQTT task.
    std::string_view raw;
    const auto key = payload.find("\"raw\"");
    if (key != payload.npos) {
        const auto colon = payload.find_first_not_of(" \t\r\n", key + 5);
        const auto quote = colon != payload.npos && payload[colon] == ':'
            ? payload.find_first_not_of(" \t\r\n", colon + 1) : payload.npos;
        if (quote != payload.npos && payload[quote] == '"') {
            const auto end = payload.find('"', quote + 1);
            if (end != payload.npos) raw = payload.substr(quote + 1, end - quote - 1);
        }
    }
    const auto hash = meshmon::wire_fingerprint(raw);
    const auto id = hash ? meshmon::hash_text(*hash) : "?";
    DIAG_LOG("MQTT received hash=%s rx_ms=%" PRId64 " topic=%.*s bytes=%zu outcome=%s",
             id.c_str(), rx_ms, int(topic.size()), topic.data(), payload.size(), reason);
    uint8_t header = 0;
    if (meshmon::packet_bytes(raw.substr(0, 2), &header, 1) && ((header >> 2) & 15) == 5)
        DIAG_LOG("Chat rejected hash=%s rx_ms=%" PRId64 " reason=%s", id.c_str(), rx_ms, reason);
}

void abandon_message() {
    if (message_pending) {
        ++interrupted;
        const auto& partial = messages[written.load(std::memory_order_relaxed) % queue_size];
        log_packet_discard({partial.topic.data(), partial.topic_size}, {partial.payload.data(), size_t(next_offset)},
                           "mqtt-interrupted", partial.time_ms);
    }
    packet_pending = message_pending = false;
}

void receive(const esp_mqtt_event_t& event) {
    const auto index = written.load(std::memory_order_relaxed);
    auto& message = messages[index % queue_size];
    if (event.current_data_offset == 0 && event.topic && event.topic_len > 0) {
        abandon_message();
        const auto ingress = esp_timer_get_time() / 1000;
        const std::string_view topic_name{event.topic, static_cast<size_t>(event.topic_len)};
        const auto discard = [&](const char* reason) {
            const std::string_view payload = event.data && event.data_len > 0
                ? std::string_view(event.data, event.data_len) : std::string_view{};
            log_packet_discard(topic_name, payload, reason, ingress);
        };
        if (event.topic_len > int(message.topic.size())) { ++oversized; discard("mqtt-topic-size"); return; }
        const auto topic = meshmon::topic_type(topic_name);
        packet_pending = topic == meshmon::Topic::Packets && !event.retain;
        if (!packet_pending && topic != meshmon::Topic::Status) { ++filtered; discard("mqtt-retained"); return; }
        if (event.total_data_len <= 0) {
            ++malformed;
            discard("mqtt-empty");
            packet_pending = false;
            return;
        }
        if (event.total_data_len > int(message.payload.size())) {
            ++oversized;
            discard("mqtt-payload-size");
        } else {
            if (topic == meshmon::Topic::Status && event.data && event.data_len == event.total_data_len) {
                const auto oldest = read.load(std::memory_order_acquire);
                for (auto slot = index; slot != oldest;) {
                    const auto& queued = messages[--slot % queue_size];
                    if (queued.topic_size != size_t(event.topic_len) ||
                        std::memcmp(queued.topic.data(), event.topic, queued.topic_size) != 0) continue;
                    if (queued.payload_size == size_t(event.data_len) &&
                        std::memcmp(queued.payload.data(), event.data, queued.payload_size) == 0) {
                        ++filtered;
                        return;
                    }
                    break;
                }
            }
            // Yield while the app is busy with an SD read or display update.
            const auto deadline = esp_timer_get_time() + 400'000;
            while (index - read.load(std::memory_order_acquire) >= queue_size && !stopping &&
                   esp_timer_get_time() < deadline) vTaskDelay(1);
            if (stopping) { ++interrupted; discard("mqtt-paused"); }
            else if (index - read.load(std::memory_order_acquire) >= queue_size) { ++queue_full; discard("mqtt-queue-full"); }
            else {
                message_pending = true;
                next_offset = 0;
                message.topic_size = event.topic_len;
                message.payload_size = event.total_data_len;
                message.time_ms = ingress;
                std::memcpy(message.topic.data(), event.topic, message.topic_size);
            }
        }
    }

    if (message_pending) {
        if (event.total_data_len != int(message.payload_size) || event.current_data_offset != next_offset ||
            event.data_len < 0 || event.data_len > int(message.payload_size) - next_offset ||
            (event.data_len && !event.data)) {
            ++malformed;
            log_packet_discard({message.topic.data(), message.topic_size}, {message.payload.data(), size_t(next_offset)},
                               "mqtt-fragment", message.time_ms);
            packet_pending = message_pending = false;
            return;
        }
        if (event.data_len) std::memcpy(message.payload.data() + next_offset, event.data, event.data_len);
        next_offset += event.data_len;
    }
    if (int64_t(event.current_data_offset) + event.data_len != event.total_data_len) return;
    if (packet_pending) ++reports;
    if (message_pending) {
        const auto depth = index + 1 - read.load(std::memory_order_acquire);
        if (depth > queue_peak) queue_peak = depth;
        written.store(index + 1, std::memory_order_release);
    }
    packet_pending = message_pending = false;
}

void on_mqtt(void*, esp_event_base_t, int32_t id, void* data) {
    const auto* event = static_cast<esp_mqtt_event_t*>(data);
    switch (id) {
    case MQTT_EVENT_BEFORE_CONNECT:
#ifdef MESHMON_WIFI_DIAGNOSTICS
        ++mqtt_attempt;
        mqtt_error_sampled = false;
#endif
        mqtt_generation = link_generation.load();
        NET_LOG("MQTT attempt=%" PRIu32 " before_connect wifi=%s generation=%" PRIu32,
                mqtt_attempt, state_name(wifi.load()), mqtt_generation.load());
        set_state(broker, Broker::Connecting, "MQTT", "BEFORE_CONNECT");
        break;
    case MQTT_EVENT_CONNECTED:
        NET_LOG("MQTT attempt=%" PRIu32 " TLS/CONNACK OK", mqtt_attempt);
        if (!current_link()) {
            NET_LOG("MQTT attempt=%" PRIu32 " connection ignored wifi=%s generation=%" PRIu32 "/%" PRIu32,
                    mqtt_attempt, state_name(wifi.load()), mqtt_generation.load(), link_generation.load());
            esp_mqtt_client_disconnect(event->client);
            break;
        }
        DIAG_LOG("MQTT/TLS connected");
        memory("MQTT/TLS heap");
        subscribe_id = esp_mqtt_client_subscribe(event->client, meshmon::mqtt_topic, 0);
        if (subscribe_id < 0) {
            ESP_LOGW(tag, "MQTT subscribe request failed");
            set_state(broker, Broker::Down, "MQTT", "subscribe request failed");
            esp_mqtt_client_disconnect(event->client);
        } else {
            subscription_started = now_ms();
            set_state(broker, Broker::Subscribing, "MQTT", "subscribe sent");
        }
        break;
    case MQTT_EVENT_SUBSCRIBED: {
        if (!current_link() || event->msg_id != subscribe_id) {
            NET_LOG("MQTT attempt=%" PRIu32 " SUBACK ignored msg_id=%d expected_id=%d wifi=%s generation=%" PRIu32 "/%" PRIu32,
                    mqtt_attempt, event->msg_id, subscribe_id, state_name(wifi.load()), mqtt_generation.load(),
                    link_generation.load());
            break;
        }
        const bool granted = event->data_len == 1 && event->data && event->data[0] == 0;
        auto expected = Broker::Subscribing;
        if (!broker.compare_exchange_strong(expected, granted ? Broker::Online : Broker::Down)) {
            NET_LOG("MQTT attempt=%" PRIu32 " SUBACK ignored state=%s", mqtt_attempt, state_name(expected));
            break;
        }
        NET_LOG("MQTT state Subscribing -> %s cause=SUBACK attempt=%" PRIu32, granted ? "Online" : "Down", mqtt_attempt);
        if (granted) {
            ESP_LOGI(tag, "MQTT/TLS subscribed");
            memory("MQTT subscription confirmed");
        } else {
            ESP_LOGW(tag, "MQTT subscription refused");
            esp_mqtt_client_disconnect(event->client);
        }
        break;
    }
    case MQTT_EVENT_DATA:
        if (current_link() && (broker == Broker::Online || broker == Broker::Subscribing)) {
            receive(*event);
        } else if (event->current_data_offset == 0 && event->topic && event->topic_len > 0) {
            const std::string_view topic{event->topic, static_cast<size_t>(event->topic_len)};
            if (meshmon::topic_type(topic) != meshmon::Topic::Packets) break;
            ++interrupted;
            const std::string_view payload = event->data && event->data_len > 0
                ? std::string_view(event->data, event->data_len) : std::string_view{};
            log_packet_discard(topic, payload, "mqtt-link-state", esp_timer_get_time() / 1000);
        }
        break;
    case MQTT_EVENT_DISCONNECTED:
        abandon_message();
        set_state(broker, Broker::Down, "MQTT", "DISCONNECTED");
        ESP_LOGI(tag, "MQTT disconnected");
#ifdef MESHMON_WIFI_DIAGNOSTICS
        // Keepalive failures can raise DISCONNECTED without a preceding ERROR.
        if (!mqtt_error_sampled) sample_mqtt_network("DISCONNECTED");
#endif
        break;
    case MQTT_EVENT_ERROR:
        set_state(broker, Broker::Down, "MQTT", "ERROR");
        if (const auto* error = event->error_handle) {
            ESP_LOGW(tag, "MQTT error: type=%d connack=%d tls=0x%x stack=0x%x verify=0x%x errno=%d",
                     error->error_type, error->connect_return_code, error->esp_tls_last_esp_err,
                     error->esp_tls_stack_err, error->esp_tls_cert_verify_flags, error->esp_transport_sock_errno);
        }
#ifdef MESHMON_WIFI_DIAGNOSTICS
        sample_mqtt_network("ERROR");
        mqtt_error_sampled = true;
#endif
        break;
    default:
        break;
    }
}

bool start_mqtt() {
    esp_mqtt_client_config_t config{};
    config.broker.address.hostname = meshmon::mqtt_host;
    config.broker.address.transport = MQTT_TRANSPORT_OVER_SSL;
    config.broker.address.port = meshmon::mqtt_port;
    config.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
    config.credentials.username = meshmon::mqtt_user;
    config.credentials.authentication.password = meshmon::mqtt_password;
    config.session.protocol_ver = MQTT_PROTOCOL_V_3_1_1;
    config.session.keepalive = 30;
    config.network.reconnect_timeout_ms = retry_ms;
    config.network.timeout_ms = 5000;
    config.buffer.size = 2048;
    auto mqtt = esp_mqtt_client_init(&config);
    if (!mqtt) {
        NET_LOG("MQTT client init failed");
        return false;
    }
    auto result = esp_mqtt_client_register_event(mqtt, MQTT_EVENT_ANY, on_mqtt, nullptr);
    if (result == ESP_OK) result = esp_mqtt_client_start(mqtt);
    if (result == ESP_OK) {
        client = mqtt;
        return true;
    }
    ESP_LOGE(tag, "MQTT start: %s", esp_err_to_name(result));
    esp_mqtt_client_destroy(mqtt);
    return false;
}

esp_err_t init_wifi(wifi_config_t& config) {
    esp_err_t result = nvs_flash_init();
    if (result == ESP_OK) result = esp_netif_init();
    if (result == ESP_OK) result = esp_event_loop_create_default();
    if (result != ESP_OK) return result;
    station = esp_netif_create_default_wifi_sta();
    if (!station) return ESP_ERR_NO_MEM;

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.start = false;
    sntp.wait_for_sync = false;
    sntp.sync_cb = on_time;
    result = esp_netif_sntp_init(&sntp);
    if (result != ESP_OK) return result;

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    result = esp_wifi_init(&init);
    if (result == ESP_OK) result = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (result == ESP_OK) result = esp_wifi_set_mode(WIFI_MODE_STA);
    if (result == ESP_OK) result = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (result == ESP_OK) result = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_wifi, nullptr);
    if (result == ESP_OK) result = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, nullptr);
    if (result == ESP_OK) result = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_wifi, nullptr);
#ifdef MESHMON_WIFI_DIAGNOSTICS
    if (result == ESP_OK) {
        NET_LOG("WiFi diagnostics active, sample interval=60 s");
        const auto wifi_observer = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_netdiag, nullptr);
        const auto ip_observer = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_netdiag, nullptr);
        if (wifi_observer != ESP_OK || ip_observer != ESP_OK)
            ESP_LOGW(netdiag::tag, "Event observer registration WiFi=%s IP=%s",
                     esp_err_to_name(wifi_observer), esp_err_to_name(ip_observer));
    }
#endif
    if (result == ESP_OK) result = esp_wifi_start();
    return result;
}

void connect_wifi() {
#ifdef MESHMON_WIFI_DIAGNOSTICS
    const auto attempt = ++wifi_attempt;
    NET_LOG("WiFi attempt=%" PRIu32 " esp_wifi_connect start", attempt);
#endif
    set_state(wifi, Link::Connecting, "WiFi", "connect request");
    const auto result = esp_wifi_connect();
    NET_LOG("WiFi attempt=%" PRIu32 " esp_wifi_connect result=%s", attempt, esp_err_to_name(result));
    if (result != ESP_OK) {
        ESP_LOGW(tag, "WiFi connect: %s", esp_err_to_name(result));
        last_wifi_failure = now_ms();
        set_state(wifi, Link::Down, "WiFi", "connect request failed");
    }
}
} // namespace

void start() {
    wifi_config_t config{};
    if (!load_wifi(config)) {
        ESP_LOGW(tag, "Missing or invalid %s", board::flash_storage ? "WiFi settings in wifi_cfg or /sdcard/wifi.txt" : wifi_file);
        return;
    }
    const auto result = init_wifi(config);
    if (result != ESP_OK) {
        set_state(wifi, Link::Error, "WiFi", "init failed");
        ESP_LOGE(tag, "WiFi init: %s", esp_err_to_name(result));
        memory("WiFi init failed");
        return;
    }
    connect_wifi();
}

void pause_mqtt(bool paused) {
    if (mqtt_paused != paused) NET_LOG("MQTT pause=%d", paused);
    mqtt_paused = paused;
    stopping = paused;
    if (!paused) return;
    if (client) {
        esp_mqtt_client_destroy(client);  // Stops and joins the MQTT task, then releases TLS.
        client = nullptr;
    }
    set_state(broker, Broker::Down, "MQTT", "paused by app");
    abandon_message();
}

bool tls_ready() { return wifi == Link::Ready && time_ready; }
bool mqtt_online() { return current_link() && broker == Broker::Online; }

bool ip_address(char* text, size_t capacity) {
    esp_netif_ip_info_t info{};
    if (!station || wifi != Link::Ready || esp_netif_get_ip_info(station, &info) != ESP_OK || !info.ip.addr) {
        return false;
    }
    const int length = std::snprintf(text, capacity, IPSTR, IP2STR(&info.ip));
    return length > 0 && static_cast<size_t>(length) < capacity;
}

Status poll() {
    static uint32_t last_mqtt_failure = 0;
    static bool mqtt_start_failed = false;
    if (disconnect_requested.exchange(false) && client) {
        [[maybe_unused]] const auto result = esp_mqtt_client_disconnect(client);
        NET_LOG("MQTT disconnect requested by app after link loss result=%s", esp_err_to_name(result));
    }
    if (wifi == Link::Down) {
        const auto failure = last_wifi_failure.load();
        if (now_ms() - failure >= retry_ms) connect_wifi();
    }

    const char* wifi_text = "WiFi config";
    const char* mqtt_text = "MQTT av";
    switch (wifi.load()) {
    case Link::Config: break;
    case Link::Error: wifi_text = "WiFi fel"; break;
    case Link::Down: wifi_text = "WiFi nere"; break;
    case Link::Connecting: wifi_text = "WiFi ansl."; break;
    case Link::Ready:
        wifi_text = "WiFi OK";
        if (mqtt_paused) { mqtt_text = "MQTT paus"; break; }
        if (!time_ready) {
            mqtt_text = "MQTT: NTP";
            break;
        }
        if (!client && (!mqtt_start_failed || now_ms() - last_mqtt_failure >= retry_ms)) {
            mqtt_start_failed = !start_mqtt();
            last_mqtt_failure = now_ms();
            if (mqtt_start_failed) memory("MQTT start failed");
        }
        mqtt_text = "MQTT nere";
        if (current_link()) {
            auto state = broker.load();
            const auto sent = subscription_started.load();
            if (state == Broker::Subscribing && now_ms() - sent >= suback_timeout_ms) {
                if (broker.compare_exchange_strong(state, Broker::Down)) {
                    NET_LOG("MQTT state Subscribing -> Down cause=SUBACK timeout");
                    ESP_LOGW(tag, "MQTT SUBACK timeout");
                    esp_mqtt_client_disconnect(client);
                }
            }
            switch (broker.load()) {
            case Broker::Down: break;
            case Broker::Connecting: mqtt_text = "MQTT: TLS"; break;
            case Broker::Subscribing: mqtt_text = "MQTT: SUB"; break;
            case Broker::Online: mqtt_text = "MQTT OK"; break;
            }
        }
        break;
    }
#ifdef MESHMON_WIFI_DIAGNOSTICS
    netdiag::poll_console(station);
    poll_netdiag();
#endif
    return {wifi_text, mqtt_text, reports, filtered, queue_full, oversized, malformed, interrupted, queue_peak};
}

bool drain_one(meshmon::Traffic& traffic) {
    const auto index = read.load(std::memory_order_relaxed);
    if (index == written.load(std::memory_order_acquire)) return false;
    const auto& message = messages[index % queue_size];
    const std::string_view topic{message.topic.data(), message.topic_size};
    const std::string_view payload{message.payload.data(), message.payload_size};
    traffic.ingest(topic, payload, message.time_ms, [](auto received_topic, auto received_payload, auto time_ms, bool valid) {
        if (!valid) log_packet_discard(received_topic, received_payload, "json-or-wire", time_ms);
        // Only the app writes read. Avoid an atomic read-modify-write.
        read.store(read.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    });
    return true;
}

} // namespace live
