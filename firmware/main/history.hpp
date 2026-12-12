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

void start(bool sd_ready);
bool available();
uint32_t failures();
void flush_due(int64_t now_ms, bool force = false);
void record(const meshmon::Observation& report, const meshmon::Registry& registry, uint32_t event, bool first);
uint32_t packet_begin();
uint32_t packet_end();
uint32_t chat_begin();
uint32_t chat_end();
bool packet(uint32_t seq, PacketRow& row);
bool chat(uint32_t seq, ChatRow& row);
// Time-sliced scan. cursor is the next sequence to check.
void scan_packets(uint32_t& cursor, bool older, int type, bool events_only,
                  uint32_t* matches, size_t capacity, size_t& found);
}
