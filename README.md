# MeshCore Live Monitor

A standalone touchscreen for watching observed MeshCore traffic in
Östergötland, Sweden. The Freenove display runs on power and Wi-Fi with maps
and history on a microSD card. No separate server, computer or MeshCore radio
is needed during operation.

MeshCore Live Monitor is an independent hobby project and is unaffiliated with
the MeshCore project. The first public release is planned as a beta.

<!--
Maintainer photo slots (add only after the images are supplied):
![Freenove FNK0114S running MeshCore Live Monitor](docs/images/display.jpg)
![Urban map and fading traffic traces](docs/images/live-map.jpg)
![Public Chat and packet monitor](docs/images/screens.jpg)
Keep map attribution visible and remove location metadata and private traffic.
-->

## What it shows
<img width="1688" height="996" alt="image" src="https://github.com/user-attachments/assets/91ba13aa-cee1-45c5-9264-314df7b6f2a3" />

- Live geographic traffic traces. Solid lines distinguish observed links from
  dashed inferred links. On FNK0114S up to 512 traces fade over three minutes,
  with up to 32 simultaneous animations.
- Detailed offline maps of all **100 statistical urban areas in Östergötland**
  (Statistics Sweden, 2025), plus a regional overview. Settlement shading uses
  the SCB urban-area boundaries. Pan, zoom and save a home view.
- Tap a node to inspect its identity, position and available RSSI and SNR.
- Read the Public Chat channel and browse the local chat history.
  <img width="1415" height="1008" alt="image" src="https://github.com/user-attachments/assets/d773293f-83b1-4e04-afd2-4b68350671f7" />

- Inspect packet events, receiver observations and hexadecimal packet data.
  <img width="1460" height="1009" alt="image" src="https://github.com/user-attachments/assets/5dc8a5da-afd4-4869-a267-c2574e4cc4f4" />

- View traffic statistics, including event counts over the last hour and day.
  <img width="1341" height="928" alt="image" src="https://github.com/user-attachments/assets/e9680013-fed7-4cc2-9314-eb706560bd0d" />

- View messages in the Public channel
- Switch between light and dark themes. Packet and chat history stays on microSD.

## Install on the display

The only verified board is **Freenove FNK0114S**, with an ESP32, 4 MiB flash,
a 480 × 320 ST7796 display, resistive touch and no PSRAM. [Board reference](https://docs.freenove.com/projects/fnk0103/en/latest/fnk0103/codes/tutorial/Freenove_ESP32_Display.html) You need a FAT32 microSD card,
a data-capable USB cable and 2.4 GHz Wi-Fi with internet access.

Download the combined firmware and SD ZIP from the same release. The
installation guides cover the browser flash tool in desktop Chrome or Edge.
The combined first-install image includes the bootloader and partition table. [Installation in English](docs/INSTALL.en.md) ·
[Installation på svenska](docs/INSTALL.sv.md)

For daily use, see the [English user guide](docs/USER_GUIDE.en.md) ·
[Användarhandledning på svenska](docs/USER_GUIDE.sv.md).

## Architecture and development

The shared C++ core decodes packets, groups receiver observations, and
reconstructs links with known positions. The ESP-IDF firmware draws the map
with LVGL, subscribes to Meshat over MQTT/TLS, refreshes the node cache from
CoreScope over HTTPS and stores history on microSD. It keeps the authoritative
node registry on the card and maps a read copy from a dedicated 320 KiB flash
partition. The Linux LVGL/SDL emulator supports live maps and replay. The
chat, packet monitor, statistics and microSD history views are firmware features. [Architecture](ARCHITECTURE.md)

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
and seen by that feed. The monitor receives passively. Dense traffic can reach
the rendering limits, and memory pressure can cause a fallback to the
regional map. Node positions populate after the first successful CoreScope
sync on a new SD card.

Please open a GitHub issue using the bug or feature template. Include the
release, board and reproduction steps. Remove credentials, chat text and
identifying node data from logs and screenshots.

## License and attribution

Original project code is MIT. Detailed maps are © OpenStreetMap contributors
under ODbL 1.0. Statistics Sweden supplies the CC0 2025 settlement boundaries
and names. The regional base is made with Natural Earth. [Project license](LICENSE) ·
[Third-party notices and map data licenses](THIRD_PARTY_NOTICES.md)
