# Fortsättning

## GitHub-förberedelser för 1.0 Beta

Produktionsbasen är `8bc4c0f`. Den rena källexporten ligger i `dist/github-source-v1.0-beta/` och har en enda commit, `8166e9f`. Den lokala utvecklingshistoriken finns kvar i `.git-local` och säkerhetskopian i `dist/private-preview/meshcore-live-monitor-8bc4c0f.bundle`. Projektägaren har godkänt MIT och befintlig copyrighttext.

Firmware och Linux byggdes från en separat ren klon. Produktionsfiler och SDK-konfiguration jämfördes med långtidstestbygget. De fyra befintliga testerna passerade och Linux-replay gav 127 rapporter, 26 händelser och 83 länkar. Distributionsfilerna finns i `dist/v1.0-beta-8bc4c0f/`. Den sammanslagna flashbilden innehåller nodpartitionen på `0x310000`. SD-arkivet innehåller 189 detaljblad och regionbladets URB1 med CRC `546d6e98`. Kontrollsummor, kartmanifest och filinnehåll verifierades.

Det nya GitHub-repositoryt `hgpuke/meshcore-live-monitor` är privat. Inför publicering återstår långtidsgodkännande, fysisk provinstallation av den sammanslagna bilden och avstämning av tjänstevillkoren för betatrafik och CoreScope. Läs `docs/PUBLISHING.md` före offentliggörande.

## Trafikkapacitet på FNK0114S

Hårdvarutestet av `0c12d42` gav 82 744 B ledigt internt heap, 77 824 B största block, 62 556 B lägsta heap och `queue_full=0` efter fem minuter med 149 noder. Både spår och animationer nådde sina platsgränser. Firmware har nu 512 trafikspår och 32 animationer, med samma uttoning över 180 sekunder.

Den länkade ESP32-filen visar **18 080 B extra statiskt DRAM**. `TrafficView` växte från 3 736 till 21 816 B med 40 B per plats. Sorteringsfunktionens stackram ökade från 352 till 2 080 B för spår och från 96 till 176 B för animationer. Anropen körs i följd på den befintliga appstacken på 8 192 B. Firmware byggdes och de fyra CTest-testerna passerade. Vid hårdvarutest med tät trafik, följ särskilt avvisade spår och animationer, `main_stack_unused_min` och omritningstiden.

## Minnesmappat nodregister

ESP32 migrerar SD:s `nodes-lpi.json` till `nodes-lpi.mnr` och behåller JSON-originalet. Flashpartitionsfilen måste flashas första gången. `nodes` ligger på `0x310000`, efter oförändrad NVS och 3 MiB app-partition. Inget SD-kort behöver formateras. Vid avbruten flashskrivning återställs läskopian från den validerade SD-filen. Inkommande MQTT-metadata syns direkt, medan journalen sparas ungefär var 30:e sekund. Sammanfogning startas utanför mottagningskedjan efter en trafikpaus eller vid CoreScope-synk.

QEMU-provet använde ESP32/Xtensa, en minnesmappad flashpartition och separat FAT-lagring för sammanslagning. Värdena anger faktisk förbrukning av internt heap i provet, i byte. Markörkolumnen är ett uppmätt maxfall med alla noder i kartutsnittet. Ändringsbufferten för 32 poster kostade ytterligare 4 868 B vid varje storlek.

| Noder | Register och aktivitet | Alla markörer | Extra topp vid sammanslagning |
|---:|---:|---:|---:|
| 150 | 2 652 | 1 220 | 6 048 |
| 500 | 8 372 | 4 100 | 7 488 |
| 1 000 | 16 692 | 8 196 | 9 536 |
| 2 000 | 32 816 | 16 388 | 13 808 |

Flashkopiering använde ytterligare 8 884 B under en separat fas i provet. HTTPS, MQTT och kartresurser låg utanför mätningen. Exakta nyckeluppslag och uppslag på tre byte tog i snitt cirka 3 respektive 4 µs i emulatorn. Avbrott mellan flashradering och skrivning följt av återinläsning från FAT verifierades för samtliga storlekar. Replay gav 127 rapporter, 26 händelser och fortsatt 100 geografiska länkar med ESP32-gränserna. Samtliga 83 Linuxlänkar hade samma evidensklass.

