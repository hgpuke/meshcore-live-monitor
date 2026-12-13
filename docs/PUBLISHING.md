# Lokal arbetsinstruktion för v1.0-beta

Betakandidatens produktionskod kommer från `8bc4c0f`. Använd en ren
källexport med en initial commit för GitHub. Behåll hela den lokala
utvecklingshistoriken i `.git-local` och en privat Git-bundle. Exkludera
trafikinspelningar, loggar, Wi-Fi-inställningar, privata nodregister och
lokala statusfiler från exporten och distributionsfilerna.

## Bygg och verifiera utkastet

- Bygg firmware och Linux från en ren klon av källexporten enligt README.
  Bygg firmware i en separat katalog med sökvägsmappning enligt README.
- Använd URB1-biblioteket med regional CRC `546d6e98`. Den interna mappen
  `sdcard/ostergotland` innehåller det tidigare kartpaketet. Lägg det
  kontrollerade URB1-biblioteket på den sökvägen i källexporten, eller
  ange `--map-library` uttryckligen vid paketering i den interna arbetskatalogen.
- Paketverktyget kontrollerar flashadresser, partitionstabell, manifest,
  kartstorlekar och CRC. Bekräfta att `BUILD-INFO.txt` anger rätt
  källrevision och regional CRC. Kontrollera alla tillgångar mot
  `SHA256SUMS`. Vid första installationen används bilden vid `0x0`.
- Utkastet i det privata repositoryt ska innehålla firmware, SD-zip,
  licensarkiv, bygginformation och kontrollsummor.

## Före offentlig publicering

- Invänta projektägarens uttryckliga godkännande. Avsluta långtidstestet
  av aktuell firmware och provinstallera det sammanslagna paketet på
  FNK0114S. Kontrollera start, kalibrering, aktivt kartbibliotek,
  första CoreScope-synk och MQTT-anslutning.
- Projektägaren har godkänt MIT och den befintliga copyrighttexten.
  Inkludera tredjepartsnotiser, maskinläsbara LPM2-kartor under ODbL 1.0
  samt OSM- och SCB-attribution.
- [Meshat dokumenterar den allmänna MQTT-brokern](https://meshat.se/mqtt/server-info/).
  Stäm av betatrafik och villkoren för det automatiska
  [CoreScope-API:t](https://meshcore.meshat.se/) före bred distribution.
  SD-paketet innehåller inga förladdade noduppgifter.
- För bilder som projektägaren vill lägga till, behåll kartattribueringen
  och rensa platsmetadata, identifierande noddata och privat innehåll.
