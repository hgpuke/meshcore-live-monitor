# Användarhandledning för MeshCore Live Monitor

För Freenove FNK0114S. Se [installationsguiden](INSTALL.sv.md) för firmware,
SD-kort, Wi-Fi och kalibrering.

## Karta och trafik

Kartan visas när enheten startar. Dra med pennan för att flytta kartan.
Tryck på **+** eller **−** för att zooma kring skärmens mitt. Husknappen går
till ditt sparade hemutsnitt eller regionöversikten. Kartan kan visas utan
internet. Livetrafik kräver att enheten når Meshat.

| På kartan | Betydelse |
| --- | --- |
| Rörlig orange punkt | En kort animation från en observerad pakethändelse |
| Heldraget orange spår | En länk som kunnat verifieras med paketiakttagelser |
| Streckat orange spår | En länk som härletts från rapporterna |
| Kortvarig neutral streckad linje | Ett återstående hopp i en direktväg enligt rapporten |

Orange spår tonar ut på tre minuter. En rapport kan synas i **Paketmonitor**
även när vägen eller nodpositionen saknas och inget spår kan ritas.

Tryck på en nodmarkör för att se namn, typ, publik nyckel och känd position.
**Nästa nod** visas om flera markörer ligger nära tryckpunkten. RSSI och SNR
gäller en rapporterad mottagning vid noden. Panelen visar mätningens ålder när
den finns. **Okänd** betyder att uppgiften saknas.

## Public Chat och paketmonitor

Öppna **Meny → Public Chat** för att läsa meddelanden som observatörerna
i LPI-flödet har rapporterat från den publika kanalen.
Använd **Äldre** och **Nyare** för att bläddra. **Senaste** återgår till de
nyaste meddelandena och följer nya inlägg. Enheten tar bara emot trafik.

I **Meny → Paketmonitor** växlar knappen **Händelser / Observationer** mellan
en post per grupperad pakethändelse och en rad per sparad observatörsrapport.
Filtrera med **Alla typer**. Tryck på en rad för att se paketets detaljer,
till exempel observatör, routing och signalvärden. **Hexdata** visar rådata och
**Tillbaka** stänger detaljen. Paket- och chatthistorik sparas på microSD.
När historiken når sin storleksgräns ersätts de äldsta posterna.

## Statistik

**Meny → Statistik** visar mottagna rapporter, observerade noder och unika
pakethändelser sedan uppstart. Diagrammen visar unika pakethändelser per fem
minuter under senaste timmen och per timme under senaste dygnet. Grå staplar
visar ofullständiga intervall. Streck betyder att data saknas. Öppna
**Typer och noder** för pakettyper och de observatörer som rapporterat mest.

## Inställningar och kartuppdatering

Under **Meny → Konfiguration** ser du status för Wi-Fi, MQTT, SD-kort, karta och
nodregister. **MQTT OK** betyder att monitorn prenumererar på trafikflödet.
Här kan du även växla **Tema**, slå på **Diagnostik** och välja
**Spara utsnitt som hem**. **Återställ hemposition** återgår till
regionöversikten.

Så byter du bara kartpaketet:

1. Packa upp den nya SD-zippen på datorn.
2. Välj **SD-underhåll och kartuppladdning** och öppna adressen som visas på
   displayen från en webbläsare på samma betrodda lokala nät.
3. Välj katalogen `maps/a` ur det uppackade paketet. Klicka på
   **Ladda upp kartpaket** och vänta på bekräftelsen.
4. Tryck **Avsluta** på displayen. Kartan läses om och MQTT återansluter.

Om kartan saknar trafik, kontrollera först om **WiFi OK** och **MQTT OK**
visas i konfigurationen. Om anslutningen fungerar kan du öppna
**Paketmonitor → Senaste** för att se om rapporter kommer in. På ett nytt
SD-kort kan nodpositioner saknas fram till den första lyckade CoreScope-synken.
