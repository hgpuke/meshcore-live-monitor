#include "traffic.hpp"

#include <algorithm>
#include <tuple>

namespace meshmon {
namespace {
bool matches(const Node* node, const std::string& prefix) {
    return node && !prefix.empty() && node->key.compare(0, prefix.size(), prefix) == 0;
}
} // namespace

Traffic::Traffic(Registry& registry, Listener listener, Limits limits, ActivityListener activity, ReportListener report)
    : registry_(registry), listener_(std::move(listener)), activity_(activity), report_(report), limits_(limits),
      registry_revision_(registry.revision()) {}

bool Traffic::PairOrder::operator()(const Pair& a, const Pair& b) const {
    // All endpoints point into the stable registry.
    return std::tie(a.first->key, a.second->key) < std::tie(b.first->key, b.second->key);
}

void Traffic::reset() {
    stats_ = {};
    events_.clear();
    time_ms_ = 0;
}

void Traffic::expire(int64_t time_ms) {
    time_ms_ = std::max(time_ms_, time_ms);
    while (!events_.empty() && time_ms_ - events_.front().start_ms > event_window_ms) {
        events_.pop_front();
    }
}

bool Traffic::ingest(std::string_view topic, std::string_view payload, int64_t time_ms) {
    const auto kind = topic_type(topic);
    if (kind == Topic::Packets) ++stats_.reports;
    expire(time_ms);
    if (payload.size() > 32768 || topic.size() > 256) return false;
    if (kind == Topic::Packets) {
        bool mismatch = false;
        auto observation = packet_report(topic, payload, mismatch, report_ != nullptr);
        if (!observation) {
            ++stats_.rejected;
            return false;
        }
        if (mismatch) ++stats_.hash_mismatches;
        observe(std::move(*observation), time_ms);
    } else if (kind == Topic::Status || kind == Topic::Neighbors) {
        registry_report(registry_, topic, payload);
        refresh_on_registry_change();
    }
    return true;
}

void Traffic::observe(Observation report, int64_t time_ms) {
    expire(time_ms);
    if (report.packet.advert) {
        registry_.update(std::move(*report.packet.advert));
        report.packet.advert.reset();
    }
    if (!report.observer.empty()) registry_.update({report.observer, {}, Role::Unknown, {}}, true);
    auto* observer = registry_.get(report.observer);
    if (activity_) {
        const auto* sender = registry_.get(report.packet.sender_key);
        if (sender && sender != observer) activity_(*sender, time_ms, nullptr);
        if (observer) activity_(*observer, time_ms, report.direction == Direction::Rx ? &report.signal : nullptr);
    }
    auto it = std::find_if(events_.rbegin(), events_.rend(), [&](const Event& event) {
        return event.packet.hash == report.packet.hash && event.packet.flood() == report.packet.flood();
    });
    const bool first = it == events_.rend();
    if (report_) report_(report, first ? stats_.events + 1 : it->id, first, time_ms);
    // An observation remains usable for history and grouping when its route
    // is too long to retain. A later shorter observation can supply its route.
    const bool routable = report.packet.hops.size() <= limits_.hops;
    if (!routable) {
        ++stats_.hop_capacity_drops;
        std::vector<std::string>{}.swap(report.packet.hops);
    }
    Frame frame{std::move(report.packet.hops), report.packet.hop_width, report.direction, observer};
    if (first) {
        if (events_.size() == limits_.events) {
            ++stats_.event_evictions;
            events_.pop_front();
        }
        events_.push_back({++stats_.events, time_ms_, std::move(report.packet), {}, {}, {}});
        it = events_.rbegin();
        if (routable) it->frames.push_back(std::move(frame));
    } else if (routable) {
        const auto same_frame = [&](const Frame& old) {
            return old.observer == observer && old.direction == frame.direction &&
                   old.width == frame.width && old.hops == frame.hops;
        };
        if (std::none_of(it->frames.begin(), it->frames.end(), same_frame)) {
            if (it->frames.size() < limits_.observations) it->frames.push_back(std::move(frame));
            else ++stats_.frame_capacity_drops;
        }
    }
    if (registry_revision_ != registry_.revision()) refresh_on_registry_change();
    else refresh(*it);
}

void Traffic::refresh_on_registry_change() {
    if (registry_revision_ == registry_.revision()) return;
    registry_revision_ = registry_.revision();
    for (auto& event : events_) refresh(event);
}

void Traffic::refresh(Event& event) {
    if (event.packet.type == 9) return; // TRACE carries SNR values in the wire path.
    Claims claims;
    bool ambiguous = false;
    const auto resolve = [&](const std::string& prefix, bool relay) -> const Node* {
        if (prefix.empty()) return nullptr;
        const auto result = registry_.resolve(prefix, relay);
        ambiguous |= result.match == Match::Ambiguous;
        return result.node;
    };
    const auto add = [&](const Node* from, const Node* to, Evidence evidence, size_t order) {
        if (!from || !to) { ++stats_.route_unknown_endpoint; return; }
        if (from == to) return;
        if (!from->location || !to->location) { ++stats_.route_missing_position; return; }
        const Pair pair{from, to};
        const auto it = claims.find(pair);
        if (it == claims.end()) {
            if (claims.size() >= limits_.links) {
                ++stats_.route_claim_drops;
                if (evidence == Evidence::Remaining) return;
                const auto plan = std::find_if(claims.begin(), claims.end(), [](const auto& entry) {
                    return entry.second.evidence == Evidence::Remaining;
                });
                if (plan == claims.end()) return;
                claims.erase(plan);
            }
            claims.emplace(pair, Claim{evidence, static_cast<uint8_t>(order)});
        } else if (evidence > it->second.evidence) {
            it->second = {evidence, static_cast<uint8_t>(order)};
        }
    };
    const auto signed_sender = registry_.get(event.packet.sender_key);
    const auto exact_transmitter = [&](const Frame& frame) -> const Node* {
        const Node* sender = nullptr;
        for (const auto& candidate : event.frames) {
            if (candidate.direction != Direction::Tx || !candidate.observer ||
                candidate.hops != frame.hops || candidate.width != frame.width) continue;
            if (!event.packet.flood() && signed_sender && candidate.hops.empty() &&
                candidate.observer != signed_sender) continue;
            if (event.packet.flood()) {
                const bool valid = candidate.hops.empty()
                    ? (event.packet.sender_key.empty() || event.packet.sender_key == candidate.observer->key) &&
                      (event.packet.sender_prefix.empty() || matches(candidate.observer, event.packet.sender_prefix))
                    : matches(candidate.observer, candidate.hops.back());
                if (!valid) continue;
            }
            if (sender && sender != candidate.observer) {
                ambiguous = true;
                return nullptr;
            }
            sender = candidate.observer;
        }
        return sender;
    };
    if (event.packet.flood()) {
        const auto* sender = signed_sender;
        bool conflicting_origins = false;
        if (!sender) {
            for (const auto& frame : event.frames) {
                if (frame.direction != Direction::Tx || !frame.observer || !frame.hops.empty() ||
                    (!event.packet.sender_prefix.empty() && !matches(frame.observer, event.packet.sender_prefix))) continue;
                if (sender && sender != frame.observer) conflicting_origins = true;
                sender = frame.observer;
            }
        }
        ambiguous |= conflicting_origins;
        const auto* origin = conflicting_origins ? nullptr :
            sender ? sender : resolve(event.packet.sender_prefix, false);

        for (const auto& frame : event.frames) {
            const auto* last = origin;
            const auto* tx = exact_transmitter(frame);
            for (size_t i = 0; i < frame.hops.size(); ++i) {
                const bool tail = i + 1 == frame.hops.size();
                const auto* relay = tail && frame.direction == Direction::Tx &&
                    matches(frame.observer, frame.hops[i]) ? frame.observer : resolve(frame.hops[i], true);
                add(last, relay, Evidence::Inferred, i);
                last = relay;
            }
            if (frame.direction == Direction::Rx) {
                // In a flood RX report the path contains only relays that already transmitted.
                // A matched TX, or a zero-hop signed origin, corroborates the final receiver link.
                if (tx && (frame.hops.empty() || last == tx)) {
                    add(tx, frame.observer, Evidence::Verified, frame.hops.size());
                } else {
                    add(last, frame.observer, frame.hops.empty() && signed_sender
                        ? Evidence::Verified : Evidence::Inferred, frame.hops.size());
                }
            }
        }
    } else {
        const auto* destination = resolve(event.packet.destination_prefix, false);
        for (const auto& frame : event.frames) {
            // Firmware originates Direct ADVERTs as zero-hop broadcasts.
            if (frame.hops.empty() && signed_sender && frame.direction == Direction::Rx) {
                add(signed_sender, frame.observer, Evidence::Verified, 0);
                continue;
            }
            const auto* tx = exact_transmitter(frame);
            const auto follows = [](const Frame& after, const Frame& before) {
                return before.width == after.width && before.hops.size() > after.hops.size() &&
                    std::equal(after.hops.rbegin(), after.hops.rend(), before.hops.rbegin());
            };
            const Node* removed = nullptr;
            const Node* prior_tx = nullptr;
            bool conflict = false;
            bool prior_rx = false;
            for (const auto& previous : event.frames) {
                if (previous.hops.size() != frame.hops.size() + 1 || !follows(frame, previous)) continue;
                const auto* relay = resolve(previous.hops.front(), true);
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
            const auto* last = tx ? tx : conflict ? nullptr : removed;
            const auto* receiver = frame.hops.empty() ? destination : resolve(frame.hops.front(), true);
            if (frame.direction == Direction::Rx) {
                if (receiver == frame.observer || (frame.hops.empty() && event.packet.destination_prefix.empty())) {
                    add(last, frame.observer, tx ? Evidence::Verified : Evidence::Inferred, 0);
                }
            }
            // Once a suffix is observed, retire the older version of that plan.
            if (std::any_of(event.frames.begin(), event.frames.end(),
                            [&](const Frame& next) { return follows(next, frame); })) continue;
            // Direct wire paths are the remaining route. Keep them separate from on-air evidence.
            const auto* prior = last;
            size_t order = 0;
            for (const auto& prefix : frame.hops) {
                const auto* hop = resolve(prefix, true);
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

    for (const auto& [pair, old] : event.current) {
        if (claims.find(pair) == claims.end()) {
            listener_({event.id, pair.first, pair.second, event.packet.type, old.evidence, old.order, Change::Removed});
        }
    }
    for (auto it = claims.begin(); it != claims.end();) {
        const auto candidate = it++;
        const auto& [pair, claim] = *candidate;
        const auto existing = event.current.find(pair);
        if (existing != event.current.end() && existing->second.evidence == claim.evidence) continue;
        if (claim.evidence == Evidence::Remaining) {
            listener_({event.id, pair.first, pair.second, event.packet.type, claim.evidence, claim.order,
                       existing == event.current.end() ? Change::Added : Change::Updated});
            continue;
        }
        const bool observed = event.delivered.find(pair) == event.delivered.end();
        if (observed) {
            if (event.delivered.size() >= limits_.links) {
                ++stats_.route_delivered_drops;
                // Record only published claims. A published plan that cannot be
                // promoted still has to be withdrawn from the listener.
                if (existing != event.current.end()) {
                    const auto old = existing->second;
                    listener_({event.id, pair.first, pair.second, event.packet.type, old.evidence, old.order, Change::Removed});
                }
                claims.erase(candidate);
                continue;
            }
            event.delivered.emplace(pair, claim);
            ++stats_.links;
        }
        listener_({event.id, pair.first, pair.second, event.packet.type, claim.evidence, claim.order,
                   observed ? Change::Added : Change::Updated});
    }
    event.current = std::move(claims);
}

} // namespace meshmon