Hårdvarutest på FNK0114S. Flasha enligt `build-fnk0114s-urban/flash_args`, inklusive partitionstabellen. Starta med befintligt SD-kort och kontrollera `Migrated … nodes`, `Node flash refreshed` och att nodpanelen fungerar även efter omstart. Kör med detaljkartan aktiv och kontrollera `queue_full`, `Node registry admissions rejected`, `internal_free`, `internal_largest` och `main_stack_unused_min` vid uppstart, CoreScope-synk och återanslutning. Mät särskilt SD-tiden under sammanslagning med aktiv trafik. Provet kördes utan fysisk display eller aktiv MQTT.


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

På kortet fungerar v0.6 inklusive verklig Public Chat. I v0.6.1 samlar **Meny → Konfiguration** anslutningsstatus, tema, hemposition, diagnostik och SD-underhåll. Uppstartsstatus försvinner vid MQTT-anslutning eller efter 25 s. ESP32-kartan använder därefter 480 × 320. Public Chat visar avsändare och radbruten text. Paketmonitorn visar upp till tio rader med lokal mottagningstid, typ, nod, RSSI och SNR. Pakettiden visas enligt dagens Europe/Stockholm-regler och lagras fortsatt i UTC i samma SD-format.

V0.6 kunde redan läsa chattposter från RAM. Senastevyn kontrollerade nya poster med upp till 600 ms intervall, och en full batch kunde skrivas synkront under mottagningen. V0.6.1 köar avkodad chatt i RAM, ritar uppdateringen i senastevyn och skriver sedan SD-batchen. Jämför samma hash i `Chat decoded` och `Chat visible`. `mqtt_ms` är tiden för hela mottagna MQTT-rapporten, `ready_ms` är klar avkodning, `t_ms` i visningsloggen är efter uppdatering och `Chat SD batch` visar skrivtiden. Jämförelse mellan `sent_utc` och `received_utc` kräver att avsändarens klocka stämmer. Orsaken till minutobservationen behöver mätas på kortet.

Statistik räknar första observationen per händelse från befintlig SD-historik i 12 femminuters- och 24 timintervall. Det pågående intervallet ingår. Grå staplar har ofullständig eller obekräftad täckning. Streck markerar avsaknad av verifierade data. Efter omstart går tidigare uppkopplingstid inte att verifiera, och även där visas bevarade händelser som partiella. Sessionsräknare och typfördelning gäller sedan uppstart. Permanent statistikdata minskade från 216 till 84 B. Kontrollera grafik, historik, touch och `queue_full` på kortet.

## V0.6.2

Passiv TLS-prenumeration på LPI gav 86 paket under 190 s och 62 under en separat samtidig jämförelse på 115 s. Linuxkällan tog emot alla 62 matchande kuvert. Dess fyra extra paket kom efter att jämförelseprenumerationen stoppats. Inga paket var retained och inget var Public (26 grupprapporter hade kanalbyte `0x81`). De två äldre LPI-insamlingarna innehöll 41 respektive 18 grupprapporter, med kanalbyte `0x81` respektive `0x86`. LPI gav ingen retroaktiv pakethistorik vid prenumeration. De tre telefonmeddelandenas enskilda väg kan därför fortfarande behöva jämföras under ett samtidigt hårdvarutest.

Värdreplay med ESP32:s gränser och samma historikkod lagrade alla 127 respektive 62 paketobservationer och räknade 26 respektive 6 pakethändelser, samma antal som Linux i samma replay. ESP32:s ruttbudget gav 28 respektive 19 observerade länkar, Linux 83 respektive 64. Fyra sparade observationer per händelse var den dominerande kapacitetsgränsen. Ett jämförelseprov med 16 gav 68 respektive 47 länkar med övriga ESP32-gränser kvar. Okända ändpunkter och saknade koordinater ger separata diagnosräknare för länkförsök. Kö, ruttbudget och historikens filformat har behållits.

Ruttgränsen på 16 hopp stoppar nu bara rekonstruktion. Paketet går vidare till historik, gruppering och eventuell Public-avkodning. Verifierad Public-text med en trasig UTF-8-sekvens behåller resten av texten. Referenspaketet testades med olika rutter och observatörsformat och sparades som en chattpost. Chatten sorterar i mottagningsordning och följer botten när senastevyn används. Manuell skrollning och äldre sidor behåller läsläget.

