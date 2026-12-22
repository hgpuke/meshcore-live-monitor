# Verifiering av kortprofiler

Firmwareversionen i granskningspaketen kommer från `aa41666`. Profilerna byggdes i separata kataloger i en ren Git-klon med ESP-IDF 6.1 och de låsta beroendena. Utgångspunkten är GitHubs `main` vid `c60caf9`.

Den föregående grenen utgick från den lokala utvecklingshistoriken med rot `a368a86`. Publika `main` börjar vid betaexporten `8166e9f`. De fyra S3-committen fördes över till en gren från publika `main`, som har det fullständiga kartbiblioteket. Kortprofilerna, display- och touchdrivrutinerna och grafikoptimeringarna överfördes i sin tidigare form.

## Mjukvaruprov

Samtliga fyra CTest-tester godkändes.

| Profil | Byggresultat | Appavbild | Ledigt i apppartitionen | Statisk minnesmarginal enligt länkartan |
| --- | --- | ---: | ---: | --- |
| FNK0114S | Godkänt, ESP32 utan PSRAM | 2 076 336 byte | 1 069 392 byte | DRAM 99 701 byte |
| FNK0104N | Godkänt, ESP32-S3 med oktal PSRAM | 2 195 792 byte | 1 998 512 byte | DIRAM 162 601 byte |
| FNK0104S | Godkänt, ESP32-S3 med oktal PSRAM | 2 169 840 byte | 2 024 464 byte | DIRAM 164 721 byte |

- Den gemensamma firmwarekoden kompilerades för samtliga profiler. Ett extra FNK0104N-bygge med `MESHMON_DISABLE_PSRAM=ON` kompilerades med `CONFIG_SPIRAM` avstängd.
- `core` klarade de befintliga testerna med lokala replayfixturer. `flash-map-image` avvisade bland annat tomma, avkortade, korrumperade och överlappande kartavbilder samt ogiltiga storlekar. Samma C++-läsare som i firmware verifierade även den paketerade Östergötlandsavbilden.
- `history-log` körde samma loggklass som firmware på ett värdfilsystem. Provet täcker upprepad rotation mellan de två segmenten, återläsning efter omstart, full kö och fullt segment, ett misslyckat filbyte, ett framtvingat kort skrivresultat mitt i en post, omförsök och CRC-fel. Det simulerar en avbruten skrivning på värden. Strömavbrott och slitage i LittleFS på ESP32-S3 återstår att prova.
- `map-package` verifierade att samma filer går in i SD-arkivet och S3-avbilden, att båda kan reproduceras och att paketeringen avvisar en för liten partition samt saknad eller avkortad URB1-sektion. Den gamla kartan och en avbild skapad från den avvisades under kontroll av verktygen.
- `sdcard/ostergotland` har samma Git-träd som publika `main`. Avbilden `ostergotland-urb1-546d6e98` innehåller 190 LPM2-filer, inklusive den regionala URB1-kartan. Den använder 7 535 061 byte av 8 MiB och lämnar 853 547 byte. Container-CRC32 är `a68f3666` och den regionala kartans CRC32 är `546d6e98`.
- Båda S3-profilerna gav samma partitioner. Binärtabellernas kontrollsummor, flashgränser och placeringar kontrollerades. Tabellen för FNK0114S behåller NVS, app och nodpartitionen vid samma adresser. Verktyget avvisade en avsiktligt överlappande partitionstabell även när dess tabellchecksumma räknats om. CMake avvisade en okänd kortmodell och en profil med fel target.
- Två körningar av FNK0114S-paketeringen från samma rena checkout och firmwarebygge gav identiska granskningsfiler. S3-kartavbilder skapade med FNK0104N- och FNK0104S-byggena blev identiska. De sammanslagna S3-avbilderna skapades med esptool och ingående segment jämfördes byte för byte. WiFi-verktygets NVS-avbild skapades med tillfälliga testvärden för öppet nät, lösenordsfras och 64 hextecken.

Minnesvärdena ovan kommer från `esp_idf_size` och visar länkat program före runtimeallokeringar. De är separata från den fria heapen när display, touch, nätverk och kartor är aktiva.

