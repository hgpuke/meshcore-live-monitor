#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace meshmon {

struct Message {
    std::string topic;
    std::string payload;
    int64_t time_ms;
};

enum class SourceState { Replay, Finished, Off, Connecting, Subscribed, Disconnected, Error };

class Source {
public:
    virtual ~Source() = default;
    virtual void start(int64_t now_ms) = 0;
    virtual void stop() = 0;
    virtual std::optional<Message> poll(int64_t now_ms) = 0;
    virtual SourceState state() const = 0;
    virtual uint64_t dropped() const { return 0; }
};

} // namespace meshmon
