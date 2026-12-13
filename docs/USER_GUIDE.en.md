# MeshCore Live Monitor user guide

For the Freenove FNK0114S. See the [installation guide](INSTALL.en.md) for
firmware, microSD setup, Wi-Fi and calibration. The labels below match the
Swedish interface on the display.

## Map and traffic

The monitor opens on the map. Drag with the stylus to pan and tap **+** or
**−** to zoom around the screen centre. The house button returns to your
saved home view or the regional overview. The map works offline. Live traffic
requires a connection to Meshat.

| On the map | Meaning |
| --- | --- |
| Moving orange dot | A short animation for observed packet traffic |
| Solid orange trace | A link verified by packet observations |
| Dashed orange trace | A link inferred from packet reports |
| Brief neutral dashed line | A remaining hop in a direct route reported by an observer |

Orange traces fade over three minutes. A packet report can appear in
**Paketmonitor** when the route or node position is unknown and a trace cannot
be drawn.

Tap a node marker to see its name, type, public key and known location.
**Nästa nod** (Next node) appears when several markers are close to the tap.
RSSI and SNR describe a reported reception at that node. The panel shows the
measurement's age when available. **Okänd** means the information is unknown.

## Public Chat and packet monitor

Open **Meny → Public Chat** to read public-channel messages reported by
observers on the LPI feed. Use **Äldre** (Older) and **Nyare** (Newer) to
browse. **Senaste** (Latest) jumps to the latest messages and follows new
ones. The monitor receives traffic passively.

In **Meny → Paketmonitor**, toggle **Händelser / Observationer** to see either
one row per grouped packet event or one row per stored observer report.
Filter the list with **Alla typer** (All types). Tap a row for details such as
the observer, routing and signal measurements. **Hexdata** shows the raw
packet, and **Tillbaka** goes back. Packet and chat history are stored on
microSD. The oldest history is replaced when storage reaches its configured
limit.

## Statistics

**Meny → Statistik** shows reports received, nodes observed and unique packet
events since startup. Charts count unique packet events in five-minute buckets
over the last hour and hourly buckets over the last day. Grey bars indicate
incomplete intervals. Dashes indicate missing data. Select **Typer och noder**
(Types and nodes) for packet types and the most active observers.

## Settings and map updates

**Meny → Konfiguration** shows Wi-Fi, MQTT, card, map and node registry status.
**MQTT OK** means the monitor is subscribed to the traffic feed. This screen
also lets you change **Tema** (Theme), turn on **Diagnostik** (Diagnostics)
and select **Spara utsnitt som hem** (Save view as home). Use **Återställ
hemposition** to restore the regional overview as home.

To update the map package:

1. Extract the new SD ZIP on your computer.
2. Select **SD-underhåll och kartuppladdning**. Open the address displayed on
   the monitor in a browser on the same trusted local network.
3. Choose the extracted `maps/a` folder, click **Ladda upp kartpaket** (Upload
   map package) and wait for confirmation.
4. Tap **Avsluta** (Exit) on the display. The monitor reloads the maps and
   reconnects to MQTT.

If the map shows no traffic, check for **WiFi OK** and **MQTT OK** in the
settings. If connected, use **Paketmonitor → Senaste** to see if reports are
arriving. On a fresh SD card, node positions may be missing until the first
successful CoreScope sync.