Slå på diagnostik och börja den oberoende prenumerationen före testet. Efter `MQTT/TLS subscribed` kan samma hash följas i `MQTT received`, `Chat decoded`, `Chat duplicate` eller `Chat rejected`, `Chat stored` och `Chat visible`. Om rapporten saknar tillräckliga råbyte anges `hash=?`. `rx_ms` och `process_ms` visar köväntan inklusive avkodning fram till rapporthanteringen. Jämför dem med SD- och vybytestider samt `queue_full` under panorering och vybyte. Den samtidiga inspelningen nådde sex paket på 400 ms. Köförlust på ESP32 under last är ännu inte mätt.

## Stabilisering inför 1.0 Beta

ESP32 behåller upp till 32 kompakta observationsreferenser per händelse, 8 B per referens, med delade kodade vägar i högst 512 B. Länktaket är 32 per händelse och länkregistren använder sammanhängande poster. Rekonstruktion körs när routingevidens eller nodregistret ändras. Tiominutersfilen gav 100 geografiska länkar och 0 `frame_rejections`, tidigare 28 och 63. Samtliga 83 Linuxlänkar återfanns med samma evidensklass. Av de 100 länkarna var 4 verifierade och 96 enbart härledda. Alla profiler gav 127 rapporter och 26 händelser. Uppskattad topp för lagrad rutt- och länkdata inklusive arbetsvektor var 1 747 B mot 1 060 B i samma replay, exklusive allokerarens overhead. Hårdvarans heap och renderingskapacitet återstår att mäta.

`frame_rejections` räknar försök att spara ny routingevidens när observations- eller vägbudgeten är full. Ny betyder här en kombination av observatör, riktning och kodad väg som saknas i den sparade evidensen. Riktningar utan identifierbar observatör normaliseras till okänd. Upprepade avvisningar kan räknas flera gånger. MQTT-köförluster, för långa vägar, länkgränser och lagringsfel har egna räknare. TRACE behöver ingen rekonstruktionsplats.

ESP-IDF:s Xtensa-port rapporterar stackens historiska minimimarginal i byte. De uppmätta 324 B gäller appuppgiften under hela körningen. Kompilatorns `-fstack-usage` visar 1 360 → 64 B för MQTT-dränering, 2 528 → 1 504 B för paketdetaljen och 1 344 → 832 B för CoreScope-nedladdningen. MQTT läses direkt ur köplatsen, som frigörs efter avkodning före historik och rekonstruktion. Stacken är fortsatt 8 192 B. Vid kallstart med diagnostik visas `Main stack minimum` med senaste fas där marginalen sjönk. Följ detta tillsammans med `internal_min`, `queue_full` och `visual_rejections` under chatt, ping och paketdetaljer. Exakt fas för tidigare 324 B behöver fortfarande fastställas på hårdvaran. [ESP-IDF:s stackdokumentation](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-guides/performance/ram-usage.html)

## Slutlig stabilisering inför 1.0 Beta

