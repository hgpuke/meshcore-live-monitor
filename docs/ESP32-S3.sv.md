# Bygga och installera MeshCore Live Monitor på ESP32-S3

Profilerna FNK0104N och FNK0104S använder 480 × 320 i liggande format. De kan starta med kartor, nodregister, WiFi och historik i intern flash. FNK0114S fortsätter använda [sin befintliga SD-installation](INSTALL.sv.md). Status för den här firmwareversionens prov finns i [verifieringsrapporten](BOARD_TESTS.sv.md).

## Kort och källunderlag

| Profil | Panel och buss | Touch | Bakgrundsbelysning | Flash och PSRAM |
| --- | --- | --- | --- | --- |
| FNK0114S | ST7796, SPI2 40 MHz, SCK 14, MOSI 13, MISO 12, CS 15, D/C 2 | XPT2046, SPI2 2,5 MHz, CS 33 | GPIO 27, aktiv hög | ESP32, 4 MiB DIO 40 MHz |
| FNK0104N | ST77922, QSPI2 40 MHz, SCK 12, IO0–3 på 11/13/14/9, CS 10 | ST77922 TDDI, I²C `0x55` vid 100 kHz, SDA/SCL 38/39, RESET/INT 48/47 | GPIO 41, aktiv hög | ESP32-S3R8, 16 MiB DIO 80 MHz, 8 MiB oktal PSRAM vid 80 MHz |
| FNK0104S | ST7796, SPI2 40 MHz, SCK 12, MOSI 11, CS 10, D/C 46 | FT6336U, I²C `0x38` vid 100 kHz, SDA/SCL 16/15, RESET/INT 18/17 | GPIO 45, aktiv hög | ESP32-S3R8, 16 MiB DIO 80 MHz, 8 MiB oktal PSRAM vid 80 MHz |

