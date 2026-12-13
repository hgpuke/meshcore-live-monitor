#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace meshmon {

struct Position { double lat, lon; };
std::optional<Position> position(double lat, double lon);
std::string public_key(std::string_view input);

enum class Role : uint8_t { Unknown, Companion, Repeater, Room, Sensor };
using NodeId = uint16_t;
using NodeKey = std::array<uint8_t, 32>;

struct Node {
    std::string key, name;
    Role role = Role::Unknown;
    std::optional<Position> location;
    uint32_t advert_time = 0;
};

enum class Match { Unknown, Unique, Ambiguous };
struct Identity { NodeId node = 0; Match match = Match::Unknown; };

// MNR1 uses fixed-size records in stable ID order and a separate index sorted by key.
using NodeRecord = std::array<uint8_t, 142>;
inline constexpr size_t node_header_size = 64;
inline constexpr size_t node_file_size(size_t count) {
    return node_header_size + count * (sizeof(NodeRecord) + sizeof(NodeId));
}
bool decode_node_key(std::string_view input, NodeKey& key);
NodeRecord merge_node(const uint8_t* old, const NodeKey& key, const Node& incoming, bool fill_missing);
uint32_t node_crc(uint32_t crc, const void* data, size_t size);

struct NodeSnapshot {
    const uint8_t* bytes = nullptr;
    size_t count = 0;
    uint32_t crc = 0;
    std::array<uint8_t, 32> uncertain{};
    size_t size() const { return node_file_size(count); }
    const uint8_t* row(NodeId id) const;
    NodeId sorted(size_t index) const;
    static std::optional<NodeSnapshot> header(const uint8_t* bytes, size_t available);
    static std::optional<NodeSnapshot> open(const uint8_t* bytes, size_t available);
};

// Records already written after the header are indexed in place. Uses four scratch bytes per row.
bool finish_node_file(FILE* file, size_t count, const std::array<uint8_t, 32>& uncertain);

struct NodeActivity {
    uint32_t reports = 0, activity_s = 0, signal_s = 0;
    int16_t rssi = INT16_MIN, snr = INT16_MIN;
};

class Registry {
public:
    using Budget = bool (*)(size_t bytes);
    struct Edit { NodeRecord row; NodeId id; bool pending; };
    explicit Registry(size_t edit_budget = SIZE_MAX, size_t resource_bytes = SIZE_MAX, Budget budget = nullptr)
        : edit_budget_(edit_budget), resource_bytes_(resource_bytes), budget_(budget) {}
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    bool import(std::istream& json);
    void write(std::ostream& json) const;
    bool write_binary(FILE* file) const;
    bool import_binary(std::vector<uint8_t> bytes);
    bool prepare(size_t count);
    void release_unused_activity();
    // Call prepare before publishing a snapshot that adds IDs.
    void attach(NodeSnapshot snapshot);
    void pause_updates() { suspended_ = true; }
    void unmap() { snapshot_.bytes = nullptr; reads_blocked_ = true; pause_updates(); ++revision_; }
    const NodeSnapshot& snapshot() const { return snapshot_; }
    const std::vector<Edit>& edits() const { return edits_; }
    size_t edit_budget() const { return edit_budget_; }
    bool restore(NodeId id, const NodeRecord& row);
    bool update(Node update, bool fill_missing = false);
    bool fits(size_t count) const { return count <= UINT16_MAX && node_file_size(count) <= resource_bytes_; }
    NodeId get(std::string_view key) const;
    NodeId get(const NodeKey& key) const;
    Identity resolve(std::string_view prefix, bool relay) const;
    bool matches(NodeId id, std::string_view prefix) const;
    const uint8_t* row(NodeId id) const;
    std::optional<Position> location(NodeId id) const;
    Role role(NodeId id) const;
    std::string_view name(NodeId id) const;
    uint32_t advert_time(NodeId id) const;
    std::string key(NodeId id) const;
    const NodeActivity& activity(NodeId id) const;
    void record_activity(NodeId id, uint32_t time_s, const int16_t* rssi, const int16_t* snr);
    void count_report(std::string_view observer);
    size_t size() const { return count_; }
    uint64_t revision() const { return revision_; }
    uint32_t rejected() const { return rejected_; }
    const auto& uncertain() const { return uncertain_; }
    void mark_overflow();
    void add_uncertainty(const std::array<uint8_t, 32>& buckets);
    void persisted();

private:
    size_t lower_bound(const NodeKey& key, size_t length) const;
    bool store(NodeId id, const NodeRecord& record);
    void reject(uint8_t bucket);
    static constexpr size_t activity_block = 32;
    NodeActivity& activity_at(NodeId id) { return activity_[(id - 1) / activity_block][(id - 1) % activity_block]; }

    const size_t edit_budget_, resource_bytes_;
    Budget budget_;
    NodeSnapshot snapshot_;
    std::vector<uint8_t> owned_snapshot_;
    std::vector<Edit> edits_;
    std::vector<std::unique_ptr<NodeActivity[]>> activity_;
    std::array<uint8_t, 32> uncertain_{};
    size_t count_ = 0;
    uint64_t revision_ = 0;
    uint32_t rejected_ = 0;
    bool suspended_ = false, reads_blocked_ = false;
};

} // namespace meshmon
