# MeshCore Live Monitor

En Linuxprototyp för en fristående MeshCore-display. LVGL ritar Östergötland i 480 × 320 pixlar med nodpositioner, observerade länkar och animerade paket. Programmet startar med en lokal inspelning och kan växla till Meshats MQTT-flöde för region LPI.

## Bygg på Debian eller Ubuntu

```bash
sudo apt install build-essential cmake python3 libssl-dev libfreetype-dev \
  libsdl2-dev libmosquitto-dev ca-certificates curl fonts-dejavu-core
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
python3 tools/make_map.py
ctest --test-dir build --output-on-failure
```

CMake hämtar LVGL 9.5.0 och nlohmann/json 3.11.2 vid första nätanslutna bygget. JSON-headern kontrolleras med SHA-256. För ett offlinebygge kan samma utgåvor placeras i `deps/lvgl/` och `deps/json_include/nlohmann/json.hpp`. Beroendecachen i den här arbetskopian ligger redan i projektet. SDL 2 och libmosquitto 2 fungerar även med Debians körbibliotek `libsdl2-2.0-0` och `libmosquitto1`. Kartgeneratorn använder den medföljande regionala GeoJSON-filen och kan köras offline.

## Starta emulatorn

Kör från projektkatalogen med originalfilerna i `captures/`.

```bash
./build/meshcore-monitor --speed 10
./build/meshcore-monitor --live
```

Standardhastigheten för Replay är 1×. Använd `--loop` för kontinuerlig uppspelning eller `--replay FIL` för en annan inspelning. Klicka på datakällan längst ned eller tryck **L** eller **R** för att växla. Dra kartan eller använd piltangenterna för panorering. **+**, **−** och **0** zoomar och återställer kartan. Klicka på en nod för att visa dess namn.

Heldragna länkar är verifierade. Streckade länkar är härledda och prickade länkar visar återstående hopp. Fler ortnamn och vägar visas vid inzoomning.

Live prenumererar på `meshcore/LPI/#` hos `mqtt.meshat.se:8883` och kontrollerar servercertifikatet med systemets CA-lager. Vid första växlingen till Live försöker programmet uppdatera nodregistret över HTTPS. Kör med `--nodes FIL` för ett lokalt register eller `--refresh-nodes` för att uppdatera även i Replay. Senast kända noddata sparas i `data/nodes-lpi.json`. Använd `--no-cache` för en körning som enbart utgår från källregistret.

För körning utan fönstersystem kan du använda `SDL_VIDEODRIVER=dummy` tillsammans med `--run-for SEK` och `--screenshot FIL.ppm`.

## Freenove FNK0114S

Sätt i ett FAT-formaterat microSD-kort med `lpi.lpm`, `nodes-lpi.json` och `wifi.txt` i roten. Skriv SSID på första raden och lösenord på andra raden i `wifi.txt`. Använd UTF-8 utan BOM, utan citattecken. Filen ignoreras av Git.

Aktivera ESP-IDF 6.1 och kör från projektroten. CMake återanvänder LVGL 9.5.0 och JSON 3.11.2 från `deps/` eller hämtar dem. ESP-IDF:s komponenthanterare installerar ESP-MQTT 1.1.0 och libsodium 1.0.22~1.

```bash
idf.py -C firmware -B "$PWD/build-fnk0114s-etapp5b" build
idf.py -C firmware -B "$PWD/build-fnk0114s-etapp5b" -p /dev/ttyUSB0 flash monitor
```

Om `touch.cal` saknas på SD-kortet startar enheten med kalibrering. Tryck med pennan mitt i vart och ett av de fyra kryssen och lyft pennan mellan dem. Prova sedan att trycka på skärmen. Välj **Spara** när markören följer pennan eller **Gor om** för att kalibrera igen. Vid nästa start läses de sparade värdena automatiskt. Dra kartan för att panorera, använd **+** och **−** för zoom och husknappen för regionvyn.

