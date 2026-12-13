#include "traffic.hpp"

#include <algorithm>
#include <cstring>

namespace meshmon {
namespace {
// Paths share the on-air descriptor and their byte-sized hop prefixes.
struct Path {
    const uint8_t* data;
    size_t size() const { return data[0] & 63; }
    size_t width() const { return (data[0] >> 6) + 1; }
    size_t bytes() const { return size() * width(); }
    bool empty() const { return size() == 0; }
    std::string hop(size_t i) const {
        constexpr char hex[] = "0123456789abcdef";
        std::string prefix(width() * 2, '0');
        for (size_t j = 0; j < width(); ++j) {
            const auto byte = data[1 + i * width() + j];
            prefix[2 * j] = hex[byte >> 4];
            prefix[2 * j + 1] = hex[byte & 15];
        }
        return prefix;
    }
    bool follows(Path before) const {
        return width() == before.width() && size() < before.size() &&
               std::equal(data + 1, data + 1 + bytes(), before.data + 1 + before.bytes() - bytes());
    }
};
} // namespace

Traffic::Traffic(Registry& registry, Listener listener, Limits limits, ActivityListener activity, ReportListener report)
    : registry_(registry), listener_(std::move(listener)), activity_(activity), report_(report), limits_(limits),
      registry_revision_(registry.revision()) {}

bool Traffic::pair_less(const Pair& a, const Pair& b) const {
    const auto key_less = [this](NodeId x, NodeId y) {
        const auto* x_key = registry_.row(x);
        const auto* y_key = registry_.row(y);
        if (!x_key || !y_key) return x_key == y_key ? x < y : x_key == nullptr;
        return std::memcmp(x_key, y_key, NodeKey{}.size()) < 0;
    };
    return a.first == b.first ? key_less(a.second, b.second) : key_less(a.first, b.first);
}

void Traffic::reset() {
    stats_ = {};
    events_.clear();
    claims_ = Claims{};
    time_ms_ = 0;
}

void Traffic::expire(int64_t time_ms) {
    time_ms_ = std::max(time_ms_, time_ms);
    while (!events_.empty() && time_ms_ - events_.front().start_ms > event_window_ms) {
        events_.pop_front();
    }
    if (events_.empty() && claims_.capacity()) claims_ = Claims{};
}

bool Traffic::ingest(std::string_view topic, std::string_view payload, int64_t time_ms, InputConsumed consumed) {
    const auto kind = topic_type(topic);
    if (kind == Topic::Packets) ++stats_.reports;
    expire(time_ms);
    if (payload.size() > 32768 || topic.size() > 256) {
        if (consumed) consumed(topic, payload, time_ms, false);
        return false;
    }
    if (kind == Topic::Packets) {
        bool mismatch = false;
        auto observation = packet_report(topic, payload, mismatch, report_ != nullptr);
        if (consumed) consumed(topic, payload, time_ms, observation.has_value());
        if (!observation) {
            ++stats_.rejected;
            return false;
        }
        if (mismatch) ++stats_.hash_mismatches;
        observe(std::move(*observation), time_ms);
    } else if (kind == Topic::Status || kind == Topic::Neighbors) {
        registry_report(registry_, topic, payload);
        if (consumed) consumed(topic, payload, time_ms, true);
        refresh_on_registry_change();
    } else {
        if (consumed) consumed(topic, payload, time_ms, true);
    }
    return true;
}

void Traffic::observe(Observation report, int64_t time_ms) {
    expire(time_ms);
    if (report.packet.advert) {
        registry_.update(std::move(*report.packet.advert));
        report.packet.advert.reset();
    }
    auto observer = registry_.get(report.observer);
    if (!observer && !report.observer.empty()) {
        registry_.update({report.observer, {}, Role::Unknown, {}}, true);
        observer = registry_.get(report.observer);
    }
    if (activity_) {
        const auto sender = registry_.get(report.packet.sender_key);
        if (sender && sender != observer) activity_(sender, time_ms, nullptr);
        if (observer) activity_(observer, time_ms, report.direction == Direction::Rx ? &report.signal : nullptr);
    }
    auto it = std::find_if(events_.rbegin(), events_.rend(), [&](const Event& event) {
        return event.packet.hash == report.packet.hash && event.packet.flood() == report.packet.flood();
    });
    const bool first = it == events_.rend();
    if (report_) report_(report, first ? stats_.events + 1 : it->id, first, time_ms);
    // An observation remains usable for history and grouping when its route
    // is too long to retain. A later shorter observation can supply its route.
    const auto hops = std::move(report.packet.hops);
    const auto width = report.packet.hop_width;
    if (first) {
        if (events_.size() == limits_.events) {
            ++stats_.event_evictions;
            events_.pop_front();
        }
        events_.push_back({++stats_.events, time_ms_, std::move(report.packet), {}, {}, {}, {}});
        it = events_.rbegin();
    }
    const bool added = it->packet.type != 9 && add_frame(*it, hops, width, report.direction, observer);
    if (registry_revision_ != registry_.revision()) refresh_on_registry_change();
    else if (added) refresh(*it);
}

bool Traffic::add_frame(Event& event, const std::vector<std::string>& hops, uint8_t width,
                        Direction direction, NodeId observer) {
    if (hops.size() > limits_.hops || width < 1 || width > 3 || hops.size() > 63 || hops.size() * width > 64) {
        ++stats_.hop_capacity_drops;
        return false;
    }
    std::array<uint8_t, 65> packed;
    const size_t length = 1 + hops.size() * width;
    packed[0] = ((width - 1) << 6) | hops.size();
    for (size_t i = 0; i < hops.size(); ++i) {
        if (packet_bytes(hops[i], packed.data() + 1 + i * width, width) != width) return false;
    }
    if (direction == Direction::Unknown || !observer) {
        direction = Direction::Unknown;
        observer = 0;
    }
    size_t offset = 0;
    while (offset < event.paths.size()) {
        const Path path{event.paths.data() + offset};
        if (path.data[0] == packed[0] && std::equal(packed.data() + 1, packed.data() + length, path.data + 1)) break;
        offset += 1 + path.bytes();
    }
    const auto already = [&](const Frame& old) {
        return old.observer == observer && old.direction == direction && old.path == offset;
    };
    if (std::any_of(event.frames.begin(), event.frames.end(), already)) return false;
    const bool new_path = offset == event.paths.size();
    const size_t path_limit = std::min<size_t>(UINT16_MAX, limits_.path_bytes);
    if (event.frames.size() >= limits_.observations || (new_path && offset + length > path_limit)) {
        ++stats_.frame_capacity_drops;
        return false;
    }
    if (new_path) {
        const auto capacity = event.paths.capacity();
        if (offset + length > capacity) {
            event.paths.reserve(std::min(path_limit, std::max(offset + length, capacity * 2)));
        }
        event.paths.insert(event.paths.end(), packed.data(), packed.data() + length);
    }
    event.frames.push_back({observer, static_cast<uint16_t>(offset), direction});
    return true;
}

void Traffic::refresh_on_registry_change() {
    if (registry_revision_ == registry_.revision()) return;
    registry_revision_ = registry_.revision();
    for (auto& event : events_) refresh(event);
}

void Traffic::refresh(Event& event) {
    if (event.packet.type == 9) return; // TRACE carries SNR values in the wire path.
    auto& claims = claims_;
    claims.clear();
    bool ambiguous = false;
    const auto path_of = [&](const Frame& frame) { return Path{event.paths.data() + frame.path}; };
    const auto claim_at = [&](auto& list, const Pair& pair) {
        return std::lower_bound(list.begin(), list.end(), pair,
            [&](const Claim& claim, const Pair& wanted) { return pair_less(claim.endpoints, wanted); });
    };
    const auto resolve = [&](const std::string& prefix, bool relay) -> NodeId {
        if (prefix.empty()) return 0;
        const auto result = registry_.resolve(prefix, relay);
        ambiguous |= result.match == Match::Ambiguous;
        return result.node;
    };
    const auto add = [&](NodeId from, NodeId to, Evidence evidence, size_t order) {
        if (!from || !to) { ++stats_.route_unknown_endpoint; return; }
        if (from == to) return;
        if (!registry_.location(from) || !registry_.location(to)) { ++stats_.route_missing_position; return; }
        const Pair pair{from, to};
        auto it = claim_at(claims, pair);
        if (it == claims.end() || it->endpoints != pair) {
            if (claims.size() >= limits_.links) {
                ++stats_.route_claim_drops;
                if (evidence == Evidence::Remaining) return;
                const auto plan = std::find_if(claims.begin(), claims.end(), [](const Claim& entry) {
                    return entry.evidence == Evidence::Remaining;
                });
                if (plan == claims.end()) return;
                claims.erase(plan);
                it = claim_at(claims, pair);
            }
            claims.insert(it, {pair, evidence, static_cast<uint8_t>(order)});
        } else if (evidence > it->evidence) {
            it->evidence = evidence;
            it->order = static_cast<uint8_t>(order);
        }
    };
    const auto signed_sender = registry_.get(event.packet.sender_key);
    const auto exact_transmitter = [&](const Frame& frame) -> NodeId {
        NodeId sender = 0;
        const auto path = path_of(frame);
        for (const auto& candidate : event.frames) {
            if (candidate.direction != Direction::Tx || !candidate.observer ||
                candidate.path != frame.path) continue;
            if (!event.packet.flood() && signed_sender && path.empty() &&
                candidate.observer != signed_sender) continue;
            if (event.packet.flood()) {
                const bool valid = path.empty()
                    ? (event.packet.sender_key.empty() || registry_.matches(candidate.observer, event.packet.sender_key)) &&
                      (event.packet.sender_prefix.empty() || registry_.matches(candidate.observer, event.packet.sender_prefix))
                    : registry_.matches(candidate.observer, path.hop(path.size() - 1));
                if (!valid) continue;
            }
            if (sender && sender != candidate.observer) {
                ambiguous = true;
                return 0;
            }
            sender = candidate.observer;
        }
        return sender;
    };
    if (event.packet.flood()) {
        auto sender = signed_sender;
        bool conflicting_origins = false;
        if (!sender) {
            for (const auto& frame : event.frames) {
                if (frame.direction != Direction::Tx || !frame.observer || !path_of(frame).empty() ||
                    (!event.packet.sender_prefix.empty() && !registry_.matches(frame.observer, event.packet.sender_prefix))) continue;
                if (sender && sender != frame.observer) conflicting_origins = true;
                sender = frame.observer;
            }
        }
        ambiguous |= conflicting_origins;
        const auto origin = conflicting_origins ? 0 :
            sender ? sender : resolve(event.packet.sender_prefix, false);

        for (const auto& frame : event.frames) {
            const auto path = path_of(frame);
            auto last = origin;
            const auto tx = exact_transmitter(frame);
            for (size_t i = 0; i < path.size(); ++i) {
                const bool tail = i + 1 == path.size();
                const auto prefix = path.hop(i);
                const auto relay = tail && frame.direction == Direction::Tx &&
                    registry_.matches(frame.observer, prefix) ? frame.observer : resolve(prefix, true);
                add(last, relay, Evidence::Inferred, i);
                last = relay;
            }
            if (frame.direction == Direction::Rx) {
                // In a flood RX report the path contains only relays that already transmitted.
                // A matched TX, or a zero-hop signed origin, corroborates the final receiver link.
                if (tx && (path.empty() || last == tx)) {
                    add(tx, frame.observer, Evidence::Verified, path.size());
                } else {
                    add(last, frame.observer, path.empty() && signed_sender
                        ? Evidence::Verified : Evidence::Inferred, path.size());
                }
            }
        }
    } else {
        const auto destination = resolve(event.packet.destination_prefix, false);
        for (const auto& frame : event.frames) {
            const auto path = path_of(frame);
            // Firmware originates Direct ADVERTs as zero-hop broadcasts.
            if (path.empty() && signed_sender && frame.direction == Direction::Rx) {
                add(signed_sender, frame.observer, Evidence::Verified, 0);
                continue;
            }
            const auto tx = exact_transmitter(frame);
            NodeId removed = 0;
            NodeId prior_tx = 0;
            bool conflict = false;
            bool prior_rx = false;
            for (const auto& previous : event.frames) {
                const auto before = path_of(previous);
                if (before.size() != path.size() + 1 || !path.follows(before)) continue;
                const auto relay = resolve(before.hop(0), true);
                if (!relay || (removed && removed != relay) || (tx && tx != relay)) {
                    conflict = true;
                    continue;
                }
                removed = relay;
                prior_tx = exact_transmitter(previous);
                prior_rx |= previous.direction == Direction::Rx && previous.observer == relay;
            }
            ambiguous |= conflict;
            if (!conflict) add(prior_tx, removed, prior_rx ? Evidence::Verified : Evidence::Inferred, 0);
            const auto last = tx ? tx : conflict ? 0 : removed;
            const auto receiver = path.empty() ? destination : resolve(path.hop(0), true);
            if (frame.direction == Direction::Rx) {
                if (receiver == frame.observer || (path.empty() && event.packet.destination_prefix.empty())) {
                    add(last, frame.observer, tx ? Evidence::Verified : Evidence::Inferred, 0);
                }
            }
            // Once a suffix is observed, retire the older version of that plan.
            if (std::any_of(event.frames.begin(), event.frames.end(),
                            [&](const Frame& next) { return path_of(next).follows(path); })) continue;
            // Direct wire paths are the remaining route. Keep them separate from on-air evidence.
            auto prior = last;
            size_t order = 0;
            for (size_t i = 0; i < path.size(); ++i) {
                const auto hop = resolve(path.hop(i), true);
                add(prior, hop, Evidence::Remaining, order++);
                prior = hop;
            }
            add(prior, destination, Evidence::Remaining, order);
        }
    }
    if (ambiguous && !event.ambiguity_counted) {
        ++stats_.ambiguous_events;
        event.ambiguity_counted = true;
    }

    for (const auto& old : event.current) {
        const auto& pair = old.endpoints;
        const auto match = claim_at(claims, pair);
        if (match == claims.end() || match->endpoints != pair) {
            listener_({event.id, pair.first, pair.second, event.packet.type, old.evidence, old.order, Change::Removed});
        }
    }
    for (auto it = claims.begin(); it != claims.end();) {
        const auto claim = *it;
        const auto& pair = claim.endpoints;
        const auto existing = claim_at(event.current, pair);
        const bool present = existing != event.current.end() && existing->endpoints == pair;
        if (present && existing->evidence == claim.evidence) { ++it; continue; }
        if (claim.evidence == Evidence::Remaining) {
            listener_({event.id, pair.first, pair.second, event.packet.type, claim.evidence, claim.order,
                       present ? Change::Updated : Change::Added});
            ++it;
            continue;
        }
        const auto delivered = std::lower_bound(event.delivered.begin(), event.delivered.end(), pair,
                                                [&](const Pair& a, const Pair& b) { return pair_less(a, b); });
        const bool observed = delivered == event.delivered.end() || *delivered != pair;
        if (observed) {
            if (event.delivered.size() >= limits_.links) {
                ++stats_.route_delivered_drops;
                // Record only published claims. A published plan that cannot be
                // promoted still has to be withdrawn from the listener.
                if (present) {
                    listener_({event.id, pair.first, pair.second, event.packet.type, existing->evidence, existing->order, Change::Removed});
                }
                it = claims.erase(it);
                continue;
            }
            event.delivered.insert(delivered, pair);
            ++stats_.links;
        }
        listener_({event.id, pair.first, pair.second, event.packet.type, claim.evidence, claim.order,
                   observed ? Change::Added : Change::Updated});
        ++it;
    }
    event.current.assign(claims.begin(), claims.end());
}

} // namespace meshmon