## Fysiska prov

Inget provkort var åtkomligt i byggmiljön. Följande gäller den nya firmwareversionen.

| Prov | Status | Kontroll på enhet |
| --- | --- | --- |
| Displayinitiering och färger | Ej utfört | Kallstart och varm omstart, RGB, invertering och liggande 480 × 320. Kontrollera ST7796 på FNK0104S och smala deluppdateringar på FNK0104N. |
| Touch och orientering | Ej utfört | Klicka i fyra hörn och mitten. Dra i alla riktningar och kontrollera att släpp avslutar gesten. Kör kalibreringen på FNK0114S. |
| WiFi, MQTT och synk | Ej utfört | Provisionera S3 över USB, starta utan SD, kontrollera NTP, MQTT, CoreScope och återanslutning efter tillfälligt nätavbrott. |
| Kartor och trafik | Ej utfört | Visa översikt och detaljblad, panorera och zooma i båda teman. Kontrollera ortnamn, tätortsytor, noder och samtidiga animationer. |
| Flashkartläsning och fel | Ej utfört | Starta med komplett, tom och avkortad kartpartition. Bekräfta att kartfel visas och att paket-, chatt- och statistikvyerna fungerar vid fel. Installera om kartpaketet och kontrollera återhämtning. |
| Beständig lagring | Ej utfört | Byt tema och hemutsnitt. Kontrollera WiFi, noder, paket och chatt efter omstart. Avbryt ström vid omslag till nytt historiksegment och under en noduppdatering. |
| Minnesåtgång och prestanda | Ej utfört | Samla loggarna enligt mätmetoden nedan. Kör FNK0104N med och utan PSRAM. Kontrollera kötoppar, touchrespons och återanslutningar under belastning. |
| SD-fri drift och kompatibilitet | Ej utfört | Prova båda S3-korten utan SD och med FAT32-kort för längre historik. Prova FNK0114S med ett tidigare kort och en uppdatering av enbart appen. |

## Mätning av grafik

Använd samma kartpaket och hemutsnitt. Slå på diagnostik i inställningarna och spara en serielogg. Prova först regional vy, sedan en detaljrik vy. Kör minst 20 lika långa panoreringar och 20 zoomsteg i varje konfiguration. Mät även minst två minuter med pågående MQTT-trafik och synliga animationer efter att CoreScope-synken är färdig. Prova FNK0114S som baslinje och jämför FNK0104N med det särskilda bygget utan PSRAM.

| Mätvärde | Loggrad eller metod |
| --- | --- |
| Ritning och geometri | `Timing navigation` och `Timing partial` rapporterar `lvgl_us`, `geometry_us` och `batches`. `Navigation start` loggar total projektionstid i `projection_us`. Rapportera median och 95:e percentilen för enskilda panoreringar samt genomsnitt per batch i trafikloggen. |
| LCD och buffertöverlapp | `lcd_us` mäter från fönsterkommandot till avslutad DMA. `wait_us` mäter blockerad väntan och `pixel_prepare_us` mäter byteväxling och eventuell rotation. LCD-tid och LVGL-arbete kan överlappa. Jämför `wall_ms`, `flushes`, `bytes` och `max_block` tillsammans. |
| Buffertar och marginaler | Uppstartsloggen rapporterar antal, storlek och minnestyp samt DMA-mellanbufferten. Samla `internal_free`, `internal_largest`, `internal_min` och motsvarande PSRAM-värden vid uppstart, efter detaljkarta och efter MQTT/HTTPS. Använd även minsta oanvända huvudstack. |
| Nätverk och input | Samla MQTT-kötoppar, tappade meddelanden och avbrott från samma körning. Kontrollera touchrespons under kontinuerlig panorering och under samtidig pakettrafik. |

Ritningstid, faktisk LCD-överföringstid och ledig heap i drift är **ej uppmätta**. Buffertstorlekar och statiska länkmarginaler är verifierade genom bygg och kodgranskning. Prestandajämförelsen kräver mätdata från de fysiska korten.