- Freenoves README anger **ST7789** för FNK0104S. Samma källrevision levererar en 4,0-tums TFT_eSPI-profil med `ST7796_DRIVER`, inverterade färger, samma GPIO som i schemat och en handledning som väljer ST7796 för 320 × 480-panelen. Profilerna följer de kortspecifika exemplen. Den faktiska panelen och eventuella kortrevisioner behöver kontrolleras på enheten. [Freenoves README](https://github.com/Freenove/Freenove_ESP32_S3_Display/blob/90004f874ed567b3c09d534d021172cb716e61a1/README.md) · [FNK0104S TFT_eSPI-konfiguration](https://github.com/Freenove/Freenove_ESP32_S3_Display/tree/90004f874ed567b3c09d534d021172cb716e61a1/Libraries/FNK0104S) · [TFT-handledning](https://docs.freenove.com/projects/fnk0104/en/latest/fnk0104/codes/MAIN/10_TFT_Display.html)
- FNK0104N följer GPIO, panelregister och liggande rotation från `ST77922.h` och `ST77922.cpp` i Freenoves biblioteksarkiv. TDDI använder 16-bitars registeradresser. FNK0104S-panelen växlar axlar i hårdvara. Båda touchprofilerna transformerar stående koordinater till `(y, 319 − x)`, enligt Freenoves liggande ritexempel, med nollbaserade gränser. Kapacitiv touch behöver ingen användarkalibrering. LCD-exemplen använder ingen separat LCD-resetpinne. Båda S3-profilerna börjar vid 40 MHz för LCD, medan Freenoves bibliotek ställer in 80 MHz. [FNK0104N-bibliotek](https://github.com/Freenove/Freenove_ESP32_S3_Display/tree/90004f874ed567b3c09d534d021172cb716e61a1/Libraries/FNK0104N) · [Touchritexempel](https://github.com/Freenove/Freenove_ESP32_S3_Display/tree/90004f874ed567b3c09d534d021172cb716e61a1/Tutorial_With_Touch/Sketches/Sketch_12.1_TFT_Touch_Draw) · [Touchhandledning](https://docs.freenove.com/projects/fnk0104/en/latest/fnk0104/codes/MAIN/11_TFT_Touch.html)
- Schemana anger ESP32-S3R8, som har 8 MiB oktal PSRAM. Flashsymbolen i båda PDF-filerna heter `W25X40`, vilket lämnar bestyckningen oklar. Freenoves färdiga bootloader för respektive kort anger ESP32-S3, 16 MB, DIO och 80 MHz. Deras uppladdningsskript för båda modellerna anger samma inställningar. Kontrollera monterad flash med `esptool flash-id` innan en ny enhet flashas och läs PSRAM-storlek och initieringsstatus i startloggen. [Freenoves scheman](https://github.com/Freenove/Freenove_ESP32_S3_Display/tree/90004f874ed567b3c09d534d021172cb716e61a1/Schematic) · [Freenoves fabriksavbilder](https://github.com/Freenove/Freenove_ESP32_S3_Display/tree/90004f874ed567b3c09d534d021172cb716e61a1/Upload_Xiaozhi_Bin) · [Espressifs datablad](https://documentation.espressif.com/esp32_s3_datasheet_en.pdf)
- S3-kortens microSD använder SDMMC med en dataledning i firmware, enligt kablaget för CMD 4, CLK 5 och D0 6. FNK0114S har separat SPI3 med CS 5, CLK 18, MOSI 23 och MISO 19, vid 4 MHz. [Freenoves SD-handledning](https://docs.freenove.com/projects/fnk0104/en/latest/fnk0104/codes/MAIN/6_SD_Card.html)

## Bygg från en ren checkout

Installera och aktivera ESP-IDF **6.1** med verktyg för både `esp32` och `esp32s3`. Kör från projektroten. Första bygget hämtar LVGL 9.5.0, JSON-headern och komponenterna i respektive ESP-IDF-låsfil. Följande bygger profilerna i tur och ordning, eftersom ESP-IDF hanterar nedladdade komponenter gemensamt för projektkatalogen.

```sh
for board in FNK0114S FNK0104N FNK0104S; do
    idf.py -C firmware -B "$PWD/build-$board" -DMESHMON_BOARD="$board" build || break
done
```

Profilerna väljer target, SDK-standardvärden, kortheader och partitionstabell. Byggkatalogen blir låst till vald profil. `FNK0114S` är standard. Bygg med följande om du vill verifiera ett S3-bygge med PSRAM avstängt i SDK.

```sh
idf.py -C firmware -B "$PWD/build-FNK0104N-nopsram" \
    -DMESHMON_BOARD=FNK0104N -DMESHMON_DISABLE_PSRAM=ON build
```

## Flashbudget

Det befintliga ESP32-bygget använde omkring 2 MiB. Med 16 MiB på S3 ger en applikationspartition på 4 MiB utrymme för nuvarande firmware och drygt 1,9 MiB tillväxt. Det verifierade kartbiblioteket innehåller 190 LPM2-filer på sammanlagt **7 506 412 byte**. Avbilden med manifest, licens och filindex använder **7 535 061 byte** av **8 388 608 byte**. Det lämnar **853 547 byte** i kartpartitionen. En andra kartpartition eller en andra applikationspartition skulle kräva att dessa marginaler eller andra delar av layouten krymper.

| Område | Start | Storlek | Innehåll |
| --- | ---: | ---: | --- |
| Start | `0x000000` | 36 KiB | Bootloader och partitionstabell på `0x8000` |
| `nvs` | `0x009000` | 24 KiB | ESP-IDF, tema, hemutsnitt och diagnostik |
| `phy_init` | `0x00F000` | 4 KiB | Reserverat för PHY |
| `factory` | `0x010000` | 4 MiB | En applikationsplats |
| `maps` | `0x410000` | 8 MiB | Skrivskyddad LPM2-kartavbild |
| `nodes` | `0xC10000` | 512 KiB | Minnesmappad MNR2-läskopia |
| `state` | `0xC90000` | 2 MiB | Nodernas auktoritativa MNR2-fil, journal och mellanlagring |
| `history` | `0xE90000` | 1 MiB | Paket- och chatthistorik i LittleFS |
| `wifi_cfg` | `0xF90000` | 24 KiB | NVS med enhetens WiFi-uppgifter |
| Reserv | `0xF96000` | 424 KiB | Ledigt utrymme till slutet av flashen |

Kartavbilden har ett eget formatnummer, en paketversion, ett sorterat filindex och en CRC32 över metadata och data. Verktyget validerar även storlek och CRC för varje fil mot `library.txt`. Firmware kontrollerar containergränser, CRC och manifest innan den använder paketet. ESP-IDF minnesmappar avbilden och exponerar filerna skrivskyddat så att samma LPM2-läsare kan söka i varje blad. En saknad, avkortad eller skadad avbild ger kartfel. En eventuell SD-karta kan användas, och övriga vyer kan fortfarande öppnas.

`state` och `history` använder LittleFS med journalföring respektive filrotation. Nodregistret aktiverar en ny kontrollerad ögonblicksbild med atomärt filbyte före uppdateringen av den minnesmappade läskopian. Efter avbrott kan den beständiga filen återställa läskopian. Vid tom flash skapas filsystemet. Om en partition med befintliga data inte kan monteras rapporteras felet och datan lämnas för återställning. En tom nodlista fylls normalt vid nästa CoreScope-synk.

Den interna historiken roterar två segment per typ, med 768 paketobservationer och 192 chattmeddelanden per segment. Raderna behåller sin CRC. Firmware skriver normalt i batcher på högst 32 paket eller 8 meddelanden, senast efter cirka 15 sekunder medan loopen går, och tidigare när en batch är full. LittleFS sprider skrivningarna i sin partition. En pågående RAM-batch kan försvinna vid strömavbrott. Sätt i ett FAT32-kort före uppstart för längre historik och för att läsa en tidigare SD-historik. Firmware väljer då SD-historiken. De två historikerna slås inte ihop.

## Paketera från källkod

Katalogen `sdcard/ostergotland` i checkouten är källan för båda paketeringsverktygen. Den innehåller den regionala URB1-kartan och 189 detaljblad. Verktygen kontrollerar att den regionala URB1-sektionen ligger efter LPM2-kartans ortnamn och har rätt längd samt att filernas storlekar och CRC stämmer med manifestet.

Efter bygget kan du skapa FNK0114S-avbilden, SD-arkivet och S3-kartavbilden från samma checkout. Kör från projektroten i ESP-IDF-miljön.

```sh
mkdir -p dist/board-review
python tools/build_release.py --build "$PWD/build-FNK0114S" \
    --output dist/board-review/fnk0114s --revision "$(git rev-parse HEAD)" \
    --version v1.0-profile-review
python tools/flash_s3.py --build "$PWD/build-FNK0104N" pack \
    sdcard/ostergotland dist/board-review/maps.bin --version ostergotland-urb1-546d6e98
python tools/flash_s3.py --build "$PWD/build-FNK0104S" verify dist/board-review/maps.bin
```

Samma S3-avbild används för FNK0104N och FNK0104S. Paketering av firmware och karta till en sammanslagen avbild beskrivs nedan.

## Installera eller uppdatera en S3-enhet

Välj exakt kortmodell. Båda korten använder samma kartpaket och har olika firmware. Använd en USB-datakabel. Om seriell anslutning inte fungerar, håll BOOT nedtryckt medan du trycker på RESET och släpp sedan BOOT. Kortets enhetsnamn kan ändras efter omstart.

```sh
board=FNK0104N                          # eller FNK0104S
build="$PWD/build-$board"
port=/dev/ttyACM0
esptool --chip esp32s3 --port "$port" flash-id
```

Vid separat förstagångsinstallation skriver du bootloader, partitionstabell och app från samma profilbygge. Skapa sedan kartavbilden från `sdcard/ostergotland` i checkouten. Som källa går det även att använda katalogen `maps/a` från ett komplett befintligt URB1-paket.

```sh
idf.py -C firmware -B "$build" -DMESHMON_BOARD="$board" -p "$port" flash
python tools/flash_s3.py --build "$build" pack sdcard/ostergotland maps.bin --version ostergotland-urb1-546d6e98
python tools/flash_s3.py --build "$build" verify maps.bin
python tools/flash_s3.py --build "$build" flash-maps maps.bin --port "$port"
```

För en enda skrivning vid förstagångsinstallation kan du i stället skapa och skriva en sammanslagen avbild. Verktyget kontrollerar kartinnehållet och flashintervallen mot partitionstabellen från bygget.

```sh
python tools/flash_s3.py --build "$build" merge maps.bin "${board}-first-install.bin"
esptool --chip esp32s3 --port "$port" write-flash 0x0 "${board}-first-install.bin"
```

Den sammanslagna råavbilden fyller luckor fram till kartpaketets slut med `0xff`. Det återställer vanlig NVS, inklusive tema, hemutsnitt och diagnostik. Med den dokumenterade layouten ligger nodregister, historik och `wifi_cfg` efter den skrivna avbilden. För en enhet med en tidigare annan partitionstabell, säkerhetskopiera data du vill behålla och utgå från den nya layouten. Helradering tar bort all intern data och kräver ny kart- och WiFi-installation.

För en enhet som redan har den här partitionstabellen, använd `app-flash` i stället för en sammanslagen avbild vid firmwareuppdatering. `flash-maps` skriver bara kartpartitionen och kan köras igen efter en avbruten kartuppdatering. Om du flyttar ett SD-kort från FNK0114S går det att använda dess historik och `wifi.txt` som reserv. Temat och hemutsnittet finns i den gamla enhetens NVS. Det nya interna nodregistret kan importera den äldre `nodes-lpi.json` om den finns på SD, eller fyllas från CoreScope.

### WiFi utan microSD

Kör följande från en terminal i ESP-IDF-miljön eller med Pythonpaketen `esptool` och `esp-idf-nvs-partition-gen` installerade. Verktyget frågar efter nätverksnamn och lösenord, döljer lösenordsinmatningen och skapar en tillfällig privat NVS-avbild som raderas när verktyget avslutas. Firmware läser uppgifterna från `wifi_cfg`. Nätverksuppgifterna ingår inte i appen, kartpaketet eller förstagångsavbilden. Profilen använder vanlig, okrypterad NVS för denna partition. Kör kommandot igen för att byta nätverk.

```sh
python tools/flash_s3.py --build "$build" wifi --port "$port"
idf.py -C firmware -B "$build" -DMESHMON_BOARD="$board" -p "$port" monitor
```

För ett färdigt FNK0104N-paket finns även [testinstallationen steg för steg](releases/fnk0104n-alpha1-install.sv.md). Flash-WiFi prioriteras om både en giltig `wifi_cfg` och SD-filen `wifi.txt` finns. Enheten använder 2,4 GHz WiFi. Tidsynk krävs innan TLS-anslutningar kan upprättas.

## Grafik och utveckling

| Profil | LVGL-buffertar i normalläge | LCD-DMA |
| --- | --- | --- |
| FNK0114S | 1 × 15 360 byte internt | Direkt från ritbufferten, synkron väntan |
| FNK0104N | 2 × 30 720 byte i PSRAM | 1 × 30 720 byte internt efter kombinerad rotation och byteväxling |
| FNK0104S | 2 × 23 040 byte internt | Direkt från ritbuffertarna |

S3 tillåter DMA medan LVGL ritar nästa band och väntar före återanvändning. Vid panorering kan LVGL därför bearbeta upp till 64 rader per omgång på FNK0104N och 48 på FNK0104S. FNK0114S och reservläget ritar 16. DMA-källor ligger i internt, DMA-kapabelt RAM. FNK0104N avrundar LVGL:s logiska y-intervall så att båda fysiska kolumngränserna blir delbara med fyra och transponerar endast det uppdaterade området. FNK0104S använder panelens axelväxling och skickar jämnbreda delområden. Om dubbelbuffertarna eller PSRAM saknas går firmware ned till en intern buffert på 15 360 byte. FNK0104N använder då ytterligare en intern DMA-buffert på 15 360 byte. Med PSRAM kan större geometriallokeringar hamna där. Detaljfönstret får 64 pixlars marginal för panorering, och budgeten för tätortsytornas rastercache ökar till 48 KiB. Större buffertar och marginaler minskar mängden återkommande arbete. Effekten mäts enligt [verifieringsrapporten](BOARD_TESTS.sv.md). [Espressifs SPI-DMA-dokumentation](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/spi_master.html) · [ST77922-komponenten](https://components.espressif.com/components/espressif/esp_lcd_st77922/versions/2.1.1/readme) · [ST7796-komponenten](https://components.espressif.com/components/espressif/esp_lcd_st7796/versions/1.5.0/readme)

För ytterligare ett kort med 480 × 320 användbara pixlar, lägg till en kortheader och en `.cmake`-fil i `firmware/boards/`. Filnamnet är profilnamnet med gemener. Ange target och återanvänd motsvarande SDK-standardvärden och partitionstabell. Definiera displaybuss, touchprotokoll, orientering, reset, bakgrundsbelysning och buffertar i kortheadern. Återanvänd kortets display- och touchadapter när styrenheterna matchar. För en ny styrenhet behövs en adapter i hårdvarulagret, där `display.cpp`, `touch_capacitive.cpp`, `touch.cpp` och `board_storage.cpp` ansluter till den gemensamma applikationen. Om kortet behöver annan flashstorlek eller layout, koppla nya SDK-standardvärden och en ny partitionstabell till samma profilval och uppdatera paketeringen för den modellen. Bygg i en egen katalog och kör de fysiska proven.
