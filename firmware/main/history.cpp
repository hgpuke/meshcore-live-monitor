#include "history.hpp"
#include "history_log.hpp"
#include "board.h"
#include "memory.hpp"

#include "esp_random.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <sys/time.h>

namespace history {
namespace {
constexpr int64_t sd_interval = 5000, flash_interval = 15'000;
uint32_t boot, failed;
bool mounted, use_flash;
int64_t last_flush;
std::array<PacketHash, 64> seen_chat;
size_t seen_count, seen_cursor;

struct HistoryPlatform {
    static uint32_t crc32(uint32_t initial, const uint8_t* bytes, size_t size) {
        return esp_rom_crc32_le(initial, bytes, size);
    }
    static int64_t now() { return esp_timer_get_time(); }
    static void storage_error() {
        if (++failed == 1) ESP_LOGW(tag, "History write failed");
    }
};

constexpr size_t flash_packets = 768, flash_chats = 192;
constexpr size_t packet_batch = 32, chat_batch = 8;
static_assert((flash_packets * sizeof(PacketRow) + flash_chats * sizeof(ChatRow)) * 2 < 768 * 1024,
              "Leave at least 256 KiB free in the flash history filesystem");
Log<PacketRow, board::flash_storage ? packet_batch : 4, HistoryPlatform> packets;
Log<ChatRow, board::flash_storage ? chat_batch : 2, HistoryPlatform> chats;

void remember(PacketHash hash) {
    seen_chat[seen_cursor] = hash;
    seen_cursor = (seen_cursor + 1) % seen_chat.size();
    seen_count = std::min(seen_count + 1, seen_chat.size());
}
} // namespace

void start(bool sd_ready, bool flash_ready) {
    use_flash = !sd_ready && flash_ready;
    mounted = sd_ready || use_flash;
    boot = esp_random();
    if (!mounted) return;
    if (use_flash) {
        packets.start("/history/pk6.bin", "/history/pk6.old", flash_packets, packet_batch, true);
        chats.start("/history/chat6.bin", "/history/chat6.old", flash_chats, chat_batch, true);
    } else {
        packets.start("/sdcard/pk6.bin", "/sdcard/pk6.old", 16384, 4, false);
        chats.start("/sdcard/chat6.bin", "/sdcard/chat6.old", 1024, 2, false);
    }
    // Read the most recent committed hashes in order, preserving dedup on reboot.
    const auto start = chats.end() - std::min<uint32_t>(seen_chat.size(), chats.end() - chats.begin());
    auto cursor = start;
    chats.scan(cursor, false, seen_chat.size(), [](uint32_t, const ChatRow& row) { remember(row.hash); return true; });
}

bool available() { return mounted; }
uint32_t failures() { return failed; }
bool batch_ready() { return packets.batch_ready() || chats.batch_ready(); }

void flush_due(int64_t now_ms, bool force) {
    if (!mounted || (!force && now_ms - last_flush < (use_flash ? flash_interval : sd_interval))) return;
    const auto start = esp_timer_get_time();
    const bool log_chat = diagnostics::enabled() && chats.pending();
    chats.flush(log_chat ? +[](const ChatRow& row) {
        DIAG_LOG("Chat stored hash=%s t_ms=%" PRId64, meshmon::hash_text(row.hash).c_str(), esp_timer_get_time() / 1000);
    } : nullptr);
    if (log_chat) DIAG_LOG("Chat storage batch elapsed_us=%" PRId64 " t_ms=%" PRId64,
                           esp_timer_get_time() - start, esp_timer_get_time() / 1000);
    const auto packet_start = esp_timer_get_time();
    packets.flush();
    if (esp_timer_get_time() - packet_start >= 20'000)
        DIAG_LOG("Packet storage batch elapsed_us=%" PRId64 " t_ms=%" PRId64,
                 esp_timer_get_time() - packet_start, esp_timer_get_time() / 1000);
    last_flush = now_ms;
}

void record(const meshmon::Observation& report, const meshmon::Registry& registry,
            uint32_t event, bool first, int64_t received_ms) {
    DIAG_LOG("MQTT received hash=%s rx_ms=%" PRId64 " process_ms=%" PRId64
             " observer=%.12s event=%" PRIu32 " type=%u hops=%zu",
             meshmon::hash_text(report.packet.hash).c_str(), received_ms, esp_timer_get_time() / 1000,
             report.observer.c_str(), event, unsigned(report.packet.type), report.packet.hops.size());
    if (!mounted && report.packet.type != 5) return;
    PacketRow row{};
    row.bytes = meshmon::packet_bytes(report.wire_hex, row.raw.data(), row.raw.size());
    if (!row.bytes) return;
    timeval wall{};
    gettimeofday(&wall, nullptr);
    const auto age_us = esp_timer_get_time() - received_ms * 1000;
    const auto utc = (int64_t(wall.tv_sec) * 1'000'000 + wall.tv_usec - age_us) / 1'000'000;
    if (utc >= 1577836800 && utc <= UINT32_MAX) row.utc = utc;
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
        const auto id = identity.node ? registry.key(identity.node) : report.packet.sender_prefix;
        row.sender_bytes = meshmon::packet_bytes(id, row.sender.data(), row.sender.size());
    } else if (report.direction == meshmon::Direction::Tx && report.packet.flood() && report.packet.hops.empty()) {
        // A zero-hop Flood TX can be the origin. Do not equate receivers or forwarding relays with senders.
        if (row.has_observer) { row.sender = row.observer; row.sender_bytes = row.sender.size(); }
    }
    if (row.type == 5) {
        const auto end = seen_chat.begin() + seen_count;
        if (std::find(seen_chat.begin(), end, row.hash) != end) {
            DIAG_LOG("Chat duplicate hash=%s rx_ms=%" PRId64, meshmon::hash_text(row.hash).c_str(), received_ms);
        } else {
            ChatRow chat{};
            chat.hash = row.hash;
            const auto started = esp_timer_get_time();
            const auto code = meshmon::decode_public_chat(row.raw.data(), row.bytes, chat.message);
            if (code == meshmon::ChatDecode::Ok) {
                DIAG_LOG("Chat decoded hash=%s rx_ms=%" PRId64 " ready_ms=%" PRId64
                         " decrypt_us=%" PRId64 " sent_utc=%" PRIu32 " received_utc=%" PRIu32,
                         meshmon::hash_text(row.hash).c_str(), received_ms,
                         esp_timer_get_time() / 1000, esp_timer_get_time() - started, chat.message.sent_at, row.utc);
                if (chats.push(chat)) remember(chat.hash);
                else DIAG_LOG("Chat rejected hash=%s reason=%s", meshmon::hash_text(row.hash).c_str(),
                              mounted ? "history-queue-full" : "storage-unavailable");
            } else {
                DIAG_LOG("Chat rejected hash=%s reason=%s", meshmon::hash_text(row.hash).c_str(),
                         meshmon::chat_decode_reason(code));
            }
        }
    }
    if (mounted && !packets.push(row))
        DIAG_LOG("Packet history rejected hash=%s reason=history-queue-full", meshmon::hash_text(row.hash).c_str());
}

uint32_t packet_begin() { return packets.begin(); }
uint32_t packet_end() { return packets.end(); }
bool packet_log_rotated() { return packets.rotated(); }
uint32_t chat_begin() { return chats.begin(); }
uint32_t chat_end() { return chats.end(); }
bool packet(uint32_t seq, PacketRow& row) { return packets.get(seq, row) && row.bytes && row.type < 16; }
void read_chat_page(uint32_t newest, size_t count, ChatVisitor visit, void* context) {
    auto cursor = newest;
    const bool ok = chats.scan(cursor, true, count, [&](uint32_t position, const ChatRow& row) {
        visit(newest - position, row, context);
        return true;
    });
    if (!ok) DIAG_LOG("Chat history read failed at page end=%" PRIu32 " count=%zu", newest, count);
}

void scan_packets(uint32_t& cursor, bool older, int type, bool events_only, uint32_t* matches, size_t capacity, size_t& found) {
    packets.scan(cursor, older, 192, [&](uint32_t seq, const PacketRow& row) {
        if (row.bytes && row.type < 16 && (type < 0 || row.type == type) && (!events_only || row.first)) matches[found++] = seq;
        return found < capacity;
    }, esp_timer_get_time() + 10'000);
}

bool scan_events(uint32_t& cursor, bool older, uint32_t from, uint32_t end, EventVisitor visit, void* context) {
    return packets.scan(cursor, older, 192, [&](uint32_t, const PacketRow& row) {
        return !row.first || !row.utc || visit(row.utc, context);
    }, esp_timer_get_time() + 8'000, from, end);
}
} // namespace history
