#include "linux/scene.hpp"
#include "linux/sources.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace meshmon;

constexpr int width = Viewport::width;
constexpr int map_height = Viewport::height;
constexpr int height = 320;
constexpr int64_t first_trace_ms = 104031; // Epradius02 -> SE-NRK-JlbsMC
constexpr int64_t short_trace_ms = 128603; // SE-NRK-JlbsToli -> SE-NRK-JlbsEagle
using Frame = std::array<uint16_t, width * height>;

void check(bool result, const std::string& context) {
    if (!result) throw std::runtime_error(context);
}

uint32_t test_tick = 0;

class Display {
public:
    Display() {
        lv_init();
        lv_tick_set_cb([]() { return test_tick; });
        display_ = lv_display_create(width, height);
        lv_display_set_color_format(display_, LV_COLOR_FORMAT_RGB565);
        lv_display_set_buffers(display_, buffer_.data(), nullptr, sizeof buffer_, LV_DISPLAY_RENDER_MODE_PARTIAL);
        lv_display_set_user_data(display_, this);
        lv_display_set_flush_cb(display_, [](lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
            auto& target = static_cast<Display*>(lv_display_get_user_data(display))->pixels_;
            const auto* source = reinterpret_cast<const uint16_t*>(pixels);
            const auto count = lv_area_get_width(area);
            for (int y = area->y1; y <= area->y2; ++y) {
                std::copy_n(source, count, target.begin() + y * width + area->x1);
                source += count;
            }
            lv_display_flush_ready(display);
        });
    }

    ~Display() { lv_deinit(); }

    const Frame& render(Scene& scene, int64_t now_ms, const TrafficStats& stats) {
        test_tick = static_cast<uint32_t>(now_ms);
        scene.frame(now_ms, SourceState::Finished, false, stats);
        lv_refr_now(display_);
        return pixels_;
    }

private:
    lv_display_t* display_;
    alignas(8) std::array<uint16_t, width * 24> buffer_{};
    Frame pixels_{};
};

std::array<int, 3> rgb(uint16_t pixel) {
    return {((pixel >> 11) & 31) * 255 / 31, ((pixel >> 5) & 63) * 255 / 63, (pixel & 31) * 255 / 31};
}

void save(const std::filesystem::path& output, const std::string& name, const Frame& frame) {
    if (output.empty()) return;
    std::ofstream file(output / (name + ".ppm"), std::ios::binary);
    file << "P6\n" << width << ' ' << height << "\n255\n";
    for (const auto pixel : frame) for (const auto channel : rgb(pixel)) file.put(static_cast<char>(channel));
    check(bool(file), "could not write screenshot " + name);
}

struct Difference {
    int changed = 0;
    int high_contrast = 0;
    int energy = 0;
};

Difference difference(const Frame& baseline, const Frame& current, const lv_area_t& region) {
    Difference result;
    for (int y = region.y1; y <= region.y2; ++y) {
        for (int x = region.x1; x <= region.x2; ++x) {
            const auto i = y * width + x;
            if (baseline[i] == current[i]) continue;
            const auto before = rgb(baseline[i]), after = rgb(current[i]);
            const auto contrast = std::max({std::abs(after[0] - before[0]), std::abs(after[1] - before[1]),
                                            std::abs(after[2] - before[2])});
            ++result.changed;
            if (contrast >= 48) ++result.high_contrast;
            result.energy += contrast;
        }
    }
    return result;
}

void check_linear_fade(const Frame& baseline, const Frame& full, const Frame& current,
                       const lv_area_t& region, int seconds, const std::string& name) {
    const double opacity = (180 - seconds) / 180.0;
    int max_error = 0;
    for (int y = region.y1; y <= region.y2; ++y) {
        for (int x = region.x1; x <= region.x2; ++x) {
            const auto i = y * width + x;
            const auto background = rgb(baseline[i]), stroke = rgb(full[i]), actual = rgb(current[i]);
            for (size_t channel = 0; channel < actual.size(); ++channel) {
                const auto expected = std::lround(background[channel] + opacity * (stroke[channel] - background[channel]));
                max_error = std::max(max_error, int(std::abs(actual[channel] - expected)));
            }
        }
    }
    // Allow rounding when a partially transparent layer is blended into RGB565.
    check(max_error <= 12, name + " non-linear pixel blend at " + std::to_string(seconds) +
          "s, maximum error=" + std::to_string(max_error));
}

lv_area_t trace_area(Viewport& view, const Link& link, const Registry& registry) {
    const auto a = view.screen(web_mercator(*registry.location(link.from)));
    const auto b = view.screen(web_mercator(*registry.location(link.to)));
    constexpr int margin = 14;
    return {std::max(0, int(std::floor(std::min(a.x, b.x))) - margin),
            std::max(0, int(std::floor(std::min(a.y, b.y))) - margin),
            std::min(width - 1, int(std::ceil(std::max(a.x, b.x))) + margin),
            std::min(map_height - 1, int(std::ceil(std::max(a.y, b.y))) + margin)};
}

void first_events(const std::filesystem::path& capture, const std::filesystem::path& registry_path) {
    Registry registry;
    std::ifstream input(registry_path);
    check(registry.import(input), "could not load registry");
    const auto no_link = [](const Link&) { throw std::runtime_error("unpositionable packet drew a link"); };
    Traffic traffic(registry, no_link);
    ReplaySource replay(capture, 1, false);
    replay.start(0);
    while (const auto msg = replay.poll(57060)) traffic.ingest(msg->topic, msg->payload, msg->time_ms);
    check(traffic.stats().events == 3 && traffic.stats().links == 0,
          "first three packet events should have zero geographic links");
}

