# Arkitektur

`src/core` är C++17. Den innehåller nodregister, paketavkodare, trafikmotor, Web Mercator-projektion och gränssnittet för dataströmmar. Plattformen tillhandahåller SHA-256 och Ed25519. Linux har OpenSSL, TLS-prenumeration genom libmosquitto och asynkron HTTPS-hämtning med curl.

## Noder och paketvägar

- Nodregistret använder fullständiga publika nycklar och prefix om 1–3 byte. CoreScope ger startdata. Signerade ADVERT uppdaterar metadata. Status kompletterar saknade uppgifter och grannrapporter tillför fullständiga nycklar. Saknad position och 0,0 räknas som okända. Nodcachen skrivs genom att ersätta filen med en färdig kopia.
- Pakettyp, routing, hopplängd och hash härleds från `raw`. Hashen är åtta byte av SHA-256 över typ och payload, med det särskilda längdfältet för TRACE. Vissa observatörer återger råpaketet före ett relähopp tillsammans med den rapporterade längden efter hoppet. En sådan TX-rapport kan fortfarande bidra med råpaketets väg.
- Trafikmotorn samlar observationer under 20 sekunder från första rapporten för samma hash och routingfamilj. Flood lagrar observerade grenar. Direct använder den kvarvarande vägen och ett observerat suffix som stöd för slutsatser om förbrukade hopp. TRACE-ramar räknas medan SNR-fältet undantas från vägberäkning.
- Verifierade länkar har stöd från matchande TX/RX eller från en signerad ADVERT som rapporterats utan relähopp. Härledda länkar använder identifierade, intilliggande noder i den observerade vägen. Kvarvarande Direct-hopp visas streckade. En tvetydig identitet eller saknad position lämnar en lucka.
- Gränserna är 512 noder, 24 aktiva pakethändelser, 16 observationer och 112 länkar per händelse, 48 MQTT-meddelanden i kön och 128 spår i vyn. MQTT körs i en egen tråd. Huvudtråden äger registret, trafikmotorn och all LVGL-användning.

## Karta

`map/lpi.geojson` är ett litet regionalt utdrag ur Natural Earth 1:10m. Det innehåller kust, sjöar, större vägar och utvalda ortnamn. `tools/make_map.py` triangulerar ytor och skriver LPM2. Formatet använder ett Web Mercator-rutnät med 2²⁰ enheter per världskant. Filen innehåller kartans origo, omfattning och separata lager av trianglar, linjer och namn. Punkterna lagras som 16-bitars lokala koordinater. Standardkartan tar cirka 11 KiB. LVGL ritar kartan och animationslagret med en partiell RGB565-buffert.

## Referenser

Implementationen använder formatreglerna från MeshCore och kontrolläser ADVERT mot meshcore-decoder. CoreScopes råvägar, unika prefix och tidsgruppering ligger till grund för samma principer i prototypen. Här lämnas prefixkollisioner öppna. CoreScope kan därutöver använda tidigare observerade grannrelationer som stöd. C++-koden är skriven för prototypen.

- [MeshCore Packet](https://github.com/meshcore-dev/MeshCore/blob/main/src/Packet.cpp), [routing i Mesh.cpp](https://github.com/meshcore-dev/MeshCore/blob/main/src/Mesh.cpp) och [ADVERT-hjälpare](https://github.com/meshcore-dev/MeshCore/blob/main/src/helpers/AdvertDataHelpers.cpp)
- [CoreScope hopplösning](https://github.com/Kpa-clawbot/CoreScope/blob/f4843ca2684bb8d4efda3d08a9183c446cbe1d14/cmd/ingestor/path_resolver.go) och [gruppering av observerade paket](https://github.com/Kpa-clawbot/CoreScope/blob/f4843ca2684bb8d4efda3d08a9183c446cbe1d14/docs/archive/DEDUP-DESIGN.md)
- [meshcore-decoder ADVERT](https://github.com/michaelhart/meshcore-decoder/blob/main/src/decoder/payload-decoders/advert.ts)
- [Natural Earth](https://www.naturalearthdata.com/about/terms-of-use/) och dess [GeoJSON-lager](https://github.com/nvkelso/natural-earth-vector/tree/master/geojson). Lokalt utdrag från `ne_10m_admin_0_countries`, `ne_10m_lakes`, `ne_10m_lakes_europe` och `ne_10m_roads`.
