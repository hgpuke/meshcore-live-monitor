#include "scene.hpp"
#include "sdl_api.hpp"
#include "sources.hpp"

#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>
#include <unistd.h>

namespace {
using namespace meshmon;

constexpr int W = Viewport::width;
constexpr int H = 320;
constexpr int buffer_rows = 24;
volatile std::sig_atomic_t finished = false;

constexpr char default_nodes[] = "captures/meshat-corescope-lpi.json";
constexpr char default_node_cache[] = "data/nodes-lpi.mnr";

struct Options {
    bool live = false, loop = false, refresh = false;
    double speed = 1, duration = 0;
    std::string capture = "captures/lpi-10min.jsonl";
    std::string nodes = default_nodes;
    std::string cache = default_node_cache;
    std::string map = "data/lpi.lpm";
    std::string screenshot;
    Broker broker;
};

void help() {
    std::cout << R"(MeshCore Live Monitor – 480 × 320
  --replay FIL     Starta Replay med en JSONL-fil
  --live           Starta med MQTT från Meshat.se
  --speed TAL      Uppspelningshastighet. 1 = original, 0 = utan väntan
  --loop           Börja om automatiskt vid slutet av inspelningen
  --nodes FIL      Lokalt CoreScope-register
  --refresh-nodes  Hämta LPI-registret även i Replay
  --node-cache FIL Fil för senast kända noddata
  --no-cache       Kör utan nodcache
  --map FIL        Lokalt LPM-kartunderlag
  --run-for SEK    Kör i ett angivet antal sekunder
  --screenshot FIL Spara sista bildrutan som PPM
  --broker VÄRD    Ange MQTT-broker för verifiering
  --port PORT      Ange brokerns TLS-port
  --ca FIL         Ange CA för brokerns servercertifikat

Klicka på datakällan eller använd L/R för att växla. Dra för att panorera.
Tryck T för tema, +/− för zoom, 0 för återställning och Esc för att avsluta.
)";
}

double number(const std::string& value, double minimum, double maximum) {
    size_t read = 0;
    const auto parsed = std::stod(value, &read);
    if (read != value.size() || !std::isfinite(parsed) || parsed < minimum || parsed > maximum) {
        throw std::invalid_argument("Ogiltigt tal: " + value);
    }
    return parsed;
}

Options options(int argc, char** argv) {
    Options config;
    if (const char* user = std::getenv("MESHCORE_MQTT_USERNAME")) config.broker.user = user;
    if (const char* pass = std::getenv("MESHCORE_MQTT_PASSWORD")) config.broker.password = pass;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto value = [&]() -> std::string {
            if (++i == argc) throw std::invalid_argument("Argument saknas för " + arg);
            return argv[i];
        };
        if (arg == "--help" || arg == "-h") {
            help();
            std::exit(0);
        } else if (arg == "--live") config.live = true;
        else if (arg == "--replay") { config.live = false; config.capture = value(); }
        else if (arg == "--speed") config.speed = number(value(), 0, 10000);
        else if (arg == "--run-for") config.duration = number(value(), 0.001, 86400);
        else if (arg == "--loop") config.loop = true;
        else if (arg == "--nodes") config.nodes = value();
        else if (arg == "--node-cache") config.cache = value();
        else if (arg == "--no-cache") config.cache.clear();
        else if (arg == "--refresh-nodes") config.refresh = true;
        else if (arg == "--map") config.map = value();
        else if (arg == "--screenshot") config.screenshot = value();
        else if (arg == "--broker") config.broker.host = value();
        else if (arg == "--ca") config.broker.ca_file = value();
        else if (arg == "--port") {
            const auto port = number(value(), 1, 65535);
            if (port != std::floor(port)) throw std::invalid_argument("Ogiltig MQTT-port");
            config.broker.port = static_cast<int>(port);
        } else throw std::invalid_argument("Okänt argument " + arg);
    }
    return config;
}

struct Display {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    lv_display_t* lv = nullptr;
    alignas(8) std::array<uint16_t, W * buffer_rows> pixels{};
    bool changed = true;

