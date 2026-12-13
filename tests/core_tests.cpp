#include "core/traffic.hpp"
#include "core/map.hpp"
#include "core/node_flash.hpp"
#include "core/public_chat.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

using namespace meshmon;

namespace {

void require(bool condition, const char* text, int line) {
    if (!condition) {
        std::cerr << "line " << line << ": " << text << '\n';
        std::exit(1);
    }
}
#define CHECK(...) require((__VA_ARGS__), #__VA_ARGS__, __LINE__)

std::string key(const std::string& prefix) {
    return prefix + std::string(64 - prefix.size(), '0');
}

void packet_tests() {
    const auto direct = decode("020071F7829AF61CFA42E874AE8534BFA846A4C8F881");
    CHECK(direct && direct->route == Route::Direct && direct->type == 0 && direct->hops.empty());
    CHECK(hash_text(direct->hash) == "89387e94a9ddc6a5");
    CHECK(direct->sender_prefix == "f7" && direct->destination_prefix == "71");

    const auto scoped = decode("1427290000814B766181661DFE735EAB99CFBC2E796A4DD050DAD93E21F4B1238E383C3497959DE96ABFABA4");
    CHECK(scoped && scoped->route == Route::TransportFlood && scoped->hop_width == 3);
    CHECK(scoped->hops == std::vector<std::string>{"4b7661"});
    CHECK(hash_text(scoped->hash) == "8d4bc684637c1c5c");
    const auto flood = decode("1502aabb123456");
    const auto wide = decode("1542aabbccdd123456");
    CHECK(flood && wide && flood->hash == wide->hash);
    CHECK(flood->hops == std::vector<std::string>{"aa", "bb"});
    CHECK(wide->hops == std::vector<std::string>{"aabb", "ccdd"});
    CHECK(!decode("") && !decode("15") && !decode("15q012") && !decode("10"));
    CHECK(!decode("150211") && !decode("15c100000000112233") && !decode("15bf112233"));
    CHECK(!decode("5600112233") && !decode("1200aabb"));
    CHECK(!decode("1500" + std::string(370, '1')));
    const auto trace0 = decode("2600000000000000000000");
    const auto trace1 = decode("26012a000000000000000000");
    CHECK(trace0 && trace1 && trace0->hash != trace1->hash && trace1->hops.empty());
    CHECK(hash_text(trace1->hash) == "27932412ab11f03f");

    const std::string signed_advert =
        "12003D21F8995022FCB975FE3B8661B91D5972D4B0006D49C743601AB8714C53CE4A"
        "87CB1A6BB1867807EA96F21D61EF9F122AD0D1FBE6BD46DA7CA0960D7A29D851E3B0F3487BDF51B0739B12C9E4104A7C079160A3BFFC0E97322CA895A7471DF786A17F0E92CD0C7F03CD0CFA0053452D4E524B2D4A6C6273546F6C69";
    const auto adv = decode(signed_advert);
    CHECK(adv && adv->advert && adv->sender_key == "3d21f8995022fcb975fe3b8661b91d5972d4b0006d49c743601ab8714c53ce4a");
    CHECK(adv->advert->name == "SE-NRK-JlbsToli" && adv->advert->role == Role::Repeater);
    CHECK(adv->advert->location && adv->advert->location->lat > 58 && adv->advert->location->lat < 59);
    CHECK(hash_text(adv->hash) == "04cd20d81cb7d989");
    CHECK(!decode(signed_advert.substr(0, signed_advert.size() - 2) + "ab"));
}

void observer_tests() {
    bool mismatch = false;
    const auto topic = "meshcore/LPI/" + key("aa") + "/packets";
    auto report = packet_report(topic, R"({"raw":"1501bb112233","direction":"tx","len":"7"})", mismatch);
    CHECK(report && report->direction == Direction::Unknown);
    CHECK(report->observer == key("aa") && !mismatch);
    report = packet_report(topic, R"({"raw":"1501bb112233","direction":"TX","len":6,"hash":"0123456789ABCDEF"})", mismatch);
    CHECK(report && report->direction == Direction::Tx && mismatch);
    CHECK(!packet_report(topic, R"({"raw":[123]})", mismatch));
}

void viewport_tests() {
    CHECK(web_mercator({0, 0}).x == 524288);
    CHECK(web_mercator({0, 0}).y == 524288);
    const auto linkoping = web_mercator({58.411, 15.621});
    const auto norrkoping = web_mercator({58.590, 16.184});
    CHECK(norrkoping.x > linkoping.x && norrkoping.y < linkoping.y);
    Viewport view;
    const auto before = view.screen(linkoping);
    view.zoom(2.0, before);
    const auto anchored = view.screen(linkoping);
    CHECK(std::abs(anchored.x - before.x) < 0.01 && std::abs(anchored.y - before.y) < 0.01);
    view.pan(30, 25);
    const auto panned = view.screen(linkoping);
    CHECK(std::abs(panned.x - anchored.x - 30) < 0.01 && std::abs(panned.y - anchored.y - 25) < 0.01);
    view.reset();
    CHECK(std::abs(view.screen(linkoping).x - before.x) < 0.01);
    MapData map;
    std::istringstream malformed("LPM2");
    CHECK(!map.load(malformed));
}

void registry_tests(const std::string& captures) {
    Registry region;
    std::ifstream input(captures + "/meshat-corescope-lpi.json");
    CHECK(region.import(input) && region.size() == 101);
    size_t positioned = 0;
    for (size_t i = 1; i <= region.size(); ++i) if (region.location(NodeId(i))) ++positioned;
    CHECK(positioned > 50);
    std::stringstream storage;
    region.write(storage);
    Registry loaded;
    CHECK(loaded.import(storage) && loaded.size() == 101);
    Registry page;
    std::ifstream example(captures + "/meshat-corescope-nodes.json");
    CHECK(page.import(example) && page.size() == 50);
    CHECK(!position(0, 0) && !position(91, 4) && position(0, 4));

    Registry registry;
    registry.update({key("bbbbcc"), "Known", Role::Repeater, position(58, 15)});
    registry.update({key("bbaa11"), "Unknown position", Role::Repeater, position(0, 0)});
    CHECK(registry.resolve("bb", true).match == Match::Ambiguous);
    CHECK(registry.resolve("bbbb", true).node != 0);
    CHECK(registry.resolve("bbaa11", true).node && !registry.location(registry.resolve("bbaa11", true).node));
    CHECK(registry.resolve("bbaa10", true).match == Match::Unknown);
    registry_report(registry, "meshcore/LPI/" + key("dd01") + "/status",
                    R"({"origin":"Observer","lat":"58.4","lon":15.6,"repeat":"on"})");
    CHECK(registry.get(key("dd01")) && registry.location(registry.get(key("dd01"))));
}

struct Result {
    std::string from, to;
    Change change;
    Evidence evidence;
    uint64_t event;
};
void traffic_tests() {
    Registry registry;
    for (const auto* prefix : {"aa", "bb", "cc", "dd", "ee"}) {
        registry.update({key(prefix), prefix, Role::Repeater, position(58, 15)});
    }
    registry.update({key("ff"), "Without coordinates", Role::Repeater, {}});
    std::vector<Result> output;
    Traffic traffic(registry, [&](const Link& link) {
        output.push_back({registry.key(link.from).substr(0, 2), registry.key(link.to).substr(0, 2),
                          link.change, link.evidence, link.event});
    });
    const auto sent = [&](std::string_view raw, const std::string& observer, Direction direction, int64_t time) {
        const auto packet = decode(raw);
        CHECK(packet.has_value());
        traffic.observe({*packet, key(observer), direction}, time);
    };
    const auto count = [&](const char* from, const char* to, Change change, Evidence evidence) {
        return std::count_if(output.begin(), output.end(), [&](const Result& row) {
            return row.from == from && row.to == to && row.change == change && row.evidence == evidence;
        });
    };
    sent("1500112233", "aa", Direction::Tx, 0);
    sent("1500112233", "bb", Direction::Rx, 2);
    sent("1500112233", "bb", Direction::Rx, 3);
    sent("1501bb112233", "bb", Direction::Tx, 4);
    sent("1501bb112233", "cc", Direction::Rx, 5);
    sent("1501bb112233", "dd", Direction::Rx, 6);
    sent("1502bbff112233", "ee", Direction::Rx, 7);
    CHECK(traffic.stats().events == 1 && traffic.stats().links == 3);
    CHECK(count("aa", "bb", Change::Added, Evidence::Verified) == 1);
    CHECK(count("bb", "cc", Change::Added, Evidence::Verified) == 1);
    CHECK(count("bb", "dd", Change::Added, Evidence::Verified) == 1);
    CHECK(count("bb", "ee", Change::Added, Evidence::Inferred) == 0);
    sent("1500112233", "aa", Direction::Tx, 21000);
    sent("1500112233", "bb", Direction::Rx, 21002);
    CHECK(traffic.stats().events == 2);
    CHECK(count("aa", "bb", Change::Added, Evidence::Verified) == 2);

    traffic.reset();
    output.clear();
    sent("0202bbccddaa1234", "aa", Direction::Tx, 0);
    CHECK(count("aa", "bb", Change::Added, Evidence::Remaining) == 1);
    sent("0202bbccddaa1234", "bb", Direction::Rx, 1);
    CHECK(count("aa", "bb", Change::Added, Evidence::Verified) == 1);
    sent("0201ccddaa1234", "bb", Direction::Tx, 2);
    sent("0201ccddaa1234", "cc", Direction::Rx, 3);
    sent("0200ddaa1234", "cc", Direction::Tx, 4);
    sent("0200ddaa1234", "dd", Direction::Rx, 5);
    CHECK(traffic.stats().events == 1 && traffic.stats().links == 3);
    CHECK(count("bb", "cc", Change::Added, Evidence::Verified) == 1);
    CHECK(count("cc", "dd", Change::Added, Evidence::Verified) == 1);

    traffic.reset();
    output.clear();
    sent("1501cc112233", "ee", Direction::Rx, 0);
    CHECK(count("cc", "ee", Change::Added, Evidence::Inferred) == 1);
    registry.update({key("cc22"), "Colliding repeater", Role::Repeater, {}});
    sent("1501cc112233", "ee", Direction::Rx, 1);
    CHECK(count("cc", "ee", Change::Removed, Evidence::Inferred) == 1);
    CHECK(traffic.stats().ambiguous_events == 1);
}

void chat_and_route_budget_tests() {
    // Reference decoder's Public packet, with the same payload on two paths.
    const std::string raw = "150011C3C1354D619BAE9590E4D177DB7EEAF982F5BDCF78005D75157D9535FA90178F785D";
    const auto long_path = "1511" + std::string(34, 'a') + raw.substr(4);
    CHECK(wire_fingerprint(raw) && wire_fingerprint(raw) == wire_fingerprint(long_path));
    std::array<uint8_t, 255> bytes;
    auto length = packet_bytes(long_path, bytes.data(), bytes.size());
    PublicChat message;
    CHECK(decode_public_chat(bytes.data(), length, message) == ChatDecode::Ok);
    CHECK(message.sent_at == 1758484279);
    bytes[length - 1] ^= 1;
    CHECK(decode_public_chat(bytes.data(), length, message) == ChatDecode::Mac);
    // An authentic Public frame with a UTF-8 character cut at the byte limit.
    length = packet_bytes("1500111481cc026f8c633c2e6211ec9bb1c592b1ba26f6894e3dad61ccb8d54652c348d7f4",
                          bytes.data(), bytes.size());
    CHECK(decode_public_chat(bytes.data(), length, message) == ChatDecode::Ok);
    CHECK(std::string_view(message.text.data()) == "Åsa: Grön?");

    struct Seen { uint64_t event; bool first; size_t hops; };
    static std::vector<Seen> reports;
    Registry registry;
    Traffic traffic(registry, [](const Link&) {}, {6, 4, 12, 16}, nullptr,
                    [](const Observation& observation, uint64_t event, bool first, int64_t) {
        reports.push_back({event, first, observation.packet.hops.size()});
    });
    const auto topic = "meshcore/LPI/" + key("aa") + "/packets";
    CHECK(traffic.ingest(topic, "{\"raw\":\"" + long_path + "\"}", 1));
    CHECK(traffic.ingest("meshcore/LPI/bridge/packets", "{\"raw\":\"" + raw
                         + "\",\"origin_id\":\"" + key("bb") + "\"}", 2));
    CHECK(traffic.stats().reports == 2 && traffic.stats().events == 1 && traffic.stats().rejected == 0);
    CHECK(traffic.stats().hop_capacity_drops == 1);
    CHECK(reports.size() == 2 && reports[0].first && !reports[1].first);
    CHECK(reports[0].event == reports[1].event && reports[0].hops == 17);
}

void node_snapshot_tests() {
    const auto source_key = [](size_t i) {
        char hex[9];
        // Spread consecutive IDs across the sorted index so insertion order differs from key order.
        std::snprintf(hex, sizeof hex, "%08x", uint32_t(i * 2654435761U));
        return key(hex);
    };
    Registry source;
    for (size_t i = 1; i <= 2000; ++i) {
        CHECK(source.update({source_key(i), "Östra Åby", Role::Repeater, position(58.4, 15.6), 100}));
    }
    const auto capacity = 320 * 1024;
    const auto close_file = [](FILE* file) { std::fclose(file); };
    auto file = std::unique_ptr<FILE, decltype(close_file)>(std::tmpfile(), close_file);
    CHECK(file && source.write_binary(file.get()));
    const auto disk = check_node_file(file.get(), capacity);
    CHECK(disk && disk->count == 2000);

    struct SimulatedFlash {
        std::vector<uint8_t> bytes;
        int stops_after = -1;
        size_t writes = 0, erases = 0;
    } fake{std::vector<uint8_t>(capacity, 0xff)};
    const NodeFlash flash{4096, fake.bytes.size(), fake.bytes.data(), &fake,
        [](void* device, size_t offset, size_t size) {
            auto& target = *static_cast<SimulatedFlash*>(device);
            ++target.erases;
            if (target.stops_after == 0) {
                std::fill_n(target.bytes.data() + offset, 16, 0xff);
                return false;
            }
            if (target.stops_after > 0) --target.stops_after;
            std::fill_n(target.bytes.data() + offset, size, 0xff);
            return true;
        },
        [](void* device, size_t offset, const void* data, size_t size) {
            auto& target = *static_cast<SimulatedFlash*>(device);
            ++target.writes;
            const size_t written = target.stops_after == 0 ? 8 : size;
            if (target.stops_after > 0) --target.stops_after;
            const auto* bytes = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < written; ++i) target.bytes[offset + i] &= bytes[i];
            return written == size;
        }};
    std::array<uint8_t, 4096> sector;
    CHECK(install_node_flash(file.get(), *disk, flash, sector.data()));
    const auto old = NodeSnapshot::open(fake.bytes.data(), fake.bytes.size());
    CHECK(old && old->crc == disk->crc && fake.erases == 71);

