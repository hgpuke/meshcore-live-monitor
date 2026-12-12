#include "history.hpp"
#include "memory.hpp"

#include "esp_random.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <sys/stat.h>
#include <type_traits>

namespace history {
namespace {
constexpr int64_t flush_interval = 5000;
uint32_t boot, failed;
bool mounted;
int64_t last_flush;
std::array<PacketHash, 64> seen_chat;
size_t seen_count, seen_cursor;

void storage_error() {
    if (++failed == 1) ESP_LOGW(tag, "SD history write failed");
}

template<class Row, size_t Limit, size_t Batch>
class Log {
    static_assert(std::is_trivially_copyable_v<Row>);
public:
    Log(const char* active, const char* old) : active_path_(active), old_path_(old) {}
    void start() {
        active_count_ = count(active_path_);
        old_count_ = count(old_path_);
        base_ = 1 + old_count_;
    }
    uint32_t begin() const { return base_ - old_count_; }
    uint32_t end() const { return base_ + active_count_ + queued_; }
    bool push(Row& row) {
        if (!mounted) return false;
        if (queued_ == Batch || active_count_ + queued_ == Limit) flush();
        if (active_count_ == Limit && !rotate()) { storage_error(); return false; }
        if (queued_ == Batch || active_count_ + queued_ == Limit) { storage_error(); return false; }
        auto& queued = queue_[queued_++];
        queued = row;
        queued.crc = checksum(queued);
        return true;
    }
    void flush() {
        if (!queued_) return;
        FILE* file = std::fopen(active_path_, "r+b");
        if (!file && errno == ENOENT) file = std::fopen(active_path_, "w+b");
        if (!file) { storage_error(); return; }
        const auto wrote = std::fseek(file, active_count_ * sizeof(Row), SEEK_SET) == 0
                         ? std::fwrite(queue_.data(), sizeof(Row), queued_, file) : 0;
        const bool synced = std::fclose(file) == 0;
        if (!synced || wrote != queued_) { storage_error(); return; }
        active_count_ += queued_;
        queued_ = 0;
    }
    bool get(uint32_t sequence, Row& row) const {
        bool found = false;
        scan(sequence, false, 1, [&](uint32_t, const Row& value) { row = value; found = true; return false; });
        return found;
    }
    template<class Visitor>
    void scan(uint32_t& seq, bool older, size_t steps, Visitor visit, int64_t deadline = INT64_MAX) const {
        FILE* file = nullptr;
        const char* opened = nullptr;
        Row value;
        while (steps-- && seq >= begin() && seq < end() && esp_timer_get_time() < deadline) {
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
            if (file && std::fseek(file, index * sizeof(Row), SEEK_SET) == 0 &&
                std::fread(&value, sizeof value, 1, file) == 1 && checksum(value) == value.crc &&
                !visit(position, value)) break;
        }
        if (file) std::fclose(file);
    }
private:
    static uint32_t checksum(const Row& row) {
        return esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(&row) + sizeof row.crc, sizeof row - sizeof row.crc);
    }
    static uint32_t count(const char* path) {
        struct stat info{};
        if (stat(path, &info) != 0 || info.st_size < 0) return 0;
        return std::min<size_t>(info.st_size / sizeof(Row), Limit);
    }
    bool rotate() {
        if (std::remove(old_path_) != 0 && errno != ENOENT) return false;
        old_count_ = 0;
        if (std::rename(active_path_, old_path_) != 0) return false;
        old_count_ = active_count_;
        base_ += active_count_;
        active_count_ = 0;
        return true;
    }
    const char* active_path_;
    const char* old_path_;
    std::array<Row, Batch> queue_{};
    uint32_t base_ = 1, active_count_ = 0, old_count_ = 0, queued_ = 0;
};

Log<PacketRow, 16384, 4> packets("/sdcard/pk6.bin", "/sdcard/pk6.old");
Log<ChatRow, 1024, 2> chats("/sdcard/chat6.bin", "/sdcard/chat6.old");

void remember(PacketHash hash) {
    seen_chat[seen_cursor] = hash;
    seen_cursor = (seen_cursor + 1) % seen_chat.size();
    seen_count = std::min(seen_count + 1, seen_chat.size());
}
} // namespace

