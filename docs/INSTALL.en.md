# Install on a Freenove FNK0114S

For the ESP32-S3 FNK0104N and FNK0104S, see the [S3 installation guide (Swedish)](ESP32-S3.sv.md).

You need the **FNK0114S**, a USB data cable, a FAT32 microSD card and internet
access on a 2.4 GHz Wi-Fi network. The previous beta was tested on this board.
You can install it with downloaded files and a flash tool. No ESP-IDF or
programming is required.

See the [user guide](USER_GUIDE.en.md) for the map, chat, packet monitor,
statistics and settings.

## Download and verify

Get `meshcore-live-monitor-v1.0-beta-fnk0114s.bin`, the `-sd.zip` archive
and `SHA256SUMS` from the same GitHub release. Compare each download's SHA-256
with the listed value. You can use `sha256sum -c SHA256SUMS --ignore-missing`
on Linux, `shasum -a 256 FILE` on macOS, or
`Get-FileHash FILE -Algorithm SHA256` in Windows PowerShell. The release also
contains the firmware license notices and build information.

## Prepare the microSD card

1. Back up the card. Extract the SD ZIP **to the root** of a FAT32 card.
   It should contain `maps/active.txt` and `maps/a/library.txt`. The package
   includes settlement shading (URB1). A fresh card or empty map directory
   avoids mixing map versions. On a working monitor, use SD maintenance for
   a map-only upgrade.
2. Copy `wifi.example.txt` to `wifi.txt` at the root. Enter your own network
   name on the first line and password on the second line. Use a plain text
   editor, UTF-8 without a BOM and no surrounding quotes. Check that the name
   ends in `.txt` only once. Keep this file private.
3. Insert the card with the display powered off. The maps work offline.
   On first successful connection, firmware downloads and saves node data
   from CoreScope. If the service is unreachable, node positions may be
   missing until a later sync. On an existing card the firmware migrates
   `nodes-lpi.json` to `nodes-lpi.mnr` and keeps the original file.

## Flash with Chrome or Edge

1. Open Espressif's [browser flash tool](https://espressif.github.io/esptool-js/)
   in desktop Chrome or Edge. Connect the display by USB, close other serial
   programs, keep **WebUSB** off, and click **Connect**. Select the display's
   serial port.
2. Choose the `.bin` on one row with flash address **0x0**. Set mode **DIO**,
   frequency **40 MHz** and size **4 MB**. Leave **Erase all** off and click
   **Program**. The combined first-install image includes the bootloader,
   the app and the partition table with the new node-registry partition. It
   overwrites the NVS area,
   which resets settings such as theme and saved home position. Your microSD
   data is separate.
3. Wait for programming to finish, disconnect the serial session and restart
   the display. If the port is missing, check the USB cable and serial driver.
   For the beta, the browser installation path is still awaiting a physical
   first-install test.
   On Windows you can also use Espressif's [Flash Download Tool](https://www.espressif.com/en/support/download/other-tools)
   in ESP32 mode with the same file, address and flash settings.

## Calibrate and check

Tap each of the four crosses with the stylus. Check that the verification
marker follows your taps and choose **Spara** to save or **Gor om** to retry.
A previously calibrated card can already contain `touch.cal`. To
recalibrate, power off and remove that file from the card.

After startup, **Meny → Konfiguration** shows connection status and provides
SD maintenance. For a map-only update, extract the new archive and select
its **maps/a** folder as the map package in SD maintenance. When using the
serial log, check that the active library reports `regional CRC=546d6e98`. Keep the
web interface on your trusted local network and close maintenance when done.

If reporting a problem, include the release identifier, board model and
reproduction steps. The firmware may still print `v0.6.2` at startup because
the internal banner is carried over from development. USB serial diagnostics use **115200 baud**.
Remove credentials, chat text and identifying node data before sharing logs.