Message captured_report(const std::filesystem::path& path, int64_t time_ms) {
    ReplaySource replay(path, 1, false);
    replay.start(0);
    while (auto msg = replay.poll(time_ms)) {
        if (msg->time_ms == time_ms) return std::move(*msg);
    }
    throw std::runtime_error("sample report missing from capture");
}

void verify_trace(Display& display, const MapData& map, const std::filesystem::path& registry_path,
                  const Message& msg, bool dark, const std::filesystem::path& output) {
    Registry registry;
    std::ifstream input(registry_path);
    check(registry.import(input), "could not load registry");
    Scene scene(registry, map);
    if (dark) scene.toggle_theme();
    const bool short_hop = msg.time_ms == short_trace_ms;
    const auto evidence = short_hop ? Evidence::Verified : Evidence::Inferred;
    const std::string name = std::string(dark ? "dark" : "light") + (short_hop ? "-short" : "-long");
    int64_t now = test_tick + 100;
    const auto first_activity = now;
    Link received{};
    Traffic traffic(registry, [&](const Link& link) {
        check(link.change == Change::Added && link.evidence == evidence, name + " unexpected link");
        received = link;
        scene.on_link(link, now);
    });

    const Frame baseline = display.render(scene, now, traffic.stats());
    traffic.ingest(msg.topic, msg.payload, msg.time_ms);
    check(traffic.stats().links == 1 && received.from && received.to, name + " must deliver exactly one link");
    Viewport view;
    auto region = trace_area(view, received, registry);
    // Capture the same trace at full opacity without the separate packet animation.
    scene.clear();
    Link reference = received;
    reference.change = Change::Updated;
    scene.on_link(reference, now);
    const Frame full = display.render(scene, now, traffic.stats());
    check(difference(baseline, full, region).high_contrast >= 12, name + " opaque trace was hidden");
    save(output, name + "-0s", full);

    scene.clear();
    traffic.reset();
    traffic.ingest(msg.topic, msg.payload, msg.time_ms);
    int prior = 0;
    // Feed the individual report unchanged and advance only the presentation clock.
    for (const auto age : {0, 10, 30, 60, 90, 120, 175, 180}) {
        now = first_activity + age * 1000;
        const auto& frame = display.render(scene, now, traffic.stats());
        if (age != 0 && age != 175) save(output, name + "-" + std::to_string(age) + "s", frame);
        const auto diff = difference(baseline, frame, region);
        std::cout << name << ' ' << age << "s changed=" << diff.changed
                  << " contrast=" << diff.high_contrast << " energy=" << diff.energy << '\n';
        if (age == 180) {
            check(diff.changed == 0, name + " trace remained at expiry");
            continue;
        }
        if (age > 0) check_linear_fade(baseline, full, frame, region, age, name);
        if (age == 175) {
            check(diff.changed > 0 && diff.energy < prior, name + " trace expired early or did not fade");
            continue;
        }
        check(diff.changed >= 12, name + " trace has too few visible pixels at " + std::to_string(age) + "s");
        if (age > 0) {
            if (prior) check(diff.energy < prior, name + " trace did not fade");
            prior = diff.energy;
        }
        if (age == 10) check(scene.trail_count() == 0, name + " packet animation still active at 10s");
    }

    scene.on_link(received, ++now);
    now += 90'000;
    Link refreshed = received;
    ++refreshed.event;
    refreshed.type = received.type == 4 ? 5 : 4;
    scene.on_link(refreshed, now);
    const auto& after_refresh = display.render(scene, now + 4'000, traffic.stats());
    check_linear_fade(baseline, full, after_refresh, region, 4, name + " after refresh");
    now += 4'000;
    scene.clear();

    const auto anchor = view.screen(web_mercator(*registry.location(received.from)));
    scene.zoom(2.0, anchor);
    view.zoom(2.0, anchor);
    scene.pan(-40, 30);
    view.pan(-40, 30);
    region = trace_area(view, received, registry);
    const Frame moved_baseline = display.render(scene, ++now, traffic.stats());
    traffic.reset();
    traffic.ingest(msg.topic, msg.payload, msg.time_ms);
    now += 60'000;
    const auto& moved = display.render(scene, now, traffic.stats());
    save(output, name + "-zoom-pan", moved);
    check(difference(moved_baseline, moved, region).high_contrast >= 12, name + " trace lost after zoom/pan");
}
} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 4 || argc == 5, "usage: trace_replay MAP CAPTURE REGISTRY [SCREENSHOTS]");
        const std::filesystem::path output = argc == 5 ? argv[4] : "";
        if (!output.empty()) std::filesystem::create_directories(output);
        MapData map;
        std::ifstream input(argv[1], std::ios::binary);
        check(map.load(input), "could not load map");
        first_events(argv[2], argv[3]);
        Display display;
        for (const auto time_ms : {short_trace_ms, first_trace_ms}) {
            const auto sample = captured_report(argv[2], time_ms);
            for (const bool dark : {false, true}) verify_trace(display, map, argv[3], sample, dark, output);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
