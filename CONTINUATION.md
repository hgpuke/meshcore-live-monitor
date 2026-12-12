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

Etapp 2 är verifierad på FNK0114S. Vid livetrafik återstod 73 516 byte internt heap, största blocket var 65 536 byte och lägsta heapvärdet 56 928 byte. PSRAM saknas.

Etapp 3 delar avkodning, trafikmotor och spårgrafik med Linux. ESP32:s kö begränsas till fyra meddelanden om högst 1 KiB och hanterar paketrapporter och nodstatus. Trafiken behåller högst 6 händelser samtidigt för rekonstruktion, 24 spår för uttoning och 12 animationer. Uttoningen använder rutor om högst 5 120 byte i stället för en bred ARGB-ritremsa om upp till 30 720 byte. LVGL:s lagerbudget är 6 KiB. Etapp 3 är verifierad på kortet. Vid trafik uppmättes cirka 58 KiB fritt heap, största block 50 KiB, lägsta fria heap 36,8 KiB och omritningstid 430–500 ms.

Etapp 4 har touch, panorering och zoom. På kortet bekräftades 40 MHz LCD-SPI och DMA med högst 16 368 B per transaktion. Helomritning tog 5,49–8,24 s, varav 4,60–7,07 s i kartgeometrin och 0,32–0,40 s i SPI. En partiell omritning tog 409 ms med 355 ms geometri och 5 ms SPI. Under livetrafik mättes 55 052 B ledigt internt heap, 47 104 B största block och 39 344 B lägsta fria heap.

Vid utebliven `touch.cal` visas fyra kalibreringskryss före kartan och nätverket. Kontrollvyn visar pennans träffpunkt innan värdena sparas. Navigationsknapparna behåller ett påbörjat tryck till pennlyft, och SPI-drivrutinen äger nu GPIO 33. Kalibrering, zoom in och husknappen är verifierade på kortet. GPIO 33-varningen är borta. [README](README.md) beskriver flashning och kalibrering.

Före kartoptimeringen tog regional helomritning 7 402 ms, varav 6 404 ms geometri och 362 ms SPI. Inzoomat tog den 5 683 ms. Under trafik mättes 55 860 B fritt heap, 51 200 B största block och 36 772 B lägsta fria heap. Firmwaren indexerar LPM2-hörn och projicerar dem en gång per kartutsnitt. Fyllda ytor ritas direkt i samma RGB565-buffert utan trianglarnas kantlinjer. På nuvarande kartfil tillkommer cirka 2,9 kB geometridata. Helomritning använder 18 fullbreddsband med touch- och MQTT-bearbetning mellan banden. Zoomsteget är 1,50. Jämför `Timing navigation`, `projection_us` och heapvärden på kortet.

Kartoptimeringen i `d863785` är godkänd på kortet och märkt `v0.2`. Etapp 5A lägger till lokalt aktiverat SD-underhåll med blockvisa, kontrollerade uppladdningar och MQTT-paus. `maps/lpi.lpm` har företräde framför rotfilen. Etapp 5A och uppladdning via WiFi är godkända på kortet.

Etapp 5B är verifierad på kortet. Den uppdaterade Linköpingskartan i `sdcard/maps/` täcker 15,10–16,07° Ö och 58,27–58,57° N. Detaljvalet kan börja vid skala 0,185 när hela vyn ryms. Maximal zoomskala är 0,96. Kartan är 6 440 B, med 7 590 B indexerad geometri inklusive projektionscache och cirka 9 kB totalt med ortnamn. Stångån och Kinda kanal prioriteras och vattendrag ritas två pixlar breda. De två verifierade OSM-gränserna ingår. Komplett kommunal stadsdelsindelning med verifierad återanvändningslicens saknas.

ESP32 behåller högst 48 observerade spår och 12 animationer. DWARF i firmwarebygget visar 64 B per post i stället för 96 B. Totalen ökar med 384 B. Den tidigare gränsen på åtta synliga spår per delyta är borttagen. Nya spår avvisas när bufferten är full. Avvisningar, återtagna länkpåståenden och ruttmotorns kapacitetsgräns loggas. Planerade hopp är kortvariga och neutrala. Kartprestanda, vattenlinjer och spårens uttoning återstår att kontrollera på kortet.

På kortet fungerar detaljzoom, kartprestanda och Stångån i `f0eb28e`. Försvinnande spår har ännu inte kunnat reproduceras. Det nya kartpaketet återställer Roxen genom att bygga vattenpolygonerna före avrundning och klippning. Alla 28 stadsdelsnamn är prioriterade. De nio LPM2-bladen täcker tre detaljnivåer och paketet är 212 198 B. Firmwaren behåller det synliga fönstret plus en liten marginal i RAM. Beräknade 17–19 kB gäller inläst geometri, projektionscache och etiketter. Inläsningen behöver cirka 49–55 kB ledigt heap inklusive reserv. Följ `Detail window`, `projection_us` och `Timing navigation` vid nästa hårdvarutest.

`8c772fc` är verifierad på kortet. `sdcard/ostergotland/` täcker 100 av 100 tätorter enligt SCB 2025 på samtliga tre detaljnivåer. Paketet är 6 165 641 B med 189 detaljblad och en regionkarta. Linköpingsbladens geometri är identisk. Det största detaljfönstret är beräknat till 20 216 B inklusive etiketter, plus cirka 15 kB för regionkartan. Vid byte behöver detaljinläsningen högst cirka 53 kB ledigt heap inklusive arbetsreserv, eller 59 kB med marginal för panorering.