    Registry live(4, capacity);
    CHECK(live.prepare(old->count));
    live.attach(*old);
    for (size_t i = 1; i <= 2000; ++i) CHECK(live.get(source_key(i)) == i);
    const auto first_key = source_key(1);
    const auto original = live.get(first_key);
    CHECK(live.name(original) == "Östra Åby");
    CHECK(live.resolve(first_key.substr(0, 6), true).node == original);
    const auto collision = key(first_key.substr(0, 6) + "ff");
    CHECK(live.update({collision, "Lambohov", Role::Unknown, {}}));
    CHECK(live.resolve(first_key.substr(0, 6), true).match == Match::Ambiguous);
    CHECK(live.update({collision, "Lambohov", Role::Companion, {}}));
    CHECK(live.resolve(first_key.substr(0, 6), true).node == original);
    CHECK(live.resolve(first_key.substr(0, 6), false).match == Match::Ambiguous);
    CHECK(live.update({first_key, "Ny position", Role::Repeater, position(58.45, 15.6), 101}));
    CHECK(live.location(original)->lat == 58.45);
    CHECK(!live.update({first_key, "Gammal position", Role::Repeater, position(58.3, 15.6), 100}));
    live.count_report(first_key);
    CHECK(live.activity(original).reports == 1);

    auto updated = std::unique_ptr<FILE, decltype(close_file)>(std::tmpfile(), close_file);
    CHECK(updated && live.write_binary(updated.get()));
    const auto committed = check_node_file(updated.get(), capacity);
    CHECK(committed && committed->count == 2001);
    live.unmap();
    fake.stops_after = 2;
    CHECK(!install_node_flash(updated.get(), *committed, flash, sector.data()));
    CHECK(!NodeSnapshot::open(fake.bytes.data(), fake.bytes.size()));
    CHECK(check_node_file(updated.get(), capacity)->crc == committed->crc);

