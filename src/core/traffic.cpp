#include "traffic.hpp"

#include <algorithm>
#include <tuple>

namespace meshmon {
namespace {
bool matches(const Node* node, const std::string& prefix) {
    return node && !prefix.empty() && node->key.compare(0, prefix.size(), prefix) == 0;
}
} // namespace

Traffic::Traffic(Registry& registry, Listener listener)
    : registry_(registry), listener_(std::move(listener)), registry_revision_(registry.revision()) {}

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

void Traffic::ingest(std::string_view topic, std::string_view payload, int64_t time_ms) {
    const auto kind = topic_type(topic);
    if (kind == Topic::Packets) ++stats_.reports;
    expire(time_ms);
    if (payload.size() > 32768 || topic.size() > 256) return;
    if (kind == Topic::Packets) {
        bool mismatch = false;
        auto observation = packet_report(topic, payload, mismatch);
        if (!observation) {
            ++stats_.rejected;
            return;
        }
        if (mismatch) ++stats_.hash_mismatches;
        observe(std::move(*observation), time_ms);
    } else if (kind == Topic::Status || kind == Topic::Neighbors) {
        registry_report(registry_, topic, payload);
        refresh_on_registry_change();
    }
}

void Traffic::observe(Observation report, int64_t time_ms) {
    expire(time_ms);
    if (report.packet.advert) {
        registry_.update(std::move(*report.packet.advert));
        report.packet.advert.reset();
    }
    if (!report.observer.empty()) registry_.update({report.observer, {}, Role::Unknown, {}}, true);
    auto* observer = registry_.get(report.observer);
    Frame frame{std::move(report.packet.hops), report.packet.hop_width, report.direction, observer};
    auto it = std::find_if(events_.rbegin(), events_.rend(), [&](const Event& event) {
        return event.packet.hash == report.packet.hash && event.packet.flood() == report.packet.flood();
    });
    if (it == events_.rend()) {
        if (events_.size() == event_limit) events_.pop_front();
        events_.push_back({++stats_.events, time_ms_, std::move(report.packet), {std::move(frame)}, {}, {}});
        it = events_.rbegin();
    } else {
        const auto same_frame = [&](const Frame& old) {
            return old.observer == observer && old.direction == frame.direction &&
                   old.width == frame.width && old.hops == frame.hops;
        };
        if (it->frames.size() < observation_limit &&
            std::none_of(it->frames.begin(), it->frames.end(), same_frame)) {
            it->frames.push_back(std::move(frame));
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
        if (!from || !to || from == to || !from->location || !to->location) return;
        const Pair pair{from, to};
        const auto it = claims.find(pair);
        if (it == claims.end()) {
            if (claims.size() < link_limit) claims.emplace(pair, Claim{evidence, static_cast<uint8_t>(order)});
        } else if (evidence > it->second.evidence) {
            it->second = {evidence, static_cast<uint8_t>(order)};
        }
    };
    const auto exact_transmitter = [&](const Frame& frame) -> const Node* {
        const Node* sender = nullptr;
        for (const auto& candidate : event.frames) {
            if (candidate.direction != Direction::Tx || !candidate.observer ||
                candidate.hops != frame.hops || candidate.width != frame.width) continue;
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
    const auto signed_sender = registry_.get(event.packet.sender_key);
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
            const auto* tx = exact_transmitter(frame);
            const Node* removed = nullptr;
            bool conflict = false;
            for (const auto& previous : event.frames) {
                if (previous.width != frame.width || previous.hops.size() != frame.hops.size() + 1 ||
                    !std::equal(frame.hops.begin(), frame.hops.end(), previous.hops.begin() + 1)) continue;
                const auto* relay = resolve(previous.hops.front(), true);
                if (!relay || (removed && removed != relay) || (tx && tx != relay)) {
                    conflict = true;
                    continue;
                }
                removed = relay;
                auto* prior_tx = exact_transmitter(previous);
                add(prior_tx, relay, previous.direction == Direction::Rx && previous.observer == relay
                    ? Evidence::Verified : Evidence::Inferred, 0);
            }
            ambiguous |= conflict;
            const auto* last = tx ? tx : conflict ? nullptr : removed;
            const auto* receiver = frame.hops.empty() ? destination : resolve(frame.hops.front(), true);
            if (frame.direction == Direction::Rx) {
                if (receiver == frame.observer || (frame.hops.empty() && event.packet.destination_prefix.empty())) {
                    add(last, frame.observer, tx ? Evidence::Verified : Evidence::Inferred, 0);
                }
            }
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
    for (const auto& [pair, claim] : claims) {
        const auto existing = event.current.find(pair);
        if (existing != event.current.end() && existing->second.evidence == claim.evidence) continue;
        auto delivered = event.delivered.find(pair);
        if (delivered == event.delivered.end()) {
            if (event.delivered.size() >= link_limit) continue;
            delivered = event.delivered.emplace(pair, Claim{Evidence::Remaining, 0}).first;
        }
        const bool observed = claim.evidence != Evidence::Remaining && delivered->second.evidence == Evidence::Remaining;
        const auto change = observed || (claim.evidence == Evidence::Remaining && existing == event.current.end())
            ? Change::Added : Change::Updated;
        if (observed) {
            ++stats_.links;
            delivered->second.evidence = claim.evidence;
        }
        listener_({event.id, pair.first, pair.second, event.packet.type, claim.evidence, claim.order, change});
    }
    event.current = std::move(claims);
}

} // namespace meshmon