Det nya manifestet läses radvis. SD-underhållet överför en katalog sekventiellt till en separat plats och aktiverar den efter format- och CRC-kontroll. Första hårdvarutestet ska kontrollera komplett uppladdning, avbruten uppladdning, kartval mellan tätorter samt `Detail library`, heap och omritningstider.

`808297c` är godkänd på kortet och märkt `v0.3`. I v0.4 är normal loggning standard med trafik och heap var femte minut. **Diagnostik** i SD-underhållet sparas i NVS. Diagnostikläget behåller 10-sekunderssammanfattningar och detaljloggar. Tidigare `dropped` slog ihop full kö, nyttolaster över 1 024 B och fragmentfel. Inspelningen har 21 behållna statusmeddelanden och inga överskridanden för paket eller status. Köspik är därför sannolik för uppstartstapp, men det går inte att härleda exakt från den gamla räknaren. Fyra köplatser kvarstår. Räknarna skiljer på `filtered`, `queue_full`, `oversized`, `malformed`, `interrupted` och avkodarens `rejected`.

CoreScope uppdateras efter WiFi/NTP vid uppstart och sedan var sjätte timme. Nytt försök efter fel sker tidigast efter 15 minuter. MQTT/TLS pausas och kartminne frigörs vid behov. HTTPS-sidor läses blockvis via SD, och validerade noder slås ihop med cachen med företräde för färska ADVERT-data. Lokal ögonblicksbild gav 103 servernoder och 117 efter sammanslagning med 109 befintliga. Cirka 4 KiB uppskattas för de åtta nya noderna. TLS har 20 KiB konfigurerade in- och utbuffertar plus handskakningens behov. På kortet återstår att kontrollera heap, återanslutning och att loggläget överlever omstart.

`22a3169` är godkänd på kortet och märkt `v0.4`. Loggläge, uppstartssynk, SD-cache och MQTT-återanslutning är verifierade. Sextimmarssynken återstår. V0.5 visar nodinfo vid tryck. Närliggande träffar kan bläddras med **Nästa nod**. RSSI/SNR kommer från nodens mottagningsrapport och får egen ålder. Kugghjulet växlar tema och sparar eller återställer hemposition. Hemläge och tema lagras i NVS. Markörtabellen är 4 032 B, 576 B mindre än tidigare. Panelobjekten skapas vid öppning och frigörs vid stängning. Diagnostik loggar heap med panelen öppen och stängd.

De 13 gamla rutträknarstegen gäller 12 länkar per händelse, uppdelat på kandidater under rekonstruktion och redan levererade länkar under händelsens livstid. Den gamla summan kan inte dela upp fallen. En länk som stoppas av leveransgränsen kan nu inte ligga kvar som om den publicerats. För den rapporterade kartvyn med 2 466 referenser och 64 namn var förkontrollens krav 40 208 B ledigt och 10 376 B sammanhängande. Paketerat LPM2-blad är verifierat. Den gamla varningen kan inte avgöra vad som föll på kortet. Loggarna skiljer nu kartfel, heapkontroll och faktisk `std::bad_alloc` från varandra.

`910b031` är godkänd på kortet och märkt `v0.5`. I v0.6 växlar **Meny** mellan karta, Public Chat, paketmonitor och statistik. Kartans utsnitt sparas under vybyte. Detaljdata och föregående vy frigörs. Public Chat använder den dokumenterade Public-nyckeln, kontrollerar paketets MAC och deduplicerar på de 64 senaste chatthasharna. Avsändarnamnet kommer från meddelandet. [MeshCores paketformat](https://github.com/meshcore-dev/MeshCore/blob/main/docs/payloads.md) och [Companion-protokoll](https://docs.meshcore.io/companion_protocol/).

Historiken sparas som CRC-kontrollerade poster i `pk6.bin` och `chat6.bin` i SD-kortets rot. En äldre generation per fil behålls med suffixet `.old`. Maximalt 32 768 avkodade observationer och 2 048 chattmeddelanden ryms på 11,5 MiB. Batchar skrivs när de fylls eller efter upp till fem sekunder. En oskriven batch kan förloras vid strömavbrott. Paketmonitorn visar lokal mottagningstid i UTC och rapportens egen väg, med återstående hopp för Direct och gemensamt händelse-ID för flera observationer.

Statistiken gäller aktuell uppstart. Rapporter är hela icke-retained paketrapporter mottagna från MQTT, inklusive sådana som därefter avvisas. Händelser följer trafikmotorns gruppering. Nodtoppen räknar avkodade rapporter per identifierad observatör. Diagrammen använder femminuters- och timintervall. Köplatserna är fortsatt fyra. Appen frigör dem före avkodning, tömmer kön före ritning och filtrerar identiska statusuppdateringar som väntar i kön. MQTT får vänta högst 400 ms på en ledig plats. Jämför `queue_full` och `queue_peak` vid uppstart och panorering.

Permanent RAM-tillägg är cirka 2,7 KiB, varav historik och deduplicering står för cirka 2,3 KiB. Ingen ökning per nod. Ködränering tar ytterligare 1 296 B på befintlig appstack. LVGL-objekten för aktuell vy uppskattas till några KiB. Tidigare största detaljfönster var cirka 20 KiB och släpps utanför kartan. Kontrollera heap och `main_stack_unused_min` i diagnostikläget samt vybyte, verklig Public-trafik och historik efter omstart på FNK0114S. Inspelningen innehåller inga paket för Public-kanalen. Avkodningen kontrollerades med referenspaketet och ett svenskt meddelande.

Sandlådan monterar `.git` skrivskyddat. De lokala commitsen ligger i `.git-local` och kan granskas med `git --git-dir=.git-local --work-tree=. log --oneline`.
