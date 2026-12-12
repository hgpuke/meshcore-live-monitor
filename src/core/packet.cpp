#include "packet.hpp"
#include "json_fields.hpp"

#include <algorithm>
#include <cstring>
#include <cmath>

namespace meshmon {
namespace {
constexpr int max_payload = 184;

int digit(char input) {
    if (input >= '0' && input <= '9') return input - '0';
    if (input >= 'A' && input <= 'F') return input - 'A' + 10;
    if (input >= 'a' && input <= 'f') return input - 'a' + 10;
    return -1;
}

std::string hex(const uint8_t* bytes, size_t count) {
    constexpr char alphabet[] = "0123456789abcdef";
    std::string result(count * 2, '0');
    for (size_t i = 0; i < count; ++i) {
        result[2 * i] = alphabet[bytes[i] >> 4];
        result[2 * i + 1] = alphabet[bytes[i] & 15];
    }
    return result;
}

uint32_t little_u32(const uint8_t* bytes) {
    return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 |
           uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
}

double coordinate(const uint8_t* bytes) {
    const auto value = little_u32(bytes);
    const int64_t signed_value = value < 0x80000000u ? int64_t(value) : int64_t(value) - 0x100000000ll;
    return static_cast<double>(signed_value) / 1000000.0;
}

std::optional<Node> advert(const uint8_t* payload, size_t count) {
    constexpr size_t fixed = 32 + 4 + 64;
    constexpr size_t max_app = 32;
    if (count < fixed || count > fixed + max_app) return {};
    const auto* app = payload + fixed;
    const auto length = count - fixed;
    const uint8_t flags = length ? app[0] : 0;
    const size_t loc = (flags & 0x10) ? 8 : 0;
    const size_t named = 1 + loc + ((flags & 0x20) ? 2 : 0) + ((flags & 0x40) ? 2 : 0);
    if (length && named > length) return {};

    std::array<uint8_t, 36 + max_app> signed_bytes{};
    std::memcpy(signed_bytes.data(), payload, 36);
    std::memcpy(signed_bytes.data() + 36, app, length);
    if (!verify_advert(payload, payload + 36, signed_bytes.data(), 36 + length)) return {};

    Node node;
    node.key = hex(payload, 32);
    node.advert_time = little_u32(payload + 32);
    if ((flags & 15) <= 4) node.role = static_cast<Role>(flags & 15);
    if (loc) node.location = position(coordinate(app + 1), coordinate(app + 5));
    if (flags & 0x80) {
        node.name.assign(reinterpret_cast<const char*>(app + named), length - named);
        if (const auto zero = node.name.find('\0'); zero != std::string::npos) node.name.resize(zero);
    }
    return node;
}

std::string observer_key(std::string_view topic, const Json& value) {
    // Bridge versions with server-generated topic IDs can still include the radio key in origin_id.
    auto in_topic = public_key(topic.substr(13, topic.rfind('/') - 13));
    const auto in_body = public_key(string_field(value, "origin_id"));
    if (!in_topic.empty() && !in_body.empty() && in_topic != in_body) return {};
    return in_topic.empty() ? in_body : in_topic;
}

} // namespace

std::optional<Packet> decode(std::string_view raw) {
    if (raw.size() < 6 || raw.size() > 2 * 255 || raw.size() % 2 != 0) return {};
    std::array<uint8_t, 255> data{};
    const size_t bytes = raw.size() / 2;
    for (size_t i = 0; i < bytes; ++i) {
        const int hi = digit(raw[2 * i]), lo = digit(raw[2 * i + 1]);
        if (hi < 0 || lo < 0) return {};
        data[i] = static_cast<uint8_t>(hi * 16 + lo);
    }
    if (data[0] >> 6) return {}; // All supported packet types use wire version 1 (zero on air).
    Packet result;
    result.type = (data[0] >> 2) & 15;
    result.route = static_cast<Route>(data[0] & 3);
    const size_t path_index = result.route == Route::TransportFlood ||
                              result.route == Route::TransportDirect ? 5 : 1;
    if (bytes <= path_index) return {};
    const uint8_t descriptor = data[path_index];
    result.hop_width = (descriptor >> 6) + 1;
    const size_t hops = descriptor & 63;
    const auto path_bytes = hops * result.hop_width;
    if (result.hop_width > 3 || path_bytes > 64) return {};
    const size_t payload_start = path_index + 1 + path_bytes;
    if (payload_start >= bytes || bytes - payload_start > max_payload) return {};
    const auto* payload = data.data() + payload_start;
    const size_t count = bytes - payload_start;

    std::array<uint8_t, max_payload + 3> to_hash{};
    size_t hash_header = 1;
    to_hash[0] = result.type;
    if (result.type == 9) {
        // Firmware hashes the uint16_t path_len for TRACE, whose path contains SNR samples.
        if (result.hop_width != 1 || result.flood() || count < 9) return {};
        to_hash[hash_header++] = descriptor;
        to_hash[hash_header++] = 0;
    } else {
        for (size_t i = 0; i < hops; ++i) {
            result.hops.push_back(hex(data.data() + path_index + 1 + i * result.hop_width, result.hop_width));
        }
    }
    std::copy_n(payload, count, to_hash.begin() + hash_header);
    result.hash = digest_packet(to_hash.data(), hash_header + count);

    switch (result.type) {
    case 0: case 1: case 2: case 8:
        if (count < 4) return {};
        result.destination_prefix = hex(payload, 1);
        result.sender_prefix = hex(payload + 1, 1);
        break;
    case 3:
        if (count < 4) return {};
        break;
    case 4:
        result.advert = advert(payload, count);
        if (!result.advert) return {};
        result.sender_key = result.advert->key;
        break;
    case 5: case 6:
        if (count < 3) return {};
        break;
    case 7:
        if (count < 35) return {};
        result.destination_prefix = hex(payload, 1);
        // The anonymous request's key is ephemeral, so it cannot locate the sender.
        break;
    }
    return result;
}

std::string hash_text(const PacketHash& hash) {
    return hex(hash.data(), hash.size());
}

std::optional<Observation> packet_report(std::string_view topic, std::string_view payload,
                                         bool& hash_mismatch) {
    hash_mismatch = false;
    const auto value = Json::parse(payload.begin(), payload.end(), nullptr, false);
    const auto raw = string_field(value, "raw");
    auto packet = decode(raw);
    if (!packet) return {};
    auto reported = string_field(value, "hash");
    if (reported.size() == 16 &&
        std::all_of(reported.begin(), reported.end(), [](char c) { return digit(c) >= 0; })) {
        for (auto& c : reported) if (c >= 'A' && c <= 'F') c = char(c - 'A' + 'a');
        hash_mismatch = reported != hash_text(packet->hash);
    }
    const auto direction = string_field(value, "direction");
    Direction observed = Direction::Unknown;
    if (direction == "rx" || direction == "RX") observed = Direction::Rx;
    if (direction == "tx" || direction == "TX") {
        const double wire_length = number_field(value, "len");
        // Some bridges log the pre-forward raw frame with the post-forward TX length.
        if (std::isnan(wire_length) || wire_length == raw.size() / 2) observed = Direction::Tx;
    }
    Signal signal;
    if (observed == Direction::Rx) {
        const auto metric = [&](const char* upper, const char* lower, double minimum, double maximum) {
            double measurement = number_field(value, upper);
            if (!std::isfinite(measurement)) measurement = number_field(value, lower);
            if (!std::isfinite(measurement) || measurement < minimum || measurement > maximum) return Signal::unknown;
            return static_cast<int16_t>(std::lround(measurement * 10));
        };
        signal = {metric("RSSI", "rssi", -200, 30), metric("SNR", "snr", -100, 100)};
    }
    return Observation{std::move(*packet), observer_key(topic, value), observed, signal};
}

void registry_report(Registry& registry, std::string_view topic, std::string_view payload) {
    const auto value = Json::parse(payload.begin(), payload.end(), nullptr, false);
    const auto key = observer_key(topic, value);
    if (key.empty() || !value.is_object()) return;
    if (topic_type(topic) == Topic::Status) {
        registry.update({key, string_field(value, "origin"),
                         string_field(value, "repeat") == "on" ? Role::Repeater : Role::Unknown,
                         position(number_field(value, "lat"), number_field(value, "lon"))}, true);
    } else if (topic_type(topic) == Topic::Neighbors) {
        // A neighbor response supplies another complete key, but has no reliable position.
        const auto& neighbors = field(value, "neighbors");
        if (!neighbors.is_array()) return;
        for (const auto& neighbor : neighbors) {
            registry.update({string_field(neighbor, "pubkey"), {}, Role::Unknown, {}}, true);
        }
    }
}
} // namespace meshmon
