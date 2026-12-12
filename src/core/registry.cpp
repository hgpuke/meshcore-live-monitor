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

bool equal(const std::optional<Position>& a, const std::optional<Position>& b) {
    if (!a || !b) return a.has_value() == b.has_value();
    return a->lat == b->lat && a->lon == b->lon;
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

void Registry::mark_overflow() {
    if (overflow_) return;
    overflow_ = true;
    ++revision_;
}

bool Registry::import(std::istream& stream) {
    // Drop unused CoreScope fields while parsing a page. Keep only the fields needed by the registry.
    const auto filter = [](int depth, Json::parse_event_t event, Json& value) {
        if (event != Json::parse_event_t::key) return true;
        if (depth == 1) return value == "nodes" || value == "overflow";
        return depth == 3 && (value == "public_key" || value == "name" ||
            value == "role" || value == "lat" || value == "lon" || value == "advert_time");
    };
    const auto doc = Json::parse(stream, filter, false);
    const auto& rows = field(doc, "nodes");
    if (!rows.is_array() || rows.empty() || rows.size() > limit_) return false;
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
    // Serialize one record at a time for the cache.
    stream << "{\"overflow\":" << (overflow_ ? "true" : "false") << ",\"nodes\":[";
    bool first = true;
    for (const auto& entry : nodes_) {
        if (!first) stream << ',';
        first = false;
        stream << encode_node(entry.second);
    }
    stream << "]}\n";
}

bool Registry::update(Node incoming, bool fill_missing) {
    incoming.key = public_key(incoming.key);
    if (incoming.key.empty()) return false;
    incoming.name.resize(std::min<size_t>(incoming.name.size(), 96));
    if (incoming.location) incoming.location = position(incoming.location->lat, incoming.location->lon);
    const auto existing = nodes_.find(incoming.key);
    if (existing == nodes_.end()) {
        if (nodes_.size() == limit_) {
            mark_overflow();
            return false;
        }
        const auto key = incoming.key;
        nodes_.emplace(key, std::move(incoming));
        rebuild_prefixes();
        ++revision_;
        return true;
    }

    auto& node = existing->second;
    if (incoming.advert_time && incoming.advert_time <= node.advert_time) return false;
    if (incoming.advert_time) node.advert_time = incoming.advert_time;
    if (!incoming.advert_time && node.advert_time) fill_missing = true;
    bool changed = incoming.advert_time != 0;
    if (!incoming.name.empty() && (!fill_missing || node.name.empty()) && node.name != incoming.name) {
        node.name = std::move(incoming.name);
        changed = true;
    }
    if (incoming.location && (!fill_missing || !node.location) && !equal(node.location, incoming.location)) {
        node.location = incoming.location;
        changed = true;
    }
    if (incoming.role != Role::Unknown && (!fill_missing || node.role == Role::Unknown) && node.role != incoming.role) {
        node.role = incoming.role;
        rebuild_prefixes();
        changed = true;
    }
    if (changed) ++revision_;
    return changed;
}

void Registry::count_report(std::string_view observer) {
    const auto node = nodes_.find(observer);
    if (node != nodes_.end() && node->second.observed_reports != UINT32_MAX) ++node->second.observed_reports;
}

const Node* Registry::get(std::string_view key) const {
    auto it = nodes_.find(key);
    return it == nodes_.end() ? nullptr : &it->second;
}

void Registry::rebuild_prefixes() {
    prefixes_.clear();
    relays_.clear();
    const auto add = [](auto& index, const std::string& prefix, const Node& node) {
        const auto [it, inserted] = index.emplace(prefix, &node);
        if (!inserted) it->second = nullptr;
    };
    for (const auto& [key, node] : nodes_) {
        for (size_t length : {2, 4, 6}) {
            const auto prefix = key.substr(0, length);
            add(prefixes_, prefix, node);
            // Unknown roles are kept as candidates. A missing position cannot resolve a collision.
            if (node.role == Role::Repeater || node.role == Role::Room || node.role == Role::Unknown) {
                add(relays_, prefix, node);
            }
        }
    }
}

Identity Registry::resolve(const std::string& prefix, bool relay) const {
    if (overflow_) return {nullptr, Match::Ambiguous};
    const auto& index = relay ? relays_ : prefixes_;
    auto it = index.find(prefix);
    if (it == index.end()) return {};
    return it->second ? Identity{it->second, Match::Unique} : Identity{nullptr, Match::Ambiguous};
}

} // namespace meshmon
