# MeshCore Live Monitor

A standalone touchscreen for watching observed MeshCore traffic in
Östergötland, Sweden. The Freenove display runs on power and Wi-Fi with maps
and history on a microSD card. No separate server, computer or MeshCore radio
is needed during operation.

MeshCore Live Monitor is an independent hobby project and is unaffiliated with
the MeshCore project. The first public release is planned as a beta.

<!-- Add maintainer-provided product photo here. -->
<!-- Add maintainer-provided map, Public Chat and packet-monitor screenshots here. -->

## What it shows

- Live geographic traffic traces. Solid lines distinguish observed links from
  dashed inferred links. Traces fade over three minutes.
- Detailed offline maps of all **100 statistical urban areas in Östergötland**
  (Statistics Sweden, 2025), plus a regional overview. Pan, zoom and save a home view.
- Tap a node to inspect its identity, position and available RSSI and SNR.
- Read the Public Chat channel and browse the local chat history.
- Inspect packet events, receiver observations and hexadecimal packet data.
- View traffic statistics, including event counts over the last hour and day.
- Switch between light and dark themes. Packet and chat history stays on microSD.

## Install on the display

The only verified board is **Freenove FNK0114S**, with an ESP32, 4 MiB flash,
a 480 × 320 ST7796 display and resistive touch. [Board reference](https://docs.freenove.com/projects/fnk0103/en/latest/fnk0103/codes/tutorial/Freenove_ESP32_Display.html) You need a FAT32 microSD card,
a data-capable USB cable and 2.4 GHz Wi-Fi with internet access.

Use the release firmware and SD ZIP with a browser-based ESP32 flash tool in
desktop Chrome or Edge. [Installation in English](docs/INSTALL.en.md) ·
[Installation på svenska](docs/INSTALL.sv.md)

## Architecture and development

The shared C++ core decodes packets, groups receiver observations, and
reconstructs links with known positions. The ESP-IDF firmware draws the map
with LVGL, subscribes to Meshat over MQTT/TLS, refreshes the node cache from
CoreScope over HTTPS and stores history on microSD. The Linux LVGL/SDL emulator
supports live traffic and replay. [Architecture](ARCHITECTURE.md)

Build the Linux emulator on Debian or Ubuntu with these commands.

```sh
sudo apt install build-essential cmake python3 curl ca-certificates libssl-dev libfreetype-dev libsdl2-dev libmosquitto-dev fonts-dejavu-core
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build -j4
python3 tools/make_map.py
./build/meshcore-monitor --live --no-cache
```

For firmware development, install and activate ESP-IDF **6.1** with the
`esp32` toolchain. The existing firmware build uses LVGL's project-supplied
`firmware/lv_conf.h`. In a clean checkout, stage the pinned upstream LVGL
source without its optional ESP-IDF `Kconfig` so it uses that header.

```sh
mkdir -p deps/lvgl
curl -fL https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz -o deps/lvgl-9.5.0.tar.gz
printf '%s  %s\n' 34a955cdf3a2d005507b704e87357af669a114523b6d3f77b5344fdc68717bc6 deps/lvgl-9.5.0.tar.gz | sha256sum -c - &&
    tar -xzf deps/lvgl-9.5.0.tar.gz -C deps/lvgl --strip-components=1 --exclude='lvgl-9.5.0/Kconfig' &&
    EXTRA_CXXFLAGS="-fmacro-prefix-map=$PWD=." idf.py -C firmware -B "$PWD/build-esp32" build
```

The build downloads the pinned JSON header and ESP-IDF registry components.
Private replay fixtures are maintained locally. To replay your own capture,
add `--replay capture.jsonl --nodes nodes.json --no-cache` to the emulator
command in place of its live options. The capture-based regression tests
require the project's private fixtures.

## Beta limitations and feedback

Live coverage depends on the community receivers that publish to Meshat's LPI
feed. Traffic can lack a visible trace when the route or node positions are
unknown. “Public Chat” means messages decoded from the MeshCore public channel
and seen by that feed. The monitor receives passively. RAM is limited on the
verified ESP32 board without PSRAM. When detail maps cannot fit, firmware can
fall back to the regional map.

Please open a GitHub issue using the bug or feature template. Include the
release, board and reproduction steps. Remove credentials, chat text and
identifying node data from logs and screenshots.

## License and attribution

Original project code is MIT. Detailed maps are © OpenStreetMap contributors
under ODbL 1.0, with coverage based on Statistics Sweden. The regional
fallback is made with Natural Earth. [Project license](LICENSE) ·
[Third-party notices and map data licenses](THIRD_PARTY_NOTICES.md)
