# Installera på Freenove FNK0114S

För ESP32-S3-korten FNK0104N och FNK0104S finns en [separat installationsguide](ESP32-S3.sv.md).

Du behöver en **FNK0114S**, en USB-datakabel, ett FAT32-formaterat microSD-kort
och ett WiFi-nät på 2,4 GHz med internetåtkomst. Den tidigare betan provades
på FNK0114S. Du installerar med nedladdade filer och ett
flashverktyg. ESP-IDF och programmering behövs inte.

Se [användarhandledningen](USER_GUIDE.sv.md) för kartan, chatten,
paketmonitorn, statistiken och inställningarna.

## Ladda ner och kontrollera

Hämta `meshcore-live-monitor-v1.0-beta-fnk0114s.bin`, SD-arkivet
`-sd.zip` och `SHA256SUMS` från samma GitHub-release. Jämför filernas
SHA-256 med värdena i listan. Använd exempelvis
`sha256sum -c SHA256SUMS --ignore-missing` på Linux, `shasum -a 256 FIL`
på macOS eller `Get-FileHash FIL -Algorithm SHA256` i Windows PowerShell.
Releasen innehåller också firmwarelicenser och bygginformation.

## Förbered microSD-kortet

1. Säkerhetskopiera kortet. Packa upp SD-arkivet **i roten** på ett
   FAT32-formaterat kort. Du ska ha `maps/active.txt` och
   `maps/a/library.txt`. Paketet innehåller tätortslagret URB1. Använd ett
   tomt kort eller en tom kartkatalog så att kartversionerna hålls isär.
   På en fungerande enhet kan du använda SD-underhåll för enbart kartbyte.
2. Kopiera `wifi.example.txt` till `wifi.txt` i roten. Skriv ditt
   nätverksnamn på första raden och lösenordet på andra. Använd ren text,
   UTF-8 utan BOM och utan citattecken. Kontrollera att filnamnet bara slutar
   med `.txt` en gång. Håll filen privat.
3. Sätt i kortet med displayen avstängd. Kartorna fungerar offline. Vid den
   första lyckade anslutningen hämtas och sparas noddata från CoreScope.
   Om tjänsten är otillgänglig kan nodpositioner saknas fram till nästa
   lyckade synkning. På ett befintligt kort migreras `nodes-lpi.json` till
   `nodes-lpi.mnr` och originalfilen sparas.

## Flasha med Chrome eller Edge

1. Öppna Espressifs [flashverktyg i webbläsaren](https://espressif.github.io/esptool-js/)
   i Chrome eller Edge på datorn. Anslut displayen med USB, stäng andra
   serieprogram, låt **WebUSB** vara av och välj **Connect**. Välj displayens
   serieport.
2. Välj `.bin`-filen på en rad med adress **0x0**. Välj **DIO**,
   **40 MHz** och **4 MB**. Låt **Erase all** vara av och välj **Program**.
   Den sammanslagna bilden innehåller bootloader, app och partitionstabell
   med den nya nodregisterpartitionen. Den skriver över NVS-området och
   återställer inställningar som tema och hemposition. SD-data ligger kvar.
3. Vänta tills flashningen är klar, koppla ned seriesessionen och starta om
   displayen. Kontrollera USB-kabel och seriedrivrutin om porten saknas.
   För betan återstår ett praktiskt test av första installationen via
   webbläsaren.
   På Windows går det även att välja ESP32 i Espressifs
   [Flash Download Tool](https://www.espressif.com/en/support/download/other-tools)
   med samma fil, adress och flashinställningar.

## Kalibrera och kontrollera

Tryck med pennan på de fyra kryssen. Kontrollera att markören följer pennan.
Välj **Spara** för att spara eller **Gor om** för ett nytt försök. Ett
tidigare kalibrerat kort kan redan innehålla `touch.cal`. Vid omkalibrering,
stäng av enheten och ta bort filen.

Efter uppstart finns anslutningsstatus och SD-underhåll under
**Meny → Konfiguration**. Vid en ren kartuppdatering, packa upp ZIP-filen
och välj **maps/a** som kartpaket i SD-underhållet. I serieloggen ska det
aktiva biblioteket visa `regional CRC=546d6e98`. Använd
webbgränssnittet på ditt betrodda lokala nät och lämna underhållsläget när
du är klar.

Ange release, kortmodell och steg för att återskapa felet i en felrapport.
Den interna uppstartstexten kan fortfarande visa `v0.6.2`.
Seriell diagnostik över USB använder **115200 baud**. Ta bort lösenord,
chattinnehåll och identifierande noddata innan du delar loggar.