Byt port vid behov. Vid 115200 baud visar `meshmon` ledigt internt heap, största lediga interna block och lägsta interna heap i byte. Under trafik loggas mottagna rapporter, pakethändelser, länkantal, tappade meddelanden, tid per partiell omritning och skickade kartpixlar. Avsluta monitorn med **Ctrl+]**. [Freenoves pinout](https://docs.freenove.com/projects/fnk0103/en/latest/fnk0103/codes/tutorial/Preface.html#gpio-pinout-table) och [kortets TFT_eSPI-konfiguration](https://github.com/Freenove/Freenove_ESP32_Display/tree/main/Libraries/FNK0114S_4.0inch_ST7796) ligger till grund för SPI-anslutningarna.

### SD-underhåll via WiFi

Tryck **SD** på displayen och öppna IP-adressen som visas. Välj SD-roten eller `maps/` och ladda upp en fil. SD-roten tar `lpi.lpm`, `manifest.json`, `MAP-LICENSE.txt`, `LICENSE.txt` och `ATTRIBUTION.txt`. I `maps/` kan även andra LPM2-filer lagras. En giltig `maps/lpi.lpm` har företräde framför `lpi.lpm` i SD-roten.

Tryck **Avsluta** på displayen för att stänga webbservern, läsa om uppdaterad karta och återansluta MQTT.

### Detaljkartor

Med ny firmware kan hela Östergötlands kartbibliotek installeras på en gång. Öppna **SD** på displayen, välj katalogen `sdcard/ostergotland/` på webbsidan och tryck **Ladda upp kartpaket**. Vänta tills paketet är aktivt och tryck sedan **Avsluta** på displayen. Kartorna väljs automatiskt. Webbservern validerar format, täckningsrektangel, storlek och CRC för alla kartfiler innan den byter aktiv katalog. Ett avbrutet försök lämnar det aktiva paketet tillgängligt. Enskilda filer kan också laddas upp som tidigare.

Biblioteket bygger på SCB:s tätortsgränser för 2025 och Geofabriks OSM-utdrag. Välj SCB:s GeoPackage för 2025 och använd ett lokalt Östergötlandsutdrag från Geofabriks Sverigefil. `osmium extract --strategy smart -S types=multipolygon -b 13.45,57.22,18.05,59.42` bevarar de hela sjöpolygonerna. Kartgeneratorn använder osmium 4.4.0, pyproj 3.8.0 och Shapely 2.1.2. [SCB](https://www.scb.se/vara-tjanster/oppna-data/oppna-geodata/statistiska-tatorter/), [Geofabrik](https://download.geofabrik.de/europe/sweden.html)

```bash
python3 tools/make_map.py
python3 tools/make_region_maps.py --scb Tatorter_2025.gpkg \
  --pbf ostergotland.osm.pbf --osm-date 2026-12-10
python3 tools/make_region_maps.py --scb Tatorter_2025.gpkg --verify-only
```

#### Enskilda kartblad

Ladda upp alla filer från `sdcard/maps/` till **maps/** i SD-underhållet. Ladda upp `manifest.json` sist. Kartpaketet använder fönsterinläsningen i den uppdaterade firmwaren. Centrera kartan över Linköping och zooma in. Manifestet väljer ett blad som täcker hela vyn. De två högre detaljnivåerna använder överlappande blad. Firmwaren läser in geometri och ortnamn för vyn med en liten marginal och faller tillbaka till ett grövre blad vid behov.

För ytterligare orter behöver kartgeneratorn Python och Shapely 2.1.2. Ange namn och avgränsning i ordningen väst, syd, öst, nord. Generatorn uppdaterar manifestet i den valda katalogen.

```bash
python3 tools/make_osm_map.py --name linkoping --bbox 15.10 58.27 16.07 58.57 --output sdcard/maps
```

Använd `--overpass-json FIL` för att bygga om från ett sparat utdrag för samma område. Detaljpaketet använder LPM2 med grönområden i första fyllnadslagret, vatten i andra, vattendrag och områdesgränser som linjeposter i tredje och järnvägar i första linjelagret. [OpenStreetMap och ODbL](https://www.openstreetmap.org/copyright)

`tools/linkoping-map.json` anger önskade stadsdelsnamn, prioriterade vattendrag och detaljnivåer. De 28 stadsdelsnamnen är kontrollerade mot kommunens förteckning. Djurgården och Stångebro använder OSM-punkter från centrum respektive sportfältet. Torvinge och Östra Malmskogen har verifierbara OSM-områdesgränser. Någon öppen licens för en komplett kommunal stadsdelsindelning kunde inte verifieras. [Kommunens förteckning](https://datavisualisering.linkoping.se/contentassets/dc029b0a4bd647a6901065cbd3f85d98/rapport_linkopings_landsbygd_i_siffror_20181203.pdf#page=14), [Djurgården](https://www.openstreetmap.org/way/330690588), [Stångebro](https://www.openstreetmap.org/way/38228874), [kommunens kartlager](https://kartor.linkoping.se/arcgis/rest/services/lkkarta/lkkarta_sde_herbert_p/FeatureServer/119)
