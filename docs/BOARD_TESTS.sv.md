# Verifiering av kortprofiler

Firmwareversionen i granskningspaketen kommer från `b1ad96b`. Profilerna byggdes i separata kataloger i en ren Git-klon med ESP-IDF 6.1 och de låsta beroendena.

## Mjukvaruprov

| Profil | Byggresultat | Appavbild | Ledigt i apppartitionen | Statisk minnesmarginal enligt länkartan |
| --- | --- | ---: | ---: | --- |
| FNK0114S | Godkänt, ESP32 utan PSRAM | 2 076 592 byte | 1 069 136 byte | DRAM 99 701 byte |
| FNK0104N | Godkänt, ESP32-S3 med oktal PSRAM | 2 196 032 byte | 1 998 272 byte | DIRAM 162 617 byte |
| FNK0104S | Godkänt, ESP32-S3 med oktal PSRAM | 2 170 080 byte | 2 024 224 byte | DIRAM 164 737 byte |

- Den gemensamma firmwarekoden kompilerades för samtliga profiler. Ett extra FNK0104N-bygge med `MESHMON_DISABLE_PSRAM=ON` kompilerades med `CONFIG_SPIRAM` avstängd.
- `ctest` klarade `core` och `flash-map-image`. Det befintliga testet kördes med projektets tillgängliga replayfixturer. Det nya värdtestet använder samma C++-avbildsläsare som firmware. Den avvisar bland annat tom, avkortad, korrumperad och överlappande kartdata, samt ogiltiga storlekar. Den läste också den faktiska paketerade Östergötlandsavbilden.
- Avbilden `ostergotland-urb1-546d6e98` verifierades mot manifestet. 190 LPM2-filer ryms, inklusive den regionala kartan, inom 8 MiB med 853 547 byte kvar. Container-CRC32 är `a68f3666` och den regionala kartans CRC32 är `546d6e98`.
- Båda S3-profilerna gav samma partitioner. Binärtabellernas kontrollsummor, flashgränser och placeringar kontrollerades. Tabellen för FNK0114S behåller NVS, app och nodpartitionen vid samma adresser. Verktyget avvisade en avsiktligt överlappande partitionstabell även när dess tabellchecksumma räknats om. CMake avvisade en okänd kortmodell och en profil med fel target.
- De sammanslagna S3-avbilderna skapades med esptool och ingående segment jämfördes byte för byte. FNK0114S packades med befintligt releaseverktyg, inklusive microSD-arkivet. WiFi-verktygets NVS-avbild skapades med tillfälliga testvärden för öppet nät, lösenordsfras och 64 hextecken.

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
