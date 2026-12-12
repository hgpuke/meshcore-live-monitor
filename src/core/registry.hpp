#pragma once

#include <cstdint>
#include <iosfwd>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace meshmon {

struct Position {
    double lat;
    double lon;
};

std::optional<Position> position(double lat, double lon);
std::string public_key(std::string_view input);

enum class Role { Unknown, Companion, Repeater, Room, Sensor };

struct Node {
    std::string key;
    std::string name;
    Role role = Role::Unknown;
    std::optional<Position> location;
    uint32_t advert_time = 0;
    uint32_t observed_reports = 0;
};

enum class Match { Unknown, Unique, Ambiguous };

struct Identity {
    const Node* node = nullptr;
    Match match = Match::Unknown;
};

class Registry {
public:
    static constexpr size_t capacity = 512;
    explicit Registry(size_t limit = capacity) : limit_(limit) {}
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    using Nodes = std::map<std::string, Node, std::less<>>;

    bool import(std::istream& json);
    void write(std::ostream& json) const;
    bool update(Node update, bool fill_missing = false);
    const Node* get(std::string_view key) const;
    Identity resolve(const std::string& prefix, bool relay) const;
    const Nodes& nodes() const { return nodes_; }
    uint64_t revision() const { return revision_; }
    size_t limit() const { return limit_; }
    bool overflowed() const { return overflow_; }
    void mark_overflow();
    void count_report(std::string_view observer);

private:
    void rebuild_prefixes();
    const size_t limit_;
    Nodes nodes_;
    std::unordered_map<std::string, const Node*> prefixes_, relays_;
    uint64_t revision_ = 0;
    bool overflow_ = false;
};

} // namespace meshmon
