#pragma once

#include "core/public_chat.hpp"
#include "core/traffic.hpp"

namespace history {
using meshmon::PacketHash;
struct PacketRow {
    uint32_t crc, utc, boot, event;
    PacketHash hash;
    meshmon::Signal signal;
    uint8_t bytes, type, route, direction;
    uint8_t first, sender_bytes, has_observer;
    std::array<uint8_t, 32> sender, observer;
    std::array<uint8_t, 255> raw;
};
struct ChatRow {
    uint32_t crc;
    PacketHash hash;
    meshmon::PublicChat message;
};

void start(bool sd_ready, bool flash_ready);
bool available();
uint32_t failures();
void flush_due(int64_t now_ms, bool force = false);
bool batch_ready();
void record(const meshmon::Observation& report, const meshmon::Registry& registry,
            uint32_t event, bool first, int64_t received_ms);
uint32_t packet_begin();
uint32_t packet_end();
bool packet_log_rotated();
uint32_t chat_begin();
uint32_t chat_end();
bool packet(uint32_t seq, PacketRow& row);
using ChatVisitor = void (*)(size_t index, const ChatRow& row, void* context);
void read_chat_page(uint32_t newest, size_t count, ChatVisitor visit, void* context);
// Time-sliced scan. cursor is the next sequence to check.
void scan_packets(uint32_t& cursor, bool older, int type, bool events_only,
                  uint32_t* matches, size_t capacity, size_t& found);
using EventVisitor = bool (*)(uint32_t utc, void* context);
// False means at least one requested history record could not be read or verified.
bool scan_events(uint32_t& cursor, bool older, uint32_t from, uint32_t end, EventVisitor visit, void* context);
}
