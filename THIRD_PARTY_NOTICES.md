# Third-party notices

The [MIT license](LICENSE) covers original MeshCore Live Monitor code. The assets
and upstream components below retain their respective licenses. The downloadable
firmware notices include the license texts in [LICENSES](LICENSES).

## Software, drivers and fonts

| Component | License and use |
| --- | --- |
| LVGL 9.5.0 | MIT, LVGL Kft. Used by firmware and emulator. [Source](https://github.com/lvgl/lvgl/tree/v9.5.0) |
| ESP-IDF 6.1 | Apache-2.0 for the SDK and Espressif Wi-Fi/PHY libraries. Bundled components carry their own notices, including FreeRTOS (MIT), lwIP (BSD), FatFs (ChaN’s permissive terms), http-parser (MIT), and Mbed TLS and TF-PSA Crypto (Apache-2.0 option). [SDK source and component notices](https://github.com/espressif/esp-idf/tree/v6.1/components) |
| ESP32 runtime and Wi-Fi authentication | Picolibc uses the notices supplied with the SDK. Espressif's wpa_supplicant fork has a BSD license. GCC's linked runtime libraries use GPL-3.0 with the GCC Runtime Library Exception. [Picolibc SDK notice](https://github.com/espressif/esp-idf/blob/v6.1/components/esp_libc/COPYING.picolibc), [wpa_supplicant notice](https://github.com/espressif/esp-idf/blob/v6.1/components/wpa_supplicant/COPYING), [GCC exception](https://spdx.org/licenses/GCC-exception-3.1.html) |
| TLS root certificate data | ESP-IDF's certificate bundle is generated from Mozilla certificate data (MPL-2.0). [ESP-IDF bundle input](https://github.com/espressif/esp-idf/blob/v6.1/components/mbedtls/esp_crt_bundle/cacrt_all.pem), [Mozilla source](https://raw.githubusercontent.com/mozilla-firefox/firefox/refs/heads/release/security/nss/lib/ckfw/builtins/certdata.txt) |
| ESP-MQTT 1.1.0, nlohmann/json 3.11.2, libsodium 1.0.22 | Apache-2.0, MIT and ISC, respectively. [ESP-MQTT](https://github.com/espressif/esp-mqtt), [nlohmann/json](https://github.com/nlohmann/json/tree/v3.11.2), [libsodium](https://github.com/jedisct1/libsodium/tree/1.0.22-RELEASE) |
| TFT_eSPI | The ST7796 register initialization for FNK0114S in `firmware/main/display.cpp` follows TFT_eSPI 2.5.43 as used in the Freenove example. Original TFT_eSPI code uses the FreeBSD license. The supplied upstream notice also covers its Adafruit lineage. [TFT_eSPI notice](https://github.com/Bodmer/TFT_eSPI/blob/V2.5.43/license.txt), [Freenove reference](https://github.com/Freenove/Freenove_ESP32_Display) |
| Espressif ST77922 2.1.1 and ST7796 1.5.0 | Apache-2.0 LCD components for the S3 profiles. The FNK0104N board header records the panel register settings from Freenove’s example. [ST77922 component](https://components.espressif.com/components/espressif/esp_lcd_st77922/versions/2.1.1/readme), [ST7796 component](https://components.espressif.com/components/espressif/esp_lcd_st7796/versions/1.5.0/readme), [Freenove FNK0104N settings](https://github.com/Freenove/Freenove_ESP32_S3_Display/tree/90004f874ed567b3c09d534d021172cb716e61a1/Libraries/FNK0104N) |
| esp_littlefs 1.23.4 and LittleFS | MIT ESP-IDF port and BSD-3-Clause filesystem, used for S3 device state and history. [Port license](LICENSES/esp_littlefs-MIT.txt), [LittleFS license](LICENSES/littlefs-BSD-3-Clause.txt) |
| MeshCore and meshcore-decoder | MIT protocol and decoder references, including the decoder reference test vector. Packet processing here is implemented in C++. [MeshCore](https://github.com/meshcore-dev/MeshCore), [meshcore-decoder](https://github.com/michaelhart/meshcore-decoder) |
| CoreScope | GPL-3.0 server and an independent HTTPS API. The firmware uses the API and wire formats. The distribution contains no CoreScope server code. [CoreScope license](https://github.com/Kpa-clawbot/CoreScope/blob/master/LICENSE) |
| Montserrat and DejaVu Sans | LVGL’s Montserrat glyphs use SIL OFL 1.1. The firmware’s generated map glyphs use the DejaVu/Bitstream Vera terms supplied with the font. [Montserrat](https://github.com/JulietaUla/Montserrat), [DejaVu](https://dejavu-fonts.github.io/License.html) |

Linux builds link the host's [SDL2](https://github.com/libsdl-org/SDL/blob/SDL2/LICENSE.txt)
(zlib), [libmosquitto](https://mosquitto.org/) (EPL-2.0/EDL-1.0),
[OpenSSL](https://www.openssl.org/source/license.html) (system OpenSSL 3 uses Apache-2.0)
and [FreeType](https://freetype.org/license.html) (FreeType License option).
Map generation uses local Python GIS tools. Host tools and libraries are
installed separately. There is no enclosure model or product photography in
this distribution.

## Offline maps

- **© OpenStreetMap contributors.** The detailed LPM2 files are an ODbL 1.0
  derivative database and are provided in machine-readable form in
  the release source tree at `sdcard/ostergotland/` and the SD archive. The source is
  Geofabrik's Sweden extract dated 2026-12-10, with preserved Linköping detail.
  OSM supplies the mapped district boundaries. [OSM attribution](https://www.openstreetmap.org/copyright), [ODbL 1.0](LICENSES/ODbL-1.0.txt), [Geofabrik Sweden](https://download.geofabrik.de/europe/sweden.html)
- **Statistics Sweden (SCB).** Statistical Urban Areas 2025, CC0 1.0, supplies
  settlement coverage, names and the URB1 settlement geometry. [SCB data](https://www.scb.se/vara-tjanster/oppna-data/oppna-geodata/statistiska-tatorter/), [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/)
- **Made with Natural Earth.** The regional base uses public-domain Natural Earth vectors. The URB1
  overlay on that map is derived from SCB data. [Natural Earth terms](https://www.naturalearthdata.com/about/terms-of-use/)

The SD archive includes `maps/a/MAP-LICENSE.txt` and the ODbL license text.
The internal-flash map image includes `MAP-LICENSE.txt` alongside its LPM2 files.
The map generators and source references are in
[tools](tools). Map releases use the published LPM2 database directly.
Historical input extracts may differ from the latest download. A first-boot
node cache obtained from CoreScope is separate from the offline cartography
and its licenses.
