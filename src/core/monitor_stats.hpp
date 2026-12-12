#pragma once

#include <array>
#include <cstdint>

namespace meshmon {

struct MonitorStats {
    std::array<uint32_t, 16> types{};
    void event(uint8_t type) { ++types[type]; }

    void interrupt() { online_since_ = 0; }

    void sample(uint32_t utc, bool online, uint32_t losses) {
        if (!utc || utc < last_) {
            last_ = online_since_ = hour_ = day_ = 0;
            if (!utc) return;
        }
        const bool loss = losses != losses_;
        const bool continuous = online && online_since_ && utc - last_ <= 3 && !loss;
        advance(hour_, 300, utc, continuous, loss);
        advance(day_, 3600, utc, continuous, loss);
        if (!continuous) online_since_ = online ? utc : 0;
        last_ = utc;
        losses_ = losses;
    }

    bool complete(uint32_t slot, uint32_t step) const {
        const auto latest = last_ / step;
        return slot <= latest && latest - slot < 32 &&
               ((step == 300 ? hour_ : day_) & (uint32_t{1} << (latest - slot)));
    }

private:
    void advance(uint32_t& mask, uint32_t size, uint32_t utc, bool continuous, bool loss) {
        const auto next = utc / size, old = last_ / size;
        const auto delta = next - old;
        if (delta) {
            mask = delta >= 32 ? 0 : mask << delta;
            if (continuous && delta == 1 && online_since_ <= old * size) mask |= 2;
        }
        // A report still in the SD batch may belong to the preceding bucket.
        if (loss && utc % size <= 5) mask &= ~uint32_t{2};
    }

    uint32_t last_ = 0, online_since_ = 0, losses_ = 0, hour_ = 0, day_ = 0;
};

} // namespace meshmon
