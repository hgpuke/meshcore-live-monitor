#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <sys/stat.h>
#include <type_traits>

namespace history {

// The active and previous segment contain fixed-size, CRC-protected rows.
// Flash uses LittleFS replacement rename; FAT requires removing the old name.
template<class Row, size_t MaxBatch, class Platform>
class Log {
    static_assert(std::is_trivially_copyable_v<Row>);
public:
    void start(const char* active, const char* old, size_t limit, size_t batch, bool atomic_replace) {
        active_path_ = active;
        old_path_ = old;
        limit_ = limit;
        batch_ = batch;
        atomic_replace_ = atomic_replace;
        active_count_ = count(active_path_);
        old_count_ = count(old_path_);
        base_ = 1 + old_count_;
    }
    uint32_t begin() const { return base_ - old_count_; }
    uint32_t end() const { return base_ + active_count_ + queued_; }
    bool rotated() const { return base_ > 1; }
    bool pending() const { return queued_ != 0; }
    bool batch_ready() const { return queued_ && (queued_ == batch_ || active_count_ + queued_ >= limit_); }
    bool push(const Row& row) {
        if (!active_path_) return false;
        if (queued_ == batch_) { Platform::storage_error(); return false; }
        auto& queued = queue_[queued_++];
        queued = row;
        queued.crc = checksum(queued);
        return true;
    }
    void flush(void (*on_saved)(const Row&) = nullptr) {
        while (queued_) {
            if (active_count_ == limit_ && !rotate()) { Platform::storage_error(); return; }
            const auto count = std::min<size_t>(queued_, limit_ - active_count_);
            FILE* file = std::fopen(active_path_, "r+b");
            if (!file && errno == ENOENT) file = std::fopen(active_path_, "w+b");
            if (!file) { Platform::storage_error(); return; }
            const auto wrote = std::fseek(file, active_count_ * sizeof(Row), SEEK_SET) == 0
                             ? std::fwrite(queue_.data(), sizeof(Row), count, file) : 0;
            const bool synced = std::fclose(file) == 0;
            if (!synced || wrote != count) { Platform::storage_error(); return; }
            if (on_saved) {
                for (size_t i = 0; i < count; ++i) on_saved(queue_[i]);
            }
            active_count_ += count;
            queued_ -= count;
            std::move(queue_.begin() + count, queue_.begin() + count + queued_, queue_.begin());
        }
    }
    bool get(uint32_t sequence, Row& row) const {
        bool found = false;
        scan(sequence, false, 1, [&](uint32_t, const Row& value) { row = value; found = true; return false; });
        return found;
    }
    template<class Visitor>
    bool scan(uint32_t& seq, bool older, size_t steps, Visitor visit, int64_t deadline = INT64_MAX,
              uint32_t floor = 0, uint32_t ceiling = UINT32_MAX) const {
        FILE* file = nullptr;
        const char* opened = nullptr;
        Row value;
        bool ok = true;
        floor = std::max(floor, begin());
        ceiling = std::min(ceiling, end());
        while (steps-- && seq >= floor && seq < ceiling && Platform::now() < deadline) {
            const auto position = seq;
            if (older) --seq;
            else ++seq;
            const auto pending_base = base_ + active_count_;
            if (position >= pending_base) {
                if (!visit(position, queue_[position - pending_base])) break;
                continue;
            }
            const bool old = position < base_;
            const char* path = old ? old_path_ : active_path_;
            if (opened != path) {
                if (file) std::fclose(file);
                file = std::fopen(path, "rb");
                opened = path;
            }
            const auto index = position - (old ? begin() : base_);
            if (!file || std::fseek(file, index * sizeof(Row), SEEK_SET) != 0 ||
                std::fread(&value, sizeof value, 1, file) != 1 || checksum(value) != value.crc) {
                ok = false;
            } else if (!visit(position, value)) break;
        }
        if (file) std::fclose(file);
        return ok;
    }
private:
    static uint32_t checksum(const Row& row) {
        return Platform::crc32(0, reinterpret_cast<const uint8_t*>(&row) + sizeof row.crc, sizeof row - sizeof row.crc);
    }
    uint32_t count(const char* path) const {
        struct stat info{};
        if (stat(path, &info) != 0 || info.st_size < 0) return 0;
        return std::min<size_t>(info.st_size / sizeof(Row), limit_);
    }
    bool rotate() {
        if (!atomic_replace_) {
            if (std::remove(old_path_) != 0 && errno != ENOENT) return false;
            old_count_ = 0;
        }
        if (std::rename(active_path_, old_path_) != 0) return false;
        old_count_ = active_count_;
        base_ += active_count_;
        active_count_ = 0;
        return true;
    }
    const char* active_path_ = nullptr;
    const char* old_path_ = nullptr;
    size_t limit_ = 0, batch_ = MaxBatch;
    bool atomic_replace_ = false;
    std::array<Row, MaxBatch> queue_{};
    uint32_t base_ = 1, active_count_ = 0, old_count_ = 0, queued_ = 0;
};

} // namespace history
