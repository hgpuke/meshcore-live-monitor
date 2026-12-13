#include "sources.hpp"
#include "core/json_fields.hpp"
#include "core/packet.hpp"
#include "core/traffic.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace meshmon {
namespace {
constexpr size_t max_message = max_mqtt_payload;
constexpr size_t mqtt_queue = 48;

std::optional<int64_t> timestamp(const std::string& value) {
    std::istringstream input(value);
    std::tm date{};
    input >> std::get_time(&date, "%Y-%m-%dT%H:%M:%S");
    if (input.fail()) return {};
    int millis = 0;
    if (input.peek() == '.') {
        input.get();
        int place = 100;
        while (input.peek() >= '0' && input.peek() <= '9') {
            millis += (input.get() - '0') * place;
            place /= 10;
        }
    }
    const auto zone = input.get();
    int offset = 0;
    if (zone == '+' || zone == '-') {
        std::string digits;
        for (char c; input.get(c);) if (c != ':') digits += c;
        if (digits.size() != 4 ||
            !std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; })) return {};
        const int hours = std::stoi(digits.substr(0, 2)), minutes = std::stoi(digits.substr(2));
        if (hours > 23 || minutes > 59) return {};
        offset = (zone == '-' ? -1 : 1) * (60 * hours + minutes) * 60;
    } else if (zone != 'Z') {
        return {};
    }
    return (static_cast<int64_t>(timegm(&date)) - offset) * 1000 + millis;
}
} // namespace

int64_t monotonic_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

ReplaySource::ReplaySource(std::string path, double speed, bool loop)
    : path_(std::move(path)), speed_(speed), loop_(loop) {}

void ReplaySource::start(int64_t now_ms) {
    stop();
    play_start_ = now_ms;
    cycle_start_ = last_ = 0;
    input_.open(path_);
    state_ = input_ ? SourceState::Replay : SourceState::Error;
}

void ReplaySource::stop() {
    input_.close();
    input_.clear();
    capture_start_.reset();
    next_.reset();
    state_ = SourceState::Off;
}

void ReplaySource::next(int64_t now_ms) {
    std::array<char, max_message + 1024> line{};
    // Yield to the renderer if a damaged file contains many consecutive bad lines.
    for (int attempt = 0; attempt < 32; ++attempt) {
        if (!input_.getline(line.data(), line.size())) {
            if (!input_.eof() && input_.fail() && !input_.bad()) {
                input_.clear();
                input_.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
                continue;
            }
            if (input_.eof() && loop_ && capture_start_) {
                input_.clear();
                input_.seekg(0);
                capture_start_.reset();
                cycle_start_ = last_ + Traffic::event_window_ms + 1;
                play_start_ = now_ms;
                continue;
            }
            state_ = input_.bad() ? SourceState::Error : SourceState::Finished;
            return;
        }
        const auto record = Json::parse(line.data(), nullptr, false);
        const auto time = timestamp(string_field(record, "tst"));
        auto topic = string_field(record, "topic");
        if (!time || topic_type(topic) == Topic::Other) continue;
        const auto& content = field(record, "payload");
        if (!content.is_string() && !content.is_object()) continue;
        if (!capture_start_) capture_start_ = *time;
        pending_delay_ = std::max(last_ - cycle_start_, *time - *capture_start_);
        last_ = cycle_start_ + pending_delay_;
        next_ = Message{std::move(topic), content.is_string() ? content.get<std::string>() : content.dump(), last_};
        return;
    }
}

std::optional<Message> ReplaySource::poll(int64_t now_ms) {
    if (state_ != SourceState::Replay) return {};
    if (!next_) next(now_ms);
    if (!next_ || (speed_ > 0 && double(now_ms - play_start_) * speed_ < double(pending_delay_))) return {};
    auto result = std::move(next_);
    next_.reset();
    return result;
}

MqttSource::MqttSource(Broker broker) : broker_(std::move(broker)) {
    initialized_ = mosquitto_lib_init() == 0;
}

MqttSource::~MqttSource() {
    closing_ = true;
    changed_.notify_all();
    if (worker_.joinable()) worker_.join();
    if (initialized_) mosquitto_lib_cleanup();
}

void MqttSource::start(int64_t) {
    dropped_ = 0;
    if (!initialized_) {
        state_ = SourceState::Error;
        return;
    }
    state_ = SourceState::Connecting;
    enabled_ = true;
    if (!worker_.joinable()) worker_ = std::thread(&MqttSource::run, this);
    changed_.notify_all();
}