    void start() {
        if (SDL_Init(SDL_INIT_VIDEO) != 0) throw std::runtime_error(SDL_GetError());
        window = SDL_CreateWindow("MeshCore Live Monitor", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, 0);
        if (!window) throw std::runtime_error(SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        if (!renderer) throw std::runtime_error(SDL_GetError());
        const auto rgb565 = SDL_MasksToPixelFormatEnum(16, 0xf800, 0x07e0, 0x001f, 0);
        texture = SDL_CreateTexture(renderer, rgb565, SDL_TEXTUREACCESS_STREAMING, W, H);
        if (!texture) throw std::runtime_error(SDL_GetError());
        lv_init();
        lv_tick_set_cb([]() { return static_cast<uint32_t>(monotonic_ms()); });
        lv = lv_display_create(W, H);
        if (!lv) throw std::runtime_error("Kunde inte skapa LVGL-display");
        lv_display_set_color_format(lv, LV_COLOR_FORMAT_RGB565);
        lv_display_set_buffers(lv, pixels.data(), nullptr, sizeof pixels, LV_DISPLAY_RENDER_MODE_PARTIAL);
        lv_display_set_user_data(lv, this);
        lv_display_set_flush_cb(lv, [](lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
            auto& out = *static_cast<Display*>(lv_display_get_user_data(display));
            const SDL_Rect region{area->x1, area->y1, lv_area_get_width(area), lv_area_get_height(area)};
            if (SDL_UpdateTexture(out.texture, &region, pixels, region.w * 2) != 0) {
                std::cerr << "SDL " << SDL_GetError() << '\n';
                finished = true;
            }
            out.changed = true;
            lv_display_flush_ready(display);
        });
    }

    ~Display() {
        if (lv) {
            lv_display_delete(lv);
            lv_deinit();
        }
        if (texture) SDL_DestroyTexture(texture);
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
    }

    void present() {
        if (!changed) return;
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
        changed = false;
    }

    void screenshot(const std::string& path) {
        std::vector<char> image(W * H * 3);
        // Read a fresh copy. The back buffer is undefined after SDL_RenderPresent.
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        const uint32_t rgb24 = SDL_MasksToPixelFormatEnum(24, 0x0000ff, 0x00ff00, 0xff0000, 0);
        if (SDL_RenderReadPixels(renderer, nullptr, rgb24, image.data(), W * 3) != 0) {
            throw std::runtime_error(SDL_GetError());
        }
        std::ofstream output(path, std::ios::binary);
        output << "P6\n" << W << ' ' << H << "\n255\n";
        output.write(image.data(), image.size());
        if (!output) throw std::runtime_error("Kunde inte spara skärmbilden");
    }
};

bool import_file(Registry& registry, const std::string& path) {
    if (path.empty()) return false;
    std::error_code error;
    const auto length = std::filesystem::file_size(path, error);
    if (error || length > node_file_size(UINT16_MAX)) return false;
    std::ifstream input(path, std::ios::binary);
    char magic[4];
    if (input.read(magic, sizeof magic) && std::string_view(magic, sizeof magic) == "MNR1") {
        input.seekg(0);
        std::vector<uint8_t> bytes(length);
        return input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) && registry.import_binary(std::move(bytes));
    }
    input.clear();
    input.seekg(0);
    return registry.import(input);
}

bool save_registry(const Registry& registry, const std::string& path) {
    if (path.empty() || !registry.size()) return true;
    const auto temporary = path + ".tmp." + std::to_string(getpid());
    std::error_code error;
    const auto directory = std::filesystem::path(path).parent_path();
    if (!directory.empty()) std::filesystem::create_directories(directory, error);
    if (error) return false;
    bool saved;
    if (std::filesystem::path(path).extension() == ".json") {
        std::ofstream stream(temporary);
        registry.write(stream);
        stream.close();
        saved = bool(stream);
    } else {
        FILE* file = std::fopen(temporary.c_str(), "w+b");
        if (!file) return false;
        saved = registry.write_binary(file);
        saved = std::fclose(file) == 0 && saved;
    }
    if (!saved) {
        std::filesystem::remove(temporary, error);
        return false;
    }
    std::filesystem::rename(temporary, path, error);
    if (!error) return true;
    std::filesystem::remove(temporary, error);
    return false;
}

void summary(const Registry& registry, const TrafficStats& stats, size_t trails, uint64_t dropped) {
    size_t located = 0;
    for (size_t i = 1; i <= registry.size(); ++i) if (registry.location(NodeId(i))) ++located;
    std::cout << "nodes=" << registry.size() << " positioned=" << located
              << " reports=" << stats.reports << " events=" << stats.events << " links=" << stats.links
              << " ambiguous_events=" << stats.ambiguous_events << " rejected=" << stats.rejected
              << " hash_mismatches=" << stats.hash_mismatches << " dropped=" << dropped
              << " visible_trails=" << trails << std::endl;
}

