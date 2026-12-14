#include "wifi_diagnostics.hpp"

#include "core/mqtt.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet_chksum.h"
#include "lwip/prot/icmp.h"
#include "sdkconfig.h"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <string_view>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace live::netdiag {
namespace {
constexpr char fixed_broker[] = "92.33.253.119";
constexpr int64_t tcp_timeout_us = 5'000'000, ping_timeout_us = 1'000'000;
constexpr char commands[] = "net ping | net dns | net tcp";

enum class Probe { Ping, Dns, Tcp };
struct Job {
    Probe probe;
    esp_netif_t* station;
};
Job job;
std::atomic<bool> busy{false};

struct Socket {
    const int fd;
    ~Socket() { if (fd >= 0) close(fd); }
};

int64_t elapsed_us(int64_t start) { return esp_timer_get_time() - start; }

bool nonblocking(int fd, const char* probe, int64_t start) {
    if (fd < 0) {
        const int error = errno;
        ESP_LOGI(tag, "%s socket ret=%d errno=%d elapsed_us=%" PRId64, probe, fd, error, elapsed_us(start));
        return false;
    }
    const int result = fcntl(fd, F_SETFL, O_NONBLOCK);
    if (result < 0) {
        const int error = errno;
        ESP_LOGI(tag, "%s fcntl ret=%d errno=%d elapsed_us=%" PRId64, probe, result, error, elapsed_us(start));
    }
    return result == 0;
}

int wait_socket(int fd, bool write, int64_t deadline) {
    const int64_t remaining = deadline - esp_timer_get_time();
    if (remaining <= 0) return 0;
    timeval timeout{static_cast<time_t>(remaining / 1'000'000), static_cast<suseconds_t>(remaining % 1'000'000)};
    fd_set ready, errors;
    FD_ZERO(&ready);
    FD_ZERO(&errors);
    FD_SET(fd, &ready);
    FD_SET(fd, &errors);
    return select(fd + 1, write ? nullptr : &ready, write ? &ready : nullptr, &errors, &timeout);
}

void ping_gateway(esp_netif_t* station) {
    const auto started = esp_timer_get_time();
    esp_netif_ip_info_t ip{};
    const auto result = station ? esp_netif_get_ip_info(station, &ip) : ESP_ERR_INVALID_STATE;
    if (result != ESP_OK || !esp_netif_is_netif_up(station) || !ip.gw.addr) {
        ESP_LOGI(tag, "PING no active IPv4 gateway ip_info_ret=%s elapsed_us=%" PRId64,
                 esp_err_to_name(result), elapsed_us(started));
        return;
    }
    sockaddr_in gateway{};
    gateway.sin_family = AF_INET;
    gateway.sin_addr.s_addr = ip.gw.addr;
    ESP_LOGI(tag, "PING gateway=" IPSTR " count=3 timeout_ms=%" PRId64, IP2STR(&ip.gw), ping_timeout_us / 1000);

    const Socket sock{socket(AF_INET, SOCK_RAW, IPPROTO_ICMP)};
    if (!nonblocking(sock.fd, "PING", started)) return;
    const auto id = htons(static_cast<uint16_t>(started));
    unsigned replies = 0;
    for (unsigned seq = 1; seq <= 3; ++seq) {
        struct {
            icmp_echo_hdr header;
            uint8_t payload[32];
        } request{};
        request.header.type = ICMP_ECHO;
        request.header.id = id;
        request.header.seqno = htons(seq);
        request.header.chksum = inet_chksum(&request, sizeof request);

        const auto start = esp_timer_get_time();
        const auto sent = sendto(sock.fd, &request, sizeof request, 0,
                                 reinterpret_cast<const sockaddr*>(&gateway), sizeof gateway);
        const int send_error = sent < 0 ? errno : 0;
        if (sent != static_cast<ssize_t>(sizeof request)) {
            ESP_LOGI(tag, "PING seq=%u sendto ret=%d errno=%d elapsed_us=%" PRId64,
                     seq, static_cast<int>(sent), send_error, elapsed_us(start));
            continue;
        }

        const auto deadline = start + ping_timeout_us;
        while (true) {
            const int ready = wait_socket(sock.fd, false, deadline);
            if (ready <= 0) {
                const int error = ready < 0 ? errno : 0;
                ESP_LOGI(tag, "PING seq=%u %s sendto_ret=%d select_ret=%d errno=%d elapsed_us=%" PRId64,
                         seq, ready == 0 ? "timeout" : "failed", static_cast<int>(sent), ready, error, elapsed_us(start));
                break;
            }
            uint8_t packet[128];
            sockaddr_in source{};
            socklen_t source_size = sizeof source;
            const auto received = recvfrom(sock.fd, packet, sizeof packet, 0,
                                          reinterpret_cast<sockaddr*>(&source), &source_size);
            if (received < 0) {
                const int error = errno;
                if (error == EAGAIN || error == EWOULDBLOCK) continue;
                ESP_LOGI(tag, "PING seq=%u sendto_ret=%d recvfrom_ret=%d errno=%d elapsed_us=%" PRId64,
                         seq, static_cast<int>(sent), static_cast<int>(received), error, elapsed_us(start));
                break;
            }
            // lwIP raw IPv4 sockets include the variable-length IP header in replies.
            if (received < 20 || source.sin_addr.s_addr != gateway.sin_addr.s_addr) continue;
            const unsigned header_size = (packet[0] & 15) * 4;
            icmp_echo_hdr reply{};
            if ((packet[0] >> 4) != 4 || header_size < 20 ||
                header_size + sizeof reply > static_cast<unsigned>(received)) continue;
            std::memcpy(&reply, packet + header_size, sizeof reply);
            if (reply.type != ICMP_ER || reply.id != id || reply.seqno != request.header.seqno) continue;
            ++replies;
            ESP_LOGI(tag, "PING seq=%u reply sendto_ret=%d recvfrom_ret=%d errno=0 elapsed_us=%" PRId64,
                     seq, static_cast<int>(sent), static_cast<int>(received), elapsed_us(start));
            break;
        }
    }
    ESP_LOGI(tag, "PING finished replies=%u/3 elapsed_us=%" PRId64, replies, elapsed_us(started));
}

bool resolve_broker(in_addr& first) {
    const auto start = esp_timer_get_time();
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    errno = 0;
    const int result = getaddrinfo(meshmon::mqtt_host, nullptr, &hints, &addresses);
    const int error = errno;
    ESP_LOGI(tag, "DNS host=%s getaddrinfo_ret=%d errno=%d elapsed_us=%" PRId64,
             meshmon::mqtt_host, result, error, elapsed_us(start));
    if (result != 0) return false;

    unsigned count = 0;
    for (auto item = addresses; item; item = item->ai_next) {
        if (item->ai_family != AF_INET || !item->ai_addr || item->ai_addrlen < sizeof(sockaddr_in)) continue;
        const auto& address = reinterpret_cast<const sockaddr_in*>(item->ai_addr)->sin_addr;
        if (!count) first = address;
        char text[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &address, text, sizeof text);
        ESP_LOGI(tag, "DNS IPv4[%u]=%s", ++count, text);
    }
    if (addresses) freeaddrinfo(addresses);
    if (!count) ESP_LOGI(tag, "DNS no IPv4 result");
    return count != 0;
}

void tcp_connect(const char* source, in_addr address) {
    char text[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &address, text, sizeof text);
    ESP_LOGI(tag, "TCP %s ip=%s port=%d timeout_ms=%" PRId64,
             source, text, meshmon::mqtt_port, tcp_timeout_us / 1000);
    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = htons(meshmon::mqtt_port);
    peer.sin_addr = address;

    const auto opened = esp_timer_get_time();
    const Socket sock{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    if (!nonblocking(sock.fd, "TCP", opened)) return;
    const auto start = esp_timer_get_time();
    const int result = connect(sock.fd, reinterpret_cast<const sockaddr*>(&peer), sizeof peer);
    const int error = result < 0 ? errno : 0;
    ESP_LOGI(tag, "TCP %s connect ret=%d errno=%d elapsed_us=%" PRId64, source, result, error, elapsed_us(start));
    if (result == 0 || error != EINPROGRESS) return;

    const int ready = wait_socket(sock.fd, true, start + tcp_timeout_us);
    const int wait_error = ready < 0 ? errno : 0;
    ESP_LOGI(tag, "TCP %s select ret=%d errno=%d elapsed_us=%" PRId64 "%s",
             source, ready, wait_error, elapsed_us(start), ready == 0 ? " timeout" : "");
    if (ready <= 0) return;
    int socket_error = 0;
    socklen_t size = sizeof socket_error;
    const int status = getsockopt(sock.fd, SOL_SOCKET, SO_ERROR, &socket_error, &size);
    const int status_error = status < 0 ? errno : 0;
    ESP_LOGI(tag, "TCP %s getsockopt ret=%d errno=%d so_error=%d elapsed_us=%" PRId64,
             source, status, status_error, status == 0 ? socket_error : -1, elapsed_us(start));
}

void run(void*) {
    const auto [probe, station] = job;
    const auto start = esp_timer_get_time();
    switch (probe) {
    case Probe::Ping:
        ping_gateway(station);
        break;
    case Probe::Dns: {
        in_addr unused{};
        resolve_broker(unused);
        break;
    }
    case Probe::Tcp: {
        in_addr fixed{}, resolved{};
        inet_pton(AF_INET, fixed_broker, &fixed);
        tcp_connect("fixed", fixed);
        if (resolve_broker(resolved)) tcp_connect("resolved", resolved);
        else ESP_LOGI(tag, "TCP resolved skipped (no IPv4 result)");
        break;
    }
    }
    ESP_LOGI(tag, "Network probe finished elapsed_us=%" PRId64, elapsed_us(start));
    busy.store(false, std::memory_order_release);
    vTaskDelete(nullptr);
}

void dispatch(std::string_view command, esp_netif_t* station) {
    Probe probe;
    if (command == "net ping") probe = Probe::Ping;
    else if (command == "net dns") probe = Probe::Dns;
    else if (command == "net tcp") probe = Probe::Tcp;
    else {
        ESP_LOGI(tag, "USB commands %s", commands);
        return;
    }
    if (!station) {
        ESP_LOGI(tag, "Network probe unavailable (WiFi station is not initialized)");
        return;
    }
    if (busy.exchange(true, std::memory_order_acq_rel)) {
        ESP_LOGI(tag, "Network probe busy. Retry when finished.");
        return;
    }
    job = {probe, station};
    if (xTaskCreate(run, "netprobe", 4096, nullptr, tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
        busy.store(false, std::memory_order_release);
        ESP_LOGW(tag, "Network probe could not allocate worker task");
    }
}

int open_console() {
    char path[16];
    std::snprintf(path, sizeof path, "/dev/uart/%d", CONFIG_ESP_CONSOLE_UART_NUM);
    const int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd >= 0) ESP_LOGI(tag, "USB commands %s", commands);
    else ESP_LOGW(tag, "USB console open failed errno=%d", errno);
    return fd;
}
} // namespace

void poll_console(esp_netif_t* station) {
    static const int fd = open_console();
    if (fd < 0) return;
    static char line[24];
    static size_t length = 0;
    static bool overflow = false;
    char input[32];
    const auto count = read(fd, input, sizeof input);
    for (int i = 0; i < count; ++i) {
        const char c = input[i];
        if (c == '\r' || c == '\n') {
            if (overflow) ESP_LOGI(tag, "USB command too long. Use %s", commands);
            else if (length) dispatch({line, length}, station);
            length = 0;
            overflow = false;
        } else if ((c == '\b' || c == 127) && length && !overflow) {
            --length;
        } else if (c >= ' ' && c <= '~') {
            if (length < sizeof line) line[length++] = c;
            else overflow = true;
        }
    }
}
} // namespace live::netdiag
