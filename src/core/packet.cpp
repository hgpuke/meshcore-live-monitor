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

size_t packet_bytes(std::string_view raw, uint8_t* data, size_t capacity) {
    if (raw.empty() || raw.size() % 2 || raw.size() / 2 > capacity) return 0;
    for (size_t i = 0; i < raw.size() / 2; ++i) {
        const int hi = digit(raw[2 * i]), lo = digit(raw[2 * i + 1]);
        if (hi < 0 || lo < 0) return 0;
        data[i] = static_cast<uint8_t>(hi * 16 + lo);
    }
    return raw.size() / 2;
}

std::optional<WirePath> wire_path(const uint8_t* data, size_t bytes) {
    if (bytes < 3 || bytes > 255 || data[0] >> 6) return {};
    const auto route = static_cast<Route>(data[0] & 3);
    const size_t path_index = route == Route::TransportFlood || route == Route::TransportDirect ? 5 : 1;
    if (bytes <= path_index) return {};
    const uint8_t width = (data[path_index] >> 6) + 1, hops = data[path_index] & 63;
    const size_t payload = path_index + 1 + width * hops;
    if (width > 3 || width * hops > 64 || payload >= bytes || bytes - payload > max_payload) return {};
    return WirePath{route, uint8_t((data[0] >> 2) & 15), width, hops, path_index + 1, payload};
}

static PacketHash wire_hash(const uint8_t* data, size_t bytes, const WirePath& path) {
    std::array<uint8_t, max_payload + 3> input;
    size_t header = 1;
    input[0] = path.type;
    if (path.type == 9) {
        input[header++] = data[path.path_offset - 1];
        input[header++] = 0;
    }
    const auto count = bytes - path.payload_offset;
    std::copy_n(data + path.payload_offset, count, input.data() + header);
    return digest_packet(input.data(), header + count);
}

std::optional<PacketHash> wire_fingerprint(std::string_view raw) {
    std::array<uint8_t, 255> data;
    const auto bytes = packet_bytes(raw, data.data(), data.size());
    const auto path = wire_path(data.data(), bytes);
    if (!path) return {};
    return wire_hash(data.data(), bytes, *path);
}

std::optional<Packet> decode(std::string_view raw) {
    std::array<uint8_t, 255> data{};
    const auto bytes = packet_bytes(raw, data.data(), data.size());
    const auto wire = wire_path(data.data(), bytes);
    if (!wire) return {};
    Packet result;
    result.type = wire->type;
    result.route = wire->route;
    result.hop_width = wire->hop_width;
    const size_t payload_start = wire->payload_offset;
    const auto* payload = data.data() + payload_start;
    const size_t count = bytes - payload_start;

    if (result.type == 9) {
        // Firmware hashes the uint16_t path_len for TRACE, whose path contains SNR samples.
        if (result.hop_width != 1 || result.flood() || count < 9) return {};
    } else {
        for (size_t i = 0; i < wire->hops; ++i) {
            result.hops.push_back(hex(data.data() + wire->path_offset + i * result.hop_width, result.hop_width));
        }
    }
    result.hash = wire_hash(data.data(), bytes, *wire);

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
                                         bool& hash_mismatch, bool keep_wire) {
    hash_mismatch = false;
    auto value = Json::parse(payload.begin(), payload.end(), nullptr, false);
    if (!value.is_object()) return {};
    const auto field = value.find("raw");
    if (field == value.end() || !field->is_string()) return {};
    auto& raw = field->get_ref<std::string&>();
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
    return Observation{std::move(*packet), observer_key(topic, value), observed, signal, keep_wire ? std::move(raw) : std::string{}};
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