int run(const Options& config) {
    Registry registry;
    bool local = false, saved = false;
    if (config.cache == default_node_cache && config.nodes == default_nodes) {
        saved = import_file(registry, config.cache);
        if (!saved) {
            local = import_file(registry, config.nodes);
            saved = import_file(registry, "data/nodes-lpi.json");
        }
    } else {
        local = import_file(registry, config.nodes);
        saved = import_file(registry, config.cache);
    }
    if (!local && !saved) std::cerr << "Inget lokalt nodregister kunde läsas. Väntar på noddata.\n";

    std::ifstream map_file(config.map, std::ios::binary);
    MapData map;
    if (!map.load(map_file)) {
        throw std::runtime_error("Kartan kunde inte läsas. Kör python3 tools/make_map.py");
    }
    Display display;
    display.start();
    Scene scene(registry, map, config.map);
    int64_t now_ms = monotonic_ms();
    Traffic traffic(registry, [&](const Link& link) { scene.on_link(link, now_ms); });
    ReplaySource replay(config.capture, config.speed, config.loop);
    MqttSource mqtt(config.broker);
    Source* source = nullptr;
    bool live = config.live;
    std::future<std::string> registry_request;
    bool asked_registry = false;
    const auto refresh = [&] {
        if (!asked_registry) {
            asked_registry = true;
            registry_request = std::async(std::launch::async, fetch_registry);
        }
    };
    const auto switch_to = [&](bool next) {
        if (source) {
            summary(registry, traffic.stats(), scene.trail_count(), source->dropped());
            source->stop();
        }
        live = next;
        traffic.reset();
        scene.clear();
        source = live ? static_cast<Source*>(&mqtt) : static_cast<Source*>(&replay);
        source->start(now_ms);
        if (live) refresh();
    };
    switch_to(live);
    if (config.refresh) refresh();

    const auto start = now_ms;
    auto last_save = now_ms;
    uint64_t saved_revision = saved ? registry.revision() : 0;
    auto cache = [&] {
        if (!config.cache.empty() && registry.revision() != saved_revision) {
            if (save_registry(registry, config.cache)) saved_revision = registry.revision();
            else std::cerr << "Kunde inte spara nodcachen " << config.cache << '\n';
        }
    };

    Point anchor{}, prior{};
    bool down = false, dragging = false;
    std::array<uint8_t, 128> previous_keys{};
    std::optional<SourceState> previous_state;
    while (!finished) {
        now_ms = monotonic_ms();
        SDL_PumpEvents();
        if (SDL_HasEvent(SDL_QUIT)) break;
        const auto* keys = SDL_GetKeyboardState(nullptr);
        const auto pressed = [&](int key) { return keys[key] && !previous_keys[key]; };
        const bool map_plus = pressed(SDL_SCANCODE_EQUALS) || pressed(SDL_SCANCODE_KP_PLUS);
        const bool map_minus = pressed(SDL_SCANCODE_MINUS) || pressed(SDL_SCANCODE_KP_MINUS);
        if (pressed(SDL_SCANCODE_ESCAPE)) break;
        if (pressed(SDL_SCANCODE_L) && !live) switch_to(true);
        if (pressed(SDL_SCANCODE_R) && (live || source->state() != SourceState::Replay)) switch_to(false);
        if (pressed(SDL_SCANCODE_T)) scene.toggle_theme();
        if (map_plus) scene.zoom(Viewport::zoom_step);
        if (map_minus) scene.zoom(1.0 / Viewport::zoom_step);
        if (pressed(SDL_SCANCODE_0)) scene.reset();
        if (keys[SDL_SCANCODE_LEFT]) scene.pan(5, 0);
        if (keys[SDL_SCANCODE_RIGHT]) scene.pan(-5, 0);
        if (keys[SDL_SCANCODE_UP]) scene.pan(0, 5);
        if (keys[SDL_SCANCODE_DOWN]) scene.pan(0, -5);
        std::copy_n(keys, previous_keys.size(), previous_keys.begin());

        int x = 0, y = 0;
        const bool held = SDL_GetMouseState(&x, &y) & SDL_BUTTON_LMASK;
        const Point current{double(x), double(y)};
        if (held && !down) {
            anchor = current;
            dragging = false;
        }
        if (held && down && anchor.y < Viewport::height && !(anchor.x >= 446 && anchor.y < 83)) {
            dragging = dragging || std::hypot(current.x - anchor.x, current.y - anchor.y) > 3;
            if (dragging) scene.pan(current.x - prior.x, current.y - prior.y);
        }
        if (!held && down && !dragging) {
            if (anchor.y >= Viewport::height && anchor.x < 76) switch_to(!live);
            else if (anchor.x >= 446 && anchor.y >= 8 && anchor.y < 83) {
                if (anchor.y < 32) scene.zoom(Viewport::zoom_step);
                else if (anchor.y < 57) scene.zoom(1.0 / Viewport::zoom_step);
                else scene.reset();
            } else if (anchor.y < Viewport::height) scene.select(anchor);
        }
        down = held;
        prior = current;
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);

        if (registry_request.valid() && registry_request.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            std::istringstream input(registry_request.get());
            if (!registry.import(input)) std::cerr << "CoreScope-registret kunde inte uppdateras via HTTPS.\n";
        }
        for (int drained = 0; drained < 16; ++drained) {
            const auto message = source->poll(now_ms);
            if (!message) break;
            traffic.ingest(message->topic, message->payload, message->time_ms);
        }
        const auto state = source->state();
        if (state != previous_state) {
            if (state == SourceState::Subscribed) std::cout << "MQTT prenumererar på meshcore/LPI/#\n" << std::flush;
            if (state == SourceState::Error && !live) std::cerr << "Replay-filen kunde inte läsas " << config.capture << '\n';
            previous_state = state;
        }
        scene.frame(now_ms, state, live, traffic.stats());
        lv_timer_handler();
        display.present();
        scene.log_trace_diagnostics();
        if (now_ms - last_save >= 60000) {
            cache();
            last_save = now_ms;
        }
        if (config.duration && now_ms - start >= config.duration * 1000) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (!config.screenshot.empty()) display.screenshot(config.screenshot);
    summary(registry, traffic.stats(), scene.trail_count(), source->dropped());
    cache();
    return source->state() == SourceState::Error ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, [](int) { finished = true; });
    std::signal(SIGTERM, [](int) { finished = true; });
    try {
        return run(options(argc, argv));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
