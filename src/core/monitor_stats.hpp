#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace meshmon {
// An event belongs to exactly one bucket in each rolling series. A bucket
// represents elapsed device time, so clock corrections cannot move counts.
template<size_t N, uint32_t Seconds>
class EventSeries {
public:
    void advance(uint32_t seconds) {
        const auto next = seconds / Seconds;
        if (next <= slot_) return;
        if (next - slot_ >= N) counts_ = {};
        else for (auto slot = slot_; slot < next;) counts_[++slot % N] = 0;
        slot_ = next;
    }
    void add(uint32_t seconds) {
        advance(seconds);
        const auto bucket = seconds / Seconds;
        if (slot_ - bucket < N) ++counts_[bucket % N];
    }
    auto ordered() const {
        std::array<uint32_t, N> values{};
        for (size_t i = 0; i < N; ++i) values[i] = counts_[(slot_ + i + 1) % N];
        return values;
    }
private:
    uint32_t slot_ = 0;
    std::array<uint32_t, N> counts_{};
};

struct MonitorStats {
    std::array<uint32_t, 16> types{};
    EventSeries<12, 300> hour;
    EventSeries<24, 3600> day;
    void event(uint8_t type, uint32_t seconds) {
        ++types[type];
        hour.add(seconds);
        day.add(seconds);
    }
};
}
