#pragma once

#include "crypto.hpp"
#include "mqtt.hpp"
#include "registry.hpp"

#include <vector>

namespace meshmon {

enum class Route : uint8_t { TransportFlood, Flood, Direct, TransportDirect };
enum class Direction : uint8_t { Unknown, Rx, Tx };

struct Packet {
    PacketHash hash{};
    uint8_t type = 0;
    uint8_t hop_width = 0;
    Route route = Route::Flood;
    std::vector<std::string> hops;
    std::string sender_key, sender_prefix, destination_prefix;
    std::optional<Node> advert;
    bool flood() const { return route == Route::Flood || route == Route::TransportFlood; }
};

struct Signal {
    static constexpr int16_t unknown = INT16_MIN;
    int16_t rssi = unknown, snr = unknown; // Tenths of dBm and dB, respectively.
};

struct Observation {
    Packet packet;
    std::string observer;
    Direction direction = Direction::Unknown;
    Signal signal;
    std::string wire_hex{};
};

struct WirePath {
    Route route;
    uint8_t type, hop_width, hops;
    size_t path_offset, payload_offset;
};
size_t packet_bytes(std::string_view hex, uint8_t* bytes, size_t capacity);
std::optional<WirePath> wire_path(const uint8_t* bytes, size_t count);
// The radio identity excludes routing metadata, except for the TRACE length.
std::optional<PacketHash> wire_fingerprint(std::string_view raw);
std::optional<Packet> decode(std::string_view raw);
std::optional<Observation> packet_report(std::string_view topic, std::string_view payload,
                                         bool& hash_mismatch, bool keep_wire = false);
void registry_report(Registry& registry, std::string_view topic, std::string_view payload);
std::string hash_text(const PacketHash& hash);

} // namespace meshmon
