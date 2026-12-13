#include "registry_json.hpp"

#include <algorithm>
#include <cmath>

namespace meshmon {
namespace {
constexpr const char* roles[] = {"unknown", "companion", "repeater", "room", "sensor"};

Role parse_role(const std::string& name) {
    for (size_t i = 0; i < std::size(roles); ++i) {
        if (name == roles[i]) return static_cast<Role>(i);
    }
    return Role::Unknown;
}

} // namespace

std::optional<Position> position(double lat, double lon) {
    if (!std::isfinite(lat) || !std::isfinite(lon) || std::abs(lat) > 90 ||
        std::abs(lon) > 180 || (lat == 0 && lon == 0)) return {};
    return Position{lat, lon};
}

std::string public_key(std::string_view input) {
    if (input.size() != 64) return {};
    std::string result;
    result.reserve(input.size());
    for (char c : input) {
        if (c >= 'A' && c <= 'F') c = char(c - 'A' + 'a');
        if ((c < '0' || c > '9') && (c < 'a' || c > 'f')) return {};
        result.push_back(c);
    }
    return result;
}

Node node_from_json(const Json& row) {
    const double ts = number_field(row, "advert_time");
    return {public_key(string_field(row, "public_key")), string_field(row, "name"),
            parse_role(string_field(row, "role")), position(number_field(row, "lat"), number_field(row, "lon")),
            ts >= 0 && ts <= UINT32_MAX ? static_cast<uint32_t>(ts) : 0};
}

std::string encode_node(const Node& node) {
    Json row = {{"public_key", node.key}, {"name", node.name},
                {"role", roles[static_cast<size_t>(node.role)]}, {"advert_time", node.advert_time}};
    if (node.location) {
        row["lat"] = node.location->lat;
        row["lon"] = node.location->lon;
    }
    return row.dump(-1, ' ', false, Json::error_handler_t::replace);
}

bool Registry::import(std::istream& stream) {
    const auto filter = [](int depth, Json::parse_event_t event, Json& value) {
        if (event != Json::parse_event_t::key) return true;
        if (depth == 1) return value == "nodes" || value == "overflow";
        return depth == 3 && (value == "public_key" || value == "name" ||
            value == "role" || value == "lat" || value == "lon" || value == "advert_time");
    };
    const auto doc = Json::parse(stream, filter, false);
    const auto& rows = field(doc, "nodes");
    if (!rows.is_array() || rows.empty()) return false;
    bool valid = false;
    for (const auto& row : rows) {
        auto node = node_from_json(row);
        if (node.key.empty()) continue;
        valid = true;
        update(std::move(node));
    }
    if (valid && field(doc, "overflow") == true) mark_overflow();
    return valid;
}

void Registry::write(std::ostream& stream) const {
    const bool overflow = std::any_of(uncertain_.begin(), uncertain_.end(), [](uint8_t v) { return v != 0; });
    stream << "{\"overflow\":" << (overflow ? "true" : "false") << ",\"nodes\":[";
    bool first = true;
    for (size_t i = 1; i <= size(); ++i) {
        const auto id = NodeId(i);
        if (!row(id)) continue;
        if (!first) stream << ',';
        first = false;
        stream << encode_node({key(id), std::string(name(id)), role(id), location(id), advert_time(id)});
    }
    stream << "]}\n";
}

} // namespace meshmon
