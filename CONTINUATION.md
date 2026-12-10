# Fortsättning

Linuxprototypen är byggd. Från projektkatalogen startar `./build/meshcore-monitor --speed 10` Replay och `./build/meshcore-monitor --live` försöker ansluta till Meshat.

Emulatorn startar med ljust tema. **T** växlar mellan ljust och mörkt. Vyn sparar upp till 256 geografiska trafikspår. Linje eller ring och kontrastkant blandas först ihop med fasta färger. Spåret tonar sedan linjärt från 100 till 0 procents opacitet under 180 sekunder enligt `trace_lifetime_ms` i `src/linux/scene.cpp`. Ny aktivitet i endera riktningen återställer opaciteten och behåller den aktiva spårfärgen. En verifierad länk är heldragen och en härledd länk är streckad.

Länkar som täcks av sina ändpunkters nodmarkörer visas nu som en heldragen eller streckad ring runt deras geografiska mittpunkt. I tiominutersfilen kommer de första tre pakethändelserna utan positionerbara länkar. Sätt `MESHMON_TRACE_DEBUG=1` vid felsökning för att skilja mottagna länkhändelser från skapade, aktiva, ritade och utgångna spår i terminalen.

## Verifierat

- `trace_replay` jämför renderade pixlar med en linjär blandning av samma spår och kartbakgrund i båda teman. Testet kontrollerar färgen efter förnyad trafik, rensning vid 180 sekunder samt zoomning och panorering.
- CTest täcker avkodning, signaturer, prefixkollisioner, Flood, Direct, kartprojektion och full uppspelning i SDL:s dummy-drivrutin.
- LPI-registret importerades med 101 noder, varav 74 har position. Den paginerade exempelfilen lästes in med 50 noder. Skrivning och återläsning av nodcachen verifierades.
- Tiominutersfilen gav 127 paketrapporter, 26 pakethändelser och 83 positionerbara länkar. Hashvärdena stämde där rapporterna innehöll dem. Originalfilerna i `captures/` har verifierats med SHA-256.
- Den tidigare MQTT-insamlingen gav 66 LPI-paketrapporter vid kontrolluppspelning. Växling mellan Replay och Live samt mottagning via MQTT-adaptern verifierades med inspelade rapporter och ett ersatt mosquitto-gränssnitt.
- Live verifierades också mot Meshat.se under läsbarhetstestet. En TLS-prenumeration gav 13 paketrapporter och en pakethändelse.
- En tvåminuters körning med accelererad replay behandlade drygt 27 000 paketrapporter. RSS låg på cirka 17 MiB efter uppvärmning. ESP32:s minnesbehov behöver mätas separat.

## Återstår

Kontrollera läsbarheten på den fysiska displayen. Läsbarhetstestets skärmbilder togs i SDL:s dummy-drivrutin. [README](README.md) innehåller bygg- och startkommandon.

Etapp 1 är verifierad på FNK0114S. Efter första kartbilden återstod 247 852 byte internt heap med största block 122 880 byte och 0 byte PSRAM. Etapp 2 bygger med delad nodimport och nodgrafik, WiFi från SD, NTP och passiv MQTT över verifierad TLS. PSRAM-initieringen är avstängd. Nästa hårdvarutest gäller nodbild, återanslutning, paketräknare och seriella heapvärden under TLS och livetrafik.

Sandlådan monterar `.git` skrivskyddat. De lokala commitsen ligger i `.git-local` och kan granskas med `git --git-dir=.git-local --work-tree=. log --oneline`.