void start(bool sd_ready) {
    mounted = sd_ready;
    boot = esp_random();
    if (!mounted) return;
    packets.start();
    chats.start();
    // Read the most recent committed hashes in order, preserving dedup on reboot.
    const auto start = chats.end() - std::min<uint32_t>(seen_chat.size(), chats.end() - chats.begin());
    auto cursor = start;
    chats.scan(cursor, false, seen_chat.size(), [](uint32_t, const ChatRow& row) { remember(row.hash); return true; });
}

bool available() { return mounted; }
uint32_t failures() { return failed; }

void flush_due(int64_t now_ms, bool force) {
    if (!mounted || (!force && now_ms - last_flush < flush_interval)) return;
    packets.flush();
    chats.flush();
    last_flush = now_ms;
}

void record(const meshmon::Observation& report, const meshmon::Registry& registry, uint32_t event, bool first) {
    if (!mounted) return;
    PacketRow row{};
    row.bytes = meshmon::packet_bytes(report.wire_hex, row.raw.data(), row.raw.size());
    if (!row.bytes) return;
    const auto now = std::time(nullptr);
    if (now >= 1577836800 && now <= UINT32_MAX) row.utc = now;
    row.boot = boot;
    row.event = event;
    row.hash = report.packet.hash;
    row.signal = report.signal;
    row.type = report.packet.type;
    row.route = uint8_t(report.packet.route);
    row.direction = uint8_t(report.direction);
    row.first = first;
    row.has_observer = meshmon::packet_bytes(report.observer, row.observer.data(), row.observer.size()) == row.observer.size();
    if (!report.packet.sender_key.empty()) {
        row.sender_bytes = meshmon::packet_bytes(report.packet.sender_key, row.sender.data(), row.sender.size());
    } else if (!report.packet.sender_prefix.empty()) {
        const auto identity = registry.resolve(report.packet.sender_prefix, false);
        const auto& id = identity.node ? identity.node->key : report.packet.sender_prefix;
        row.sender_bytes = meshmon::packet_bytes(id, row.sender.data(), row.sender.size());
    } else if (report.direction == meshmon::Direction::Tx && report.packet.flood() && report.packet.hops.empty()) {
        // A zero-hop Flood TX can be the origin. Do not equate receivers or forwarding relays with senders.
        if (row.has_observer) { row.sender = row.observer; row.sender_bytes = row.sender.size(); }
    }
    packets.push(row);
    if (row.type != 5 || std::find(seen_chat.begin(), seen_chat.begin() + seen_count, row.hash) != seen_chat.begin() + seen_count) return;
    ChatRow chat{};
    chat.hash = row.hash;
    if (meshmon::decode_public_chat(row.raw.data(), row.bytes, chat.message) && chats.push(chat)) remember(chat.hash);
}

uint32_t packet_begin() { return packets.begin(); }
uint32_t packet_end() { return packets.end(); }
uint32_t chat_begin() { return chats.begin(); }
uint32_t chat_end() { return chats.end(); }
bool packet(uint32_t seq, PacketRow& row) { return packets.get(seq, row) && row.bytes && row.type < 16; }
bool chat(uint32_t seq, ChatRow& row) { return chats.get(seq, row); }

void scan_packets(uint32_t& cursor, bool older, int type, bool events_only, uint32_t* matches, size_t capacity, size_t& found) {
    packets.scan(cursor, older, 192, [&](uint32_t seq, const PacketRow& row) {
        if (row.bytes && row.type < 16 && (type < 0 || row.type == type) && (!events_only || row.first)) matches[found++] = seq;
        return found < capacity;
    }, esp_timer_get_time() + 10'000);
}
} // namespace history