void MqttSource::stop() {
    enabled_ = false;
    state_ = SourceState::Off;
    {
        std::lock_guard lock(mutex_);
        queue_.clear();
    }
    changed_.notify_all();
}

std::optional<Message> MqttSource::poll(int64_t) {
    std::lock_guard lock(mutex_);
    if (queue_.empty()) return {};
    auto result = std::move(queue_.front());
    queue_.pop_front();
    return result;
}

void MqttSource::receive(const mosquitto_message& message) {
    if (!message.topic || !message.payload || message.payloadlen <= 0 ||
        message.payloadlen > int(max_message) || topic_type(message.topic) == Topic::Other) return;
    // Status and neighbor snapshots can be retained. Old packet reports are not live traffic.
    if (message.retain && topic_type(message.topic) == Topic::Packets) return;
    std::lock_guard lock(mutex_);
    if (!enabled_) return;
    if (queue_.size() == mqtt_queue) {
        ++dropped_;
        queue_.pop_front();
    }
    queue_.push_back({message.topic, std::string(static_cast<const char*>(message.payload),
                                                message.payloadlen), monotonic_ms()});
}

void MqttSource::run() {
    using namespace std::chrono_literals;
    while (!closing_) {
        {
            std::unique_lock lock(mutex_);
            changed_.wait_for(lock, 250ms, [&] { return enabled_ || closing_; });
        }
        if (!enabled_ || closing_) continue;
        state_ = SourceState::Connecting;
        auto* instance = mosquitto_new(nullptr, true, this);
        if (!instance) {
            state_ = SourceState::Error;
            break;
        }
        mosquitto_connect_callback_set(instance, [](mosquitto* client, void* userdata, int rc) {
            auto& self = *static_cast<MqttSource*>(userdata);
            if (rc != 0 || !self.enabled_ || mosquitto_subscribe(client, nullptr, mqtt_topic, 0) != 0) {
                mosquitto_disconnect(client);
            }
        });
        mosquitto_subscribe_callback_set(instance, [](mosquitto* client, void* userdata, int, int n, const int* qos) {
            auto& self = *static_cast<MqttSource*>(userdata);
            if (self.enabled_ && n > 0 && qos[0] < 128) self.state_ = SourceState::Subscribed;
            else mosquitto_disconnect(client);
        });
        mosquitto_message_callback_set(instance, [](mosquitto*, void* userdata, const mosquitto_message* message) {
            static_cast<MqttSource*>(userdata)->receive(*message);
        });
        int rc = mosquitto_username_pw_set(instance, broker_.user.c_str(), broker_.password.c_str());
        // The default verifies against the OS CA store, including the broker's hostname.
        if (rc == 0) rc = mosquitto_tls_set(instance,
            broker_.ca_file.empty() ? nullptr : broker_.ca_file.c_str(),
            broker_.ca_file.empty() ? "/etc/ssl/certs" : nullptr, nullptr, nullptr, nullptr);
        if (rc == 0) rc = mosquitto_connect(instance, broker_.host.c_str(), broker_.port, 30);
        while (rc == 0 && enabled_ && !closing_) rc = mosquitto_loop(instance, 200, 1);
        mosquitto_disconnect(instance);
        mosquitto_destroy(instance);
        if (!enabled_ || closing_) continue;
        state_ = SourceState::Disconnected;
        if (rc != 0) std::cerr << "MQTT " << mosquitto_strerror(rc) << '\n';
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, 3s, [&] { return !enabled_ || closing_; });
    }
}

std::string fetch_registry() {
    constexpr size_t limit = 1024 * 1024;
    FILE* pipe = popen(
        "curl -fsS --proto '=https' --max-time 12 --max-filesize 1048576 "
        "'https://meshcore.meshat.se/api/nodes?region=LPI&limit=500'", "r");
    if (!pipe) return {};
    std::string json;
    std::array<char, 4096> block{};
    size_t read = 0;
    while ((read = std::fread(block.data(), 1, block.size(), pipe)) != 0) {
        if (json.size() + read > limit) break;
        json.append(block.data(), read);
    }
    const auto status = pclose(pipe);
    if (status != 0 || read) return {};
    return json;
}

} // namespace meshmon
