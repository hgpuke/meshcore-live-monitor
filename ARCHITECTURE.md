# Arkitektur

Kortprofilerna delar LVGL- och MeshCore-applikationen. Texten nedan beskriver FNK0114S med SD. ESP32-S3-profilerna använder minnesmappad LPM2, beständig LittleFS-lagring och valfri SD-historik. Se [S3-guiden](docs/ESP32-S3.sv.md) för partitionerna, hårdvarulagret och profilvalet.

`src/core` är C++17. Den innehåller nodregister, paketavkodare, trafikmotor, Web Mercator-projektion och gränssnittet för dataströmmar. Plattformen tillhandahåller SHA-256 och Ed25519. Linux har OpenSSL, TLS-prenumeration genom libmosquitto och asynkron HTTPS-hämtning med curl.

## Noder och paketvägar

### Nodregister

- ESP32 använder `/sdcard/nodes-lpi.mnr` som huvudkopia. Första starten importerar `nodes-lpi.json` radvis och lämnar originalet kvar. Linux läser samma MNR1-format och använder `data/nodes-lpi.mnr` som standardcache. JSON är fortfarande ett in- och exportformat.
- MNR1 har en 64 B header och 142 B per nod, med 32-byte-nyckel, heltalsposition i grader × 10⁷, ADVERT-tid, roll och upp till 96 byte UTF-8-namn. Postens plats ger ett stabilt nod-ID. Ett sorterat tvåbyteindex per nod stöder binärsökning utan duplicerade nycklar. Header och registerinnehåll har varsin CRC. Prefix på 1–3 byte kontrolleras mot basen och ändringsbufferten. Okänd roll räknas som reläkandidat och saknad position kan aldrig lösa en kollision.
- En minnesmappad läskopia ligger i flashpartitionen `nodes` på `0x310000` (320 KiB). Den uppdateras efter att SD-filen validerats och aktiverats. Oförändrade sektorer hoppas över, och headern skrivs sist. En ogiltig eller avbruten flashkopia byggs om från SD. Applikationens 3 MiB-partition och NVS behåller sina adresser och storlekar. Filformatet ryms för 2 275 noder i denna partition. Tillgänglig intern heap kan ge en tidigare gräns.
- MQTT-ändringar syns direkt i en buffert med högst 32 ändrade poster. De skrivs i batcher till en CRC-skyddad SD-journal på högst 64 KiB. Journalen hör till en specifik SD-generation. Sammanfogning sker när bufferten börjar bli full och MQTT varit tyst minst en sekund, eller under ordinarie CoreScope-synk. CoreScope strömmas från paginerade SD-mellanlagringar och slås samman med befintliga poster utan att ändra deras ID. En utebliven eller nyare lokal ADVERT ersätts bara när källans tidsstämpel tillåter det. När resurserna tar slut loggas avvisade noduppdateringar och berörda prefix blir osäkra. Paketflödet och pakethistoriken fortsätter.
- Dynamiska sessionstillstånd allokeras i block om 32 noder med 16 B per ID. Kartan cachelagrar bara markörerna inom utsnittet med marginal, 8 B per markör. När cacheallokeringen nekas kan vyn projicera under ritning. Markörcachen släpps när kartvyn lämnas. Trafikvägar och UI behåller nod-ID:n över en registeruppdatering. Pakethistoriken innehåller fortfarande publika nycklar.

### Paketvägar

- Pakettyp, routing, hopplängd och hash härleds från `raw`. Hashen är åtta byte av SHA-256 över typ och payload, med det särskilda längdfältet för TRACE. Vissa observatörer återger råpaketet före ett relähopp tillsammans med den rapporterade längden efter hoppet. En sådan TX-rapport kan fortfarande bidra med råpaketets väg.
- Trafikmotorn samlar observationer under 20 sekunder från första rapporten för samma hash och routingfamilj. Flood lagrar observerade grenar. Direct använder den kvarvarande vägen och ett observerat suffix som stöd för slutsatser om förbrukade hopp. TRACE-ramar räknas medan SNR-fältet undantas från vägberäkning.
- Verifierade länkar har stöd från matchande TX/RX eller från en signerad ADVERT som rapporterats utan relähopp. Härledda länkar använder identifierade, intilliggande noder i den observerade vägen. Kvarvarande Direct-hopp visas streckade. En tvetydig identitet eller saknad position lämnar en lucka.
- Linux har plats för 24 aktiva pakethändelser, 16 observationer och 112 länkar per händelse, 48 MQTT-meddelanden i kön, 128 animerade objekt och 256 kvarvarande spår i vyn. MQTT körs i en egen tråd. Huvudtråden äger registret, trafikmotorn och all LVGL-användning.

### Trafikvisning på FNK0114S

Firmware håller upp till 512 geografiska spår och 32 animationer i separata
buffertar. Spåren tonar ut på 180 sekunder. En full animationsbuffert kan
utelämna en animation samtidigt som motsvarande spår sparas. Visuella
kapacitetsavslag har egna räknare, skilda från MQTT-kön och ruttmotorn.

## Karta

`map/lpi.geojson` är ett litet regionalt utdrag ur Natural Earth 1:10m. Det innehåller kust, sjöar, större vägar och utvalda ortnamn. `tools/make_map.py` triangulerar ytor och skriver LPM2. Formatet använder ett Web Mercator-rutnät med 2²⁰ enheter per världskant. Filen innehåller kartans origo, omfattning och separata lager av trianglar, linjer och namn. Punkterna lagras som 16-bitars lokala koordinater. Linux kan bygga detta enkla regionblad separat. Releasepaketet för FNK0114S
använder ett regionblad och 189 detaljblad från ett LPM2-bibliotek. Tillägget
URB1 innehåller SCB:s tätortsytor och reservcirklar. SD-underhållet validerar
manifest, filmängd och CRC före aktivering i en separat A/B-plats. LVGL
ritar med en partiell RGB565-buffert.

## Referenser

Implementationen använder formatreglerna från MeshCore och kontrolläser ADVERT mot meshcore-decoder. CoreScopes råvägar, unika prefix och tidsgruppering ligger till grund för samma principer i prototypen. Här lämnas prefixkollisioner öppna. CoreScope kan därutöver använda tidigare observerade grannrelationer som stöd. C++-koden är skriven för prototypen.

- [MeshCore Packet](https://github.com/meshcore-dev/MeshCore/blob/main/src/Packet.cpp), [routing i Mesh.cpp](https://github.com/meshcore-dev/MeshCore/blob/main/src/Mesh.cpp) och [ADVERT-hjälpare](https://github.com/meshcore-dev/MeshCore/blob/main/src/helpers/AdvertDataHelpers.cpp)
- [CoreScope hopplösning](https://github.com/Kpa-clawbot/CoreScope/blob/f4843ca2684bb8d4efda3d08a9183c446cbe1d14/cmd/ingestor/path_resolver.go) och [gruppering av observerade paket](https://github.com/Kpa-clawbot/CoreScope/blob/f4843ca2684bb8d4efda3d08a9183c446cbe1d14/docs/archive/DEDUP-DESIGN.md)
- [meshcore-decoder ADVERT](https://github.com/michaelhart/meshcore-decoder/blob/main/src/decoder/payload-decoders/advert.ts)
- [Natural Earth](https://www.naturalearthdata.com/about/terms-of-use/) och dess [GeoJSON-lager](https://github.com/nvkelso/natural-earth-vector/tree/master/geojson). Lokalt utdrag från `ne_10m_admin_0_countries`, `ne_10m_lakes`, `ne_10m_lakes_europe` och `ne_10m_roads`.