Hårdvarans watchdog visade att LVGL:s ritkö stod still vid lagerallokering medan kartan uppdaterades kring Meny. Den tidigare spårritaren kunde begära upp till 5 120 B sammanhängande pixeldata per ARGB-lager plus metadata. LVGL 9.5 lämnar uppgiften väntande vid ett allokeringsavslag och försöker igen under samma skärmuppdatering. Det gav samma låsning i ett värdprov där en ARGB-allokering nekades under menyomritning. Hårdvaruloggen visar inte om det första avslaget berodde på fragmentering, total heap eller LVGL:s lagerbudget. Menyns vanliga panel och knappar har inga egna mellanlager. [LVGL:s lagerallokering](https://github.com/lvgl/lvgl/blob/v9.5.0/src/draw/lv_draw.c)

ESP32 komponerar varje spår i en återanvändbar ARGB-buffert på 1 280 B och blandar det direkt i den befintliga RGB565-remsan. Det skapar inga LVGL-ritlager per spår. Menyprovet slutförde 20 displayeröverföringar när samtliga ARGB-heapallokeringar nekades. Ett pixelprov med linjer och ringar vid 0, 60 och 120 s matchade den tidigare kompositionen i båda teman. Vid låg marginal kan meny eller nodpanel tillfälligt frigöra detaljkartan. Utsnittet behålls och detaljkartan väljs igen efter stängning. `before menu`, `menu opened` och motsvarande nodloggar visar ledigt heap och största block. Tröskeln för att frigöra detaljdata är under 14 KiB fritt eller under 4 KiB sammanhängande. Vid mindre än 6 KiB fritt eller 2 KiB sammanhängande efter återvinning loggas avslag för panelen.

Spårplatsen är 40 B mot tidigare 64 B. 80 spår och 12 animationer använder 3 680 B mot 3 840 B för de gamla platsbuffertarna. Netto tillkommer 1 120 B för platser och blandningsbuffert tillsammans. Spårplatsen förnyas på samma länk i båda riktningarna och behåller den 180 sekunder långa uttoningen. Pulsplatser blir lediga efter cirka 650 ms från respektive pulsstart utan att påverka spåren. Planerade länkar har kvar sin livslängd. `Visual capacity` redovisar `trace_rejections` och `animation_rejections` separat. Ett värdprov fyllde alla 80 spår även med fullt animationslager och kontrollerade återanvändning samt utgång över tidsräknarens omslag.

Tiominutersreplay med ESP32-gränser gav fortsatt 100 länkar, med alla 83 Linuxlänkar representerade och noll ramavvisningar. De fyra CTest-testerna passerade. Xtensa-byggens stackramar är fortsatt 64 B för MQTT-dränering och 1 504 B för paketdetaljen, med 8 192 B appstack. Hårdvarutest: kallstarta med diagnostik, upprepa `!ping` i maximal Linköpingszoom, öppna Meny och nodpanelen och växla huvudvyer. Jämför heap, stackmarginal, omritningstid och separata kapacitetsräknare innan beta godkänns.

Sandlådan monterar `.git` skrivskyddat. De lokala commitsen ligger i `.git-local` och kan granskas med `git --git-dir=.git-local --work-tree=. log --oneline`.

## GitHub-distribution inför 1.0 Beta

Publiceringsförberedelserna utgår från `9ebacbc`. Firmware, kartor och UI har
inte ändrats. Ren Linux- och ESP32-byggning är verifierad. Vid ren
ESP32-byggning används versionslåst LVGL med projektets `lv_conf.h` enligt
README. `dist/v1.0-beta/` innehåller firmwarekandidat, SD-paket, licenser och
kontrollsummor. `dist/private-preview/` har den gamla, exakta flashbilden
och ett separat SD-paket med 109 cachelagrade noder för lokalt prov.
Den gamla bilden innehåller en lokal användarsökväg; den publika kandidaten
är ombyggd från samma revision med sökvägsmappning, utan hårdvarutest.
Flashlayouten är kontrollerad mot det befintliga bygget. 189 kartblad plus
regionkarta täcker 100 av 100 tätorter på tre detaljnivåer.

Se [publiceringsinstruktionen](docs/PUBLISHING.md) för granskning,
licensbeslut och säker export från `.git-local`. Stäm av CoreScope-tjänsten
med Meshat. Det publika SD-paketet skapar nodcachen vid första synkning.
Vänta på godkänt långtidstest och första installation av kandidaten före
betatagg och GitHub-publicering.

## Tätortslager inför 1.0 Beta

Provpaketet i `build-urban-maps/ostergotland/` behåller befintlig kartgeometri
och lägger till SCB:s gränser och geografiskt förankrade namn för 100 av 100
tätorter i regionkartan och på alla tre detaljnivåer. Förenklingen anpassas
per nivå. Ytor under ungefär 16 projicerade pixlar² eller 3 px tvärmått visas
som fyllda cirklar. Tätortsnamn fästs vid en punkt inne i SCB-polygonen och
döljs vid kollisioner. Kartkrediten omfattar SCB. [SCB:s tätortsdata](https://www.scb.se/vara-tjanster/oppna-data/oppna-geodata/statistiska-tatorter/)

LPM2 har ett valfritt `URB1`-tillägg efter ortnamnen. Manifest, filnamn,
kontrollsummor och SD-uppladdning använder samma format som förut. Den nya
firmwaren läser även äldre kartor. Flasha den innan provpaketet laddas upp
som en katalog i SD-underhållet. En aktiv regionkarta med tätortslager går
före ett äldre blad i SD-roten. Provpaketet är 7 521 173 B uppackat och kan
återskapas med:

```sh
python3 tools/make_region_maps.py --scb /sökväg/till/SCB-2025.gpkg \
  --urban-from sdcard/ostergotland --output build-urban-maps/ostergotland
idf.py -C firmware -B "$PWD/build-fnk0114s-urban" -p /dev/ttyUSB0 flash monitor
```

ESP32 strömmar trianglar för aktuellt utsnitt vid navigering och sparar
sammanslagna pixelsegment till remsrenderingen. Segmentcachen använder högst
6 KiB, med cirka 512 B för cachens objekt inklusive cirklar och cirka
2,7 KiB för tillkommande namn i regionkartan. Vid låg heap ritas berörda
ytor som cirklar och en varning loggas. Värdprovet med 5 995 utsnitt nådde
5 900 B segmentdata utan kapacitetsavslag. Firmware och Linux byggde, de
fyra befintliga testerna passerade och Replay med ny karta gav 127 rapporter,
26 händelser och 83 länkar.

Kontrollera färger och förankring, särskilt vid kust, och jämför
`projection_us`, `geometry_us` och heap i diagnostiken på FNK0114S.
Publiceringspaketet i `dist/v1.0-beta/` väntar på godkännandet.

## Slutvalidering av SD-kartpaket

Det giltiga tätortspaketet kunde avvisas av regionkartans gamla
minnesuppskattning. Med 111 ortnamn krävde den 75 906 B ledigt och 22 472 B
sammanhängande, mot 65 026 B ledigt för den äldre regionkartan. Samma
geometri har 2 745 punktreferenser men bara 1 051 unika punkter. De
verkliga geometri- och indexallokeringarna ligger kring 46 kB inklusive
12 KiB arbetsreserv, före filbuffertar och allokerarens overhead.

SD-hanteraren kontrollerar alla manifestreferenser, storlekar, CRC och
LPM2-data. Därefter provladdas regionkartan med samma stegvisa kontroll som
vid faktisk kartinläsning. Den befintliga 12 KiB-reserven behålls och A/B
aktiveras först när alla kontroller lyckats. Seriell logg skiljer på
manifestfel, saknad fil, storlek eller CRC, inkompatibelt format,
ogiltiga kartdata och misslyckad minneskontroll eller allokering.

Värdprovet körde själva uppladdningshanteraren med simulerad heap. Det
reproducerade den gamla firmwarens avslag av provpaketet, verifierade
att föregående slot skyddades vid negativa fall och aktiverade provpaketet
med den nya koden. Firmware byggd och alla fyra befintliga tester godkända.
Flasha från `build-fnk0114s-urban` och ladda upp samma paket från
`build-urban-maps/ostergotland/`. Exakt ledigt heap vid det tidigare
hårdvaruavslaget är okänt.

## Tätortslager och detaljheap efter hårdvarutestet

Provarkivets 192 filer stämmer med katalogen och manifestet. Basgeometrin
matchar 1.0-betakandidaten i alla 190 LPM2-filer. 181 filer innehåller URB1.
De nio övriga täcker utsnitt utan tätortsgeometri i sin detaljnivå. Regionbladet
är 38 063 B med CRC32 `546d6e98` och 100 tätortsgrupper. Vid uppstart och
efter SD-underhåll loggas aktiv slot och regional CRC. Kartbyten loggar
om den valda filen innehåller URB1, även om en äldre detaljkarta används.

I Espressifs QEMU gick data genom ESP32:s FatFs och den vanliga
RGB565-remsrenderingen. Park och vatten behölls över tätortsytor på
detaljblad. Ett injicerat avslag på den valfria 6 KiB-segmentallokeringen
tömde både ytor och cirklar i förra versionen. Nu överlever cirklarna.
Med det felet injicerat räknades 97 ritade cirklar i regionprovet och
19 i detaljprovet i båda teman. Diagnostik visar `Settlements loaded`
och `Settlements rendered` för varje omritat utsnitt. Serien från kortet
angav varken aktiv CRC eller projektionsfel, så den exakta orsaken till
det tomma lagret på kortet återstår att bekräfta.

Tätortstrianglarna gick aldrig in i detaljkartans geometriindex. Jämfört
med betakandidaten tillkom dock cirka 2,7 kB för regionala ortnamn
och upp till 6 KiB för ett cachat tätortsutsnitt. De släpps före en ny
detaljinläsning. Regionnamnen läses separat när reservkartan åter behövs.
Förkontrollen räknar nu kartans indata och indexfaser var för sig och
behåller 12 KiB arbetsreserv. Indexen ersätter rågeometrin före
allokering av projektionscache. Det gamla indexmeddelandet mätte fritt
heap efter att punktbufferten redan frigjorts. Nya loggar fångar värdet
vid avslaget. Tre provutsnitt på de rapporterade bladen gick att indexera
med 36 464–36 496 B fritt och 19 456 B största block i QEMU. Firmware byggd
och alla fyra CTest-tester godkända.

Flasha från `build-fnk0114s-urban`. Kontrollera `regional CRC=546d6e98`,
`(URB1)` och antalen i diagnostiken. Samma provpaket kan ligga kvar på
SD-kortet. Publiceringspaketet väntar på hårdvarugodkännande.

## Wi-Fi-felsökning, etapp 1

`logs/traces512-20261214-141618.log` från betan visar första långvariga MQTT-avbrottet efter 1:50:33. Före första omstarten registrerades ingen Wi-Fi-frånkoppling eller förlorad IPv4. Efter avbrottet kom 280 anslutningstimeouter och 82 DNS-fel, med en kort lyckad prenumeration vid 2:44:56. Lägsta rapporterade interna heap var 32 520 B och `queue_full=0`. Efter omstart dominerade `WIFI_REASON_AUTH_EXPIRE` före IP-tilldelning. Första omstarten fick IPv4 efter 8:09 och påbörjade CoreScope. Nästa körning hade ännu ingen IPv4 i den analyserade delen. De två omstarterna föregicks av avbrott i seriell inläsning, så resetorsak saknas. Orsaken till det ursprungliga nätavbrottet kan inte fastställas från loggen.

ESP-IDF 6.1 och ESP-MQTT 1.1.0 bekräftar att `Ready` följer IP-händelser utan en aktiv statuskontroll, att appen saknar egen timeout för `Connecting` och att MQTT-klienten får återansluta vid utebliven Wi-Fi. Standard för Wi-Fi-strömsparläge är `WIFI_PS_MIN_MODEM`. Atomics och länkgeneration skyddar enskilda värden, men kontrollen av länken och efterföljande MQTT-åtgärder är inte atomiska tillsammans. En försenad frånkopplingsbegäran kan nå en ny session. Loggen visar ännu inget sådant förlopp.

Bygg lokalt med `idf.py -C firmware -B "$PWD/build-fnk0114s-wifi-diag" -DMESHMON_WIFI_DIAGNOSTICS=ON build`. På kort med betans partitionstabell används `idf.py -C firmware -B "$PWD/build-fnk0114s-wifi-diag" -p /dev/ttyUSB0 app-flash monitor`. `netdiag` är aktiv även i normal loggning och visar anslutningsförsök, stations- och IP-händelser, tillståndsövergångar, nät- och heapstatus vid MQTT-fel samt DNS och en nätöversikt var 60:e sekund. Kretsens Wi-Fi- och MQTT-beteende är detsamma som i betan. Samla loggen från uppstart till eventuell återhämtning. Maskera BSSID och adresser innan loggen delas offentligt.

Första hårdvaruloggen från diagnostikbygget matchade rätt ELF men saknade `netdiag`. Normallägets globala WARN överstyrde den nya taggen. Diagnostikbygget undantar nu `netdiag` från den filtreringen. Kontrollera `WiFi diagnostics active` vid uppstart. I första försöket dominerade fortfarande `AUTH_EXPIRE` och ingen IPv4 tilldelades i den analyserade delen.

Displayen fick IPv4 på telefonens hotspot efter att ett avslutande mellanslag i hotspottens namn tagits bort. Wi-Fi höll sig anslutet under testet, medan MQTT fick anslutningstimeout och CoreScope fick ett avbrutet HTTP-svar. Laptopen fick senare TLS, CONNACK och SUBACK via samma hotspot.

I diagnostikbygget tar USB-serieporten på 115 200 baud emot `net ping` (tre IPv4 ICMP-ekon till gateway), `net dns` (IPv4-uppslagning av `mqtt.meshat.se`) och `net tcp` (TCP till `92.33.253.119:8883` och därefter första uppslagna IPv4-adressen). Kör ett kommando i taget via `idf.py monitor`. `netdiag` visar returvärden, errno och tider i mikrosekunder. En tillfällig uppgift kör varje prov utan att pausa MQTT. Provgränserna gäller endast provens egna sockets. Hotspot väljs som tidigare i `wifi.txt`.

Vid mycket loggtrafik, stäng `idf.py monitor` och kör `python tools/netprobe_console.py` i ESP-IDF-miljön. Konsolen skickar ingen reset och visar kommandon med lokalt eko samt enbart provsvar. Alla mottagna serierader sparas i en ny fil under `logs/`. Avsluta med `exit`.
