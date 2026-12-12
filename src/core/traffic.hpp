#pragma once

#include "packet.hpp"

#include <deque>
#include <functional>
#include <utility>

namespace meshmon {

enum class Evidence : uint8_t { Remaining, Inferred, Verified };
enum class Change : uint8_t { Added, Updated, Removed };

struct Link {
    uint64_t event;
    const Node* from;
    const Node* to;
    uint8_t type;
    Evidence evidence;
    uint8_t order;
    Change change;
};

struct TrafficStats {
    uint64_t reports = 0;
    uint64_t rejected = 0;
    uint64_t hash_mismatches = 0;
    uint64_t events = 0;
    uint64_t links = 0;
    uint64_t ambiguous_events = 0;
    uint64_t route_claim_drops = 0;
    uint64_t route_delivered_drops = 0;
    uint64_t frame_capacity_drops = 0;
    uint64_t event_evictions = 0;
    uint64_t hop_capacity_drops = 0;
    uint64_t route_unknown_endpoint = 0, route_missing_position = 0;
};

class Traffic {
public:
    using Listener = std::function<void(const Link&)>;
    using ActivityListener = void (*)(const Node&, int64_t, const Signal*);
    using ReportListener = void (*)(const Observation&, uint64_t event, bool first, int64_t time_ms);
    // Called after the last read of the input, before reconstruction or report callbacks.
    using InputConsumed = void (*)(std::string_view topic, std::string_view payload, int64_t time_ms, bool valid);
    static constexpr int64_t event_window_ms = 20000;
    static constexpr size_t event_limit = 24;
    static constexpr size_t observation_limit = 16;
    static constexpr size_t link_limit = 112;

    struct Limits {
        size_t events, observations, links, hops;
        size_t path_bytes = UINT16_MAX;
    };

    Traffic(Registry& registry, Listener listener,
            Limits limits = {event_limit, observation_limit, link_limit, 255, UINT16_MAX}, ActivityListener activity = nullptr,
            ReportListener report = nullptr);
    // A valid decoded report may still exceed the route reconstruction budget.
    bool ingest(std::string_view topic, std::string_view payload, int64_t time_ms, InputConsumed consumed = nullptr);
    void observe(Observation report, int64_t time_ms);
    void expire(int64_t time_ms);
    void reset();
    const TrafficStats& stats() const { return stats_; }

private:
    struct Frame {
        const Node* observer;
        uint16_t path;
        Direction direction;
    };
    using Pair = std::pair<const Node*, const Node*>;
    struct PairOrder {
        bool operator()(const Pair& a, const Pair& b) const;
    };
    struct Claim {
        Pair endpoints;
        Evidence evidence;
        uint8_t order;
    };
    using Claims = std::vector<Claim>;

    struct Event {
        uint64_t id;
        int64_t start_ms;
        Packet packet;
        std::vector<Frame> frames;
        std::vector<uint8_t> paths;
        Claims current;
        std::vector<Pair> delivered;
        bool ambiguity_counted = false;
    };

    bool add_frame(Event& event, const std::vector<std::string>& hops, uint8_t width,
                   Direction direction, const Node* observer);
    void refresh(Event& event);
    void refresh_on_registry_change();
    Registry& registry_;
    Listener listener_;
    ActivityListener activity_;
    ReportListener report_;
    const Limits limits_;
    std::deque<Event> events_;
    Claims claims_;
    TrafficStats stats_;
    int64_t time_ms_ = 0;
    uint64_t registry_revision_ = 0;
};

} // namespace meshmon
