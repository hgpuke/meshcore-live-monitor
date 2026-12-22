# Installera MeshCore Live Monitor Alpha 1 på FNK0104N

**Den här alfan är bygg- och pakettestad. Den har ännu inte provats på ett fysiskt kort.** Installationen raderar kortets flash, inklusive fabriksprogramvaran och dess inställningar. Spara en säkerhetskopia först om du vill kunna återställa kortet.

## 1. Förbered datorn och kontrollera kortet

Kontrollera modellnumret på kortet eller förpackningen. Paketet gäller **Freenove FNK0104N**, 3,5 tum med ST77922 och ESP32-S3. Du behöver en USB-datakabel, Python 3.10 eller nyare och ett WiFi-nät på 2,4 GHz med internetåtkomst. Ta ur eventuellt microSD-kort med displayen avstängd.

Hämta ZIP-filen och `SHA256SUMS` från prereleasen. Kontrollera ZIP-filens SHA-256 med något av kommandona nedan. Värdet ska matcha raden för ZIP-filen i `SHA256SUMS`. Packa sedan upp ZIP-filen och öppna en terminal i den uppackade katalogen.

```text
Windows    certutil -hashfile meshcore-live-monitor-v1.1.0-alpha1-fnk0104n.zip SHA256
macOS      shasum -a 256 meshcore-live-monitor-v1.1.0-alpha1-fnk0104n.zip
Linux      sha256sum meshcore-live-monitor-v1.1.0-alpha1-fnk0104n.zip
```

Installera Pythonverktygen en gång. På Windows använder du **Kommandotolken** och skriver följande.

```bat
py -m venv .venv
.venv\Scripts\activate.bat
python -m pip install -r requirements.txt
```

På macOS och Linux använder du Terminal.

```sh
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt
```

Anslut kortet via USB. Håll **BOOT** nedtryckt, tryck kort på **RESET** och släpp sedan **BOOT**. Lista serieportarna. Porten kan till exempel heta `COM5`, `/dev/cu.usbmodem1101` eller `/dev/ttyACM0`. Ersätt `PORT` med ditt portnamn i resten av guiden. Vid osäkerhet kan du jämföra listorna med och utan kortet anslutet.

```sh
python -m serial.tools.list_ports
python -m esptool --chip esp32s3 --port PORT flash-id
```

Fortsätt om kommandot identifierar en **ESP32-S3 med 16 MB flash** och kortet är märkt **FNK0104N**. Om serieporten försvinner eller ändras mellan kommandon, sätt kortet i flashläge igen och lista portarna på nytt. [Espressifs guide till flashläge](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/advanced-topics/boot-mode-selection.html)

## 2. Säkerhetskopiera fabriksprogramvaran

Sätt kortet i flashläge. Kör detta innan du raderar det om du vill kunna återställa fabriksprogramvaran och dess inställningar.

```sh
python -m esptool --chip esp32s3 --port PORT read-flash 0x0 0x1000000 fabrik-fnk0104n.bin
```

Kontrollera att säkerhetskopian är **16 777 216 byte** och förvara den privat. Den kan innehålla nätverksuppgifter och andra personliga inställningar. För att återställa samma kort, sätt det i flashläge och skriv tillbaka den fullständiga kopian med kommandot nedan. [Espressifs instruktioner för läsning och skrivning av flash](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/esptool/basic-commands.html)

```sh
python -m esptool --chip esp32s3 --port PORT write-flash 0x0 fabrik-fnk0104n.bin
```

## 3. Installera alfan

**Nästa steg raderar hela kortets flash.** Stäng andra program som använder serieporten. Sätt kortet i flashläge före varje kommando om det har startat om. Den sammanslagna avbilden innehåller firmware och alla 190 kartfiler, inklusive tätortslagret URB1.

```sh
python -m esptool --chip esp32s3 --port PORT erase-flash
python -m esptool --chip esp32s3 --port PORT write-flash 0x0 fnk0104n-first-install.bin
```

## 4. Ange ditt WiFi och starta utan SD-kort

Sätt kortet i flashläge igen och kör kommandot i den uppackade katalogen. Skriv nätverkets namn och lösenord när verktyget frågar. Lösenordet visas inte under inmatning. Verktyget överför uppgifterna lokalt via USB till en separat WiFi-partition och tar bort sin tillfälliga fil när det avslutas. Håll nätverksuppgifterna för dig själv.

```sh
python flash_s3.py --build . wifi --port PORT
```

Tryck på **RESET** utan att hålla **BOOT** nedtryckt. Låt kortet starta utan microSD. Kartan ska visas och enheten ska ansluta till WiFi och MQTT. Vid den första lyckade CoreScope-synken fylls nodregistret. Kör samma WiFi-kommando om du senare vill byta nätverk.

## 5. Rapportera testresultatet

Kryssa i det som fungerade och beskriv vad som hände för resten.

- [ ] Displayen startade och visade korrekt bild och färger i liggande format.
- [ ] Pekskärmen svarade rätt i alla fyra hörn och i mitten.
- [ ] WiFi och MQTT anslöt med microSD-kortet urtaget.
- [ ] Kartan visades och gick att panorera och zooma.
- [ ] Nodregistret fylldes på och noder syntes på kartan.
- [ ] WiFi återanslöt och sparad paket- eller chatthistorik fanns kvar efter omstart. Vänta minst 20 sekunder efter synlig trafik före omstart.
- [ ] Inga krascher, grafikfel eller andra problem under provet. Notera gärna hur länge du testade.

För att spara en serielogg börjar du med följande kommando. Tryck sedan på **RESET** utan **BOOT**, återskapa felet och avsluta loggningen med **Ctrl+]**. Öppna `serielogg.txt` i en textredigerare. Ta bort lösenord, nätverksnamn, IP- och MAC-adresser, serienummer, privata noduppgifter och chattinnehåll innan du delar ett kort utdrag. Dela aldrig flashkopian eller WiFi-uppgifterna.

```sh
python -u -m serial.tools.miniterm --raw PORT 115200 > serielogg.txt
```

Ange version, kortmodell och vad du gjorde precis innan felet när du skickar rapporten. Den exakta firmwarecommitten och flashlayouten finns i `BUILD-INFO.txt` i paketet.