    // Rebuild using exactly the same SD generation after a simulated power cut.
    fake.stops_after = -1;
    fake.erases = 0;
    CHECK(install_node_flash(updated.get(), *committed, flash, sector.data()));
    CHECK(fake.erases < 8);
    const auto recovered = NodeSnapshot::open(fake.bytes.data(), fake.bytes.size());
    CHECK(recovered && recovered->crc == committed->crc);
    live.attach(*recovered);
    CHECK(live.get(first_key) == original && live.name(original) == "Ny position");
    CHECK(live.activity(original).reports == 1 && live.get(collision) == 2001);

    Registry limited(1, node_file_size(2001));
    CHECK(limited.prepare(recovered->count));
    limited.attach(*recovered);
    CHECK(!limited.update({key("faff00"), "Over capacity"}));
    CHECK(limited.resolve("faffff", true).match == Match::Ambiguous);
    CHECK(limited.resolve(first_key.substr(0, 6), true).node == original);
}

void compact_reconstruction_budget_tests() {
    Registry registry;
    for (const auto* prefix : {"aa", "bb", "cc"}) {
        registry.update({key(prefix), prefix, Role::Repeater, position(58, 15)});
    }
    std::vector<Result> output;
    Traffic traffic(registry, [&](const Link& link) {
        output.push_back({registry.key(link.from).substr(0, 2), registry.key(link.to).substr(0, 2),
                          link.change, link.evidence, link.event});
    }, {6, 2, 12, 16, 1});
    const auto send = [&](const char* raw, const char* observer, Direction direction) {
        const auto packet = decode(raw);
        CHECK(packet.has_value());
        traffic.observe({*packet, key(observer), direction}, 0);
    };
    send("1500112233", "aa", Direction::Tx);
    send("1500112233", "bb", Direction::Rx); // Shared zero-hop path fits in one byte.
    send("1500112233", "bb", Direction::Rx); // A retained duplicate takes no space.
    CHECK(output.size() == 1 && output[0].from == "aa" && output[0].to == "bb");
    CHECK(output[0].evidence == Evidence::Verified && traffic.stats().frame_capacity_drops == 0);
    send("1500112233", "cc", Direction::Rx);
    CHECK(output.size() == 1 && traffic.stats().frame_capacity_drops == 1);
    send("1500112233", "cc", Direction::Rx);
    CHECK(traffic.stats().frame_capacity_drops == 2);

    traffic.reset();
    send("1500112233", "aa", Direction::Tx);
    send("1501aa112233", "bb", Direction::Rx); // Slot available, packed path budget exhausted.
    CHECK(traffic.stats().frame_capacity_drops == 1 && traffic.stats().hop_capacity_drops == 0);
}
} // namespace

int main(int argc, char** argv) {
    CHECK(argc == 2);
    packet_tests();
    observer_tests();
    viewport_tests();
    registry_tests(argv[1]);
    node_snapshot_tests();
    traffic_tests();
    chat_and_route_budget_tests();
    compact_reconstruction_budget_tests();
    std::cout << "core tests passed\n";
}
