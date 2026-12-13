#pragma once

#include "core/mqtt.hpp"

#include "core/source.hpp"
#include "mosquitto_api.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>

namespace meshmon {

int64_t monotonic_ms();

class ReplaySource final : public Source {
public:
    ReplaySource(std::string path, double speed, bool loop);
    void start(int64_t now_ms) override;
    void stop() override;
    std::optional<Message> poll(int64_t now_ms) override;
    SourceState state() const override { return state_; }

private:
    void next(int64_t now_ms);
    const std::string path_;
    const double speed_;
    const bool loop_;
    std::ifstream input_;
    std::optional<Message> next_;
    std::optional<int64_t> capture_start_;
    int64_t play_start_ = 0, cycle_start_ = 0, pending_delay_ = 0, last_ = 0;
    SourceState state_ = SourceState::Off;
};

struct Broker {
    std::string host = mqtt_host;
    int port = mqtt_port;
    std::string ca_file;
    std::string user = mqtt_user;
    std::string password = mqtt_password;
};

class MqttSource final : public Source {
public:
    explicit MqttSource(Broker broker);
    ~MqttSource() override;
    void start(int64_t now_ms) override;
    void stop() override;
    std::optional<Message> poll(int64_t now_ms) override;
    SourceState state() const override { return state_.load(); }
    uint64_t dropped() const override { return dropped_.load(); }

private:
    void run();
    void receive(const mosquitto_message& message);
    const Broker broker_;
    std::atomic<SourceState> state_{SourceState::Off};
    std::atomic<uint64_t> dropped_{0};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Message> queue_;
    std::thread worker_;
    std::atomic<bool> enabled_{false}, closing_{false};
    bool initialized_ = false;
};

// HTTPS and the platform's CA store are enforced by curl. Run off the UI thread.
std::string fetch_registry();

} // namespace meshmon
