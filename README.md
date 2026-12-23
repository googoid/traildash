# TrailDash — off-road dash display for the Waveshare ESP32-S3-Touch-LCD-2.8C

**A round 480×480 dash display for trucks and 4x4s: inclinometer with tilting vehicle silhouettes,
cluster-style speedometer with gear indicator, engine gauges and fuel use — on a Waveshare ESP32-S3 round LCD board,
with a wireless tilt sensor and a companion iPhone app.** Built for a 2005 Toyota 4Runner (with an
insert for its speedometer pod), but the inclinometer and GPS speed work in any vehicle, and the
OBD screens with CAN-bus OBD-II cars through an SN65HVD230 CAN transceiver wired to the OBD port.

![TrailDash screens: speed with gear, roll/pitch inclinometer, engine gauges, speedometer check, power station, air bag pressure](docs/hero.png)

## Features

- **Inclinometer** — roll and pitch with tilting vehicle silhouettes, amber/red warning zones,
  buzzer alarm and peak-angle memory. A gyro + accelerometer filter keeps it steady over bumps
  and quick when the truck really tilts.
- **Wireless tilt sensor** — a XIAO ESP32-C6 + MPU-6050 bolted somewhere solid streams raw IMU
  data over BLE, so the display can sit anywhere, at any angle.
- **Speedometer** — car speed read straight from the OBD port's CAN bus, or GPS speed from the iPhone app;
  rev needle, two trip meters, max speed.
- **Gear indicator** — R / N / 1–5 and hold positions D4 / D3 / D2 / DL, decoded from Toyota's
  undocumented mode-21 data blocks (documented below, under GPS speed).
- **Engine screen** — rpm, coolant, battery voltage, instant and average fuel use from the MAF sensor.
- **Fault codes** — the engine computer's stored and pending codes (P0171 ...) and the check engine
  lamp's state; the menu's CLEAR CODES clears them.
- **Speed check** — compares the car's speed to GPS and tells you the speedometer / tyre-size
  correction to enter.
- **Power station** — charge level, charging and output power and time to full / empty of an
  EcoFlow Delta 2, read directly over Bluetooth (no cloud, works without internet).
- **Air bag pressure** — left and right helper spring bags (Air Lift and similar), measured by a second
  XIAO ESP32-C6 with two pressure sensors, over BLE.
- **Drive logs and settings on microSD**; settings also editable live from the iPhone app.
- **Smooth UI** — custom antialiased vector renderer, DMA-composited frames; a PC
  preview tool renders every screen without hardware.
- **3D-printable enclosure** and a snap-in insert for the 4Runner's speedometer opening (CadQuery,
  STEP + STL included).

## Hardware

| Part | Notes |
|---|---|
| [Waveshare ESP32-S3-Touch-LCD-2.8C](https://www.waveshare.com/esp32-s3-touch-lcd-2.8c.htm) | the display: round 2.8" 480×480 IPS, touch, PSRAM, microSD slot |
| Seeed Studio XIAO ESP32-C6 + MPU-6050 or MPU-6500 (GY-521 board) | remote tilt sensor, 4 wires |
| SN65HVD230 CAN transceiver board + OBD-II male plug/cable, 1 kΩ and 10 kΩ resistor | optional: car speed, rpm, gear, engine data ([wiring](docs/obd-wiring.md)) |
| EcoFlow Delta 2 | optional: power screen |
| Seeed Studio XIAO ESP32-C6 + two 0–100 psi, 0.5–4.5 V pressure sensors | optional: air bag screen ([wiring](docs/air-pressure.md)) |
| iPhone | optional: GPS speed, live settings (`ios/`, SwiftUI) |
| microSD card (FAT32) | optional: settings, trips, drive logs |
| 3D printer, PETG or ASA (and TPU for the seals of the air pressure box) | optional: `enclosure/` |

## Quick start

1. Install [PlatformIO](https://platformio.org/) and flash the display:
   `pio run -t upload`
2. Wire the MPU-6050 to the XIAO (see [Remote IMU](#remote-imu-remote--the-tilt-sensor)) and flash it:
   `cd remote && pio run -t upload`
3. Mount the sensor rigidly and park on flat ground. Tap through to the **inclinometer**
   (ROLL / PITCH), wait for live angles, then hold the screen until the menu opens, **hold SET LEVEL until it has filled** and keep still until
   **LEVEL SET**.
4. Optional: build the iPhone app (`ios/`), wire the CAN transceiver to the OBD port, insert a microSD card.

The default **CAN LISTEN** mode never sends anything to the car. On the 2005 4Runner it
reads speed, rpm, lever and gear from the car's own frames; other engine data needs `can_listen = 0`, and on other
cars the speed comes from the phone's GPS. `can_log = 1` also records the bus traffic to `can.txt` while listening.
The CAN diagnostics that transmit more than the display needs (serial `k` loopback self-test, `obd_probe`)
are only in the bench firmware: `pio run -e bench -t upload`.
See [OBD wiring](docs/obd-wiring.md) for transceiver requirements and configuration.

To see the UI without any hardware: `tools/preview/build.sh` renders every screen to `preview/*.png`.

## Use

| Action | Effect |
|---|---|
| Tap the right / left half | Next / previous screen: speed → engine → inclinometer → peaks → speed check → power → air bags → fault codes. The screen shown is remembered across power-ups (SD card). |
| Hold (½ s) | Opens the **menu**: the screen's own actions, then the ones every screen has |
| In the menu: hold a button 1.3 s | The button fills while held, then its action runs. Let go early or slide off and nothing happens. |
| In the menu: tap a switch (power screen) | Turns that output on or off; the menu stays open |
| In the menu: tap beside the buttons | Closes it (it also closes after 10 s left alone) |

| Menu button | On | Effect |
|---|---|---|
| SET LEVEL | inclinometer, peaks | **Set level** — park on flat ground first. Without an SD card the screen blinks briefly while saving. |
| RESET PEAKS | inclinometer, peaks | Reset peak angles |
| RESET TRIP A | speed | Reset max speed and trip A |
| RESET TRIP B | engine | Reset trip B and average fuel use |
| RESET AVERAGE | speed check | Restart the car-vs-GPS average |
| REFRESH | fault codes | Read the fault codes again |
| AC, USB, 12 V (switches) | power | Turn the EcoFlow's outputs on and off with a **tap**, no holding |
| CLEAR CODES | fault codes | **Clear the car's fault codes** (standing still, ignition on) |
| PAIRING (red) | every screen | Open Bluetooth **pairing** for a minute (see [Pairing](#pairing)) |
| RESTART (amber) | every screen | Restart TrailDash (trips are saved first) |

Mount the display wherever you like; the angles come from the remote IMU (below). Mount that
rigidly, then **set level once** on flat ground with it connected. If sensor data stops
during leveling or the measurement times out, the previous reference stays in use.
Wait for live angles and start Set Level again on flat ground. The same holds when the
car moves during the measurement (**LEVEL: KEEP STILL**) and when the configured forward
axis of the sensor points up or down (**CHECK FORWARD AXIS**: choose another one in the
app or with `remote_forward`).

## Pairing

The Bluetooth link is not encrypted and its IDs are public (they are in this repository). Out of the
box TrailDash therefore takes settings, resets and sensor data from any device in range. Pair once to
close that:

1. With the tilt sensor and the air pressure board powered and connected, hold the screen until the
   menu opens, then hold **PAIRING** until it has filled. The display shows **PAIRING OPEN 60 S**.
2. Within that minute, tap *TrailDash Link → TrailDash tab → Phone Link → Pair This Phone*.

The display confirms with **PHONE PAIRED**, **TILT SENSOR PAIRED** and **AIR SENSOR PAIRED**. From then on

- a phone has to prove on every connection that it holds the key from step 2; others get no settings,
  and their GPS packets, commands and changes are ignored. Pairing another phone replaces the first.
- sensor data is only taken from the two boards that were sending during pairing (by Bluetooth
  address); other senders are disconnected. After replacing a board, pair again with the old one off.

The pairing is stored on the SD card (`/incl/link_a.txt`, `link_b.txt`); without a card it lasts until
power-off. To start over, delete those two files or send `W` over USB serial (`w` opens the pairing
minute, like the gesture). The key crosses the air once, during step 2; later connections only send a
proof of it (HMAC-SHA256 over a fresh random value). This keeps strangers out; it does not hide what is
sent, and someone recording the radio during step 2 could copy the key. Details: `src/pairing.h`.

## GPS speed — iPhone app (`ios/`)

Open `ios/TrailDashLink.xcodeproj` in Xcode and set your team + bundle ID: copy them into `ios/Local.xcconfig` (gitignored, see `ios/Config.xcconfig`) or pick them under *Signing & Capabilities*.
Then run it on the iPhone and allow Location and Bluetooth.

- The app finds TrailDash (advertising as `TrailDash`), remembers it, and from then on
  iOS reconnects automatically whenever the car powers up — also with the phone locked.
- It sends speed + course about once per second; the device shows `--` after 3 s without data.
- Max speed and the two trips (A and B) are computed on the device and kept on the SD card (without
  a card they reset at power-up). They count only the car's own (OBD) speed, with the speed
  correction: distance is speed × time, so nothing is counted without OBD — GPS speed
  is still shown then, but not added to the trips. Trip A resets with max speed (menu on the speed
  screen), trip B with the average fuel use (menu on the engine screen), so B can run long-term.
- With the CAN transceiver on the OBD port, speed comes from the car instead (status shows **OBD**);
  see `src/obd.cpp` and [OBD wiring](docs/obd-wiring.md).
- The **speed screen**, top to bottom: a speed band around the edge (0–200 km/h) with a notch at
  the max speed; two status lines; the speed; the lever row; a box with trip A, trip B and the
  average fuel use since trip B was reset.
  The status lines are the two speed sources, each by itself. First the car's bus: **OBD** with a
  green dot while the car's speed is shown, otherwise in amber why it isn't (OBD NO ANSWER, CAN BUS
  ERROR, CAN LISTEN, ... see [Troubleshooting](#troubleshooting)). Then the phone: **GPS**,
  **NO GPS FIX** or **NO PHONE**. The car's speed is used whenever it is there, so with it a
  missing phone is shown in grey, not as a fault; without it the GPS speed is shown and a missing
  phone or fix is amber.
  The lever row shows **N** in P or N (the car doesn't tell them apart), **R** in reverse and the current
  gear (1–5) in D. A gear hold position lights orange as **D4**, **D3**, **D2** or **DL**. It comes from the engine ECU's Toyota data blocks, found by probing a 2005 4Runner:
  `21DA` byte A = gear, `21E6` byte A bit 0x10 = P/N (0x04 = brake pedal), `21D9` bytes C, D = lever
  (R `04 00`, D `00 04`, 4 `00 06`, 3 `00 01`, 2 `02 00`, L `03 00`).
  On other cars it shows `-`.
- The **engine screen** (OBD only) shows a rev gauge (red zone: `redline` in config.txt), coolant
  (blue = cold, amber from 105 °C, red from 110 °C), voltage (PID 0x42, if the car has it), fuel use now (L/100 km, or L/h
  when standing) and the average since trip B was reset, plus intake temperature and engine load.
  Fuel use is calculated from the mass airflow sensor (air ÷ air/fuel ratio): right at cruise, low
  under full throttle. Set the fuel in the app (*TrailDash → Advanced → Fuel Use*) or `fuel` in
  config.txt: `lpg` (default: air ÷ 15.5, 530 g/L) or `petrol` (air ÷ 14.7, 745 g/L). An LPG car's
  minutes on petrol while warming up then read a little high.
- The **fault code** screen (OBD only) shows whether the check engine lamp is on, the **stored**
  codes (confirmed faults, what lights the lamp) and the **pending** ones (seen once, not confirmed
  yet), up to six of each. They are read from the engine computer when this screen comes up, and again
  only with **REFRESH** in its menu — never in the background; changes are logged to `obd.txt`.
  **CLEAR CODES** in the menu clears them (OBD mode 04) — only with the car standing, and only when there is
  something to clear. Clearing also erases the freeze frame and resets the readiness monitors
  and the fuel trims the engine has learned, so read the codes first; a fault that is still there
  comes back. Some cars refuse with the engine running ("CODES NOT CLEARED"): ignition on, engine
  off. Codes of other computers (ABS, airbags) are not OBD-II and are neither shown nor cleared.
- The **speed check** screen shows the car's (OBD) and the phone's GPS speed side by side, the
  difference now, and the average difference over the distance driven with both above 20 km/h
  (GPS lags about a second, which averages out). That is the speedometer / tyre-size error.
  It also shows the **speed correction** that would cancel it ("SET SPEED CORRECTION +8.7 %"):
  enter that in the app (*TrailDash → Calibration → Car Speed*, or `speed_correction` in config.txt). The
  car's speed is then multiplied by 1 + correction / 100 everywhere: speed screen, trip, max, fuel
  use, and the car side of the speed check (its label shows the correction in use).
- GPS runs only while TrailDash is connected. Set Location to **Always** so GPS can start
  when the device connects while the phone is locked.
- iOS doesn't reopen a swiped-away app for Bluetooth. The in-app option *Restart After Swipe-away* (*TrailDash → Phone Link*)
  covers that with low-power location monitoring (the location arrow then stays on).
- With a free Apple ID the app must be re-installed from Xcode every 7 days.

### The TrailDash tab: status and device settings

The app has three tabs: **Fuel**, **Service** and **TrailDash**. The TrailDash tab starts with a
status card: connected or searching, the speed and heading being sent, and, when something is in
the way (Bluetooth off, Location not set to Always, TrailDash paired with another phone), that one
problem with the button that fixes it. Below it are the brightness slider (the screen follows it)
and five pages; with TrailDash connected each row shows its current values:

- **Display & Warnings**: brightness, warning/danger angles, alarm sound, rev gauge red zone.
- **Trips**: the odometer, and **Reset trip** (A + max speed), **Reset trip B** (+ average fuel)
  and **Reset peaks**; each asks first.
- **Calibration**: **Set level**, car speed correction, air bag sensors, remote IMU forward axis.
- **Phone Link**: send speed on/off (off stops only the GPS speed and heading; the app stays
  connected), restart after swipe-away, the Location permission, pairing,
  connection details and *Forget Device*. This page also works without TrailDash connected.
- **Advanced**: fuel (LPG / petrol), drive log on/off + interval, OBD probe (bench firmware only), Bluetooth OBD adapter
  (on/off + name), the [SD card's files](#sd-card-files-from-the-phone), firmware revision and
  [update](#firmware-update-from-the-phone).

The device pages change the `config.txt` settings live.
**Odometer**: TrailDash counts a total km that is never reset (from the car's corrected speed, kept in
the state file); it starts at 0 and the car's own odometer isn't used. *Trips → Correct Odometer*
sets it, e.g. to add a drive TrailDash missed. The
app remembers the last value it read, for logging fill-ups with the ignition off. Drives without
TrailDash running aren't counted.
Changes apply at once and are written to `config.txt` a second after the last one (without an SD
card they last until power-off).
Only the OBD probe and the Bluetooth OBD adapter need a restart; a new forward axis needs *Set level* again.
Debug builds started with the launch argument `-demoDevice` show the app with a pretend, connected
device; `-deviceTab` opens this tab and `-page display|trips|calibration|phone|advanced` one of its pages.

Protocol (service/characteristic UUIDs, 10-byte packet, settings text, action bytes) is documented in `src/ble.h`.

### Fuel and Service tabs (car log)

The **Fuel** tab logs LPG fill-ups: tap **Fill-up**, type the litres and the total paid (AMD); the
km are filled in from TrailDash's odometer (the display sends it as it moves, also with location denied; older firmware is asked every minute, so it is current at
the pump with the ignition off) and can be corrected. It shows the long-term consumption (all litres
after the first fill-up ÷ km from the first to the last one; the pumps don't stop at the same level
every time, so single fill-ups mean little), gas cost per km, this month's spend and the average price.
A new fill-up records where the phone is (one GPS fix while the form is open) and names the gas
station: the name given to an earlier fill-up within 150 m, else the nearest gas station Apple Maps
knows within 300 m (the menu next to the name lists the others); type it once where Maps knows
none, and the next fill-up there gets it.

**LPG Empty** logs that the gas ran out: one tap saves the time and TrailDash's odometer. The tab then
shows since when, with **Undo** (tap the line to correct the time or the km), until the next fill-up.
The km from there to that fill-up were driven on petrol, so the L/100 km and the gas cost per km leave
them out.

**Cost** logs anything else (service, LPG system, repair, parts, insurance, wash, other) with an
optional km. **All Costs** shows this year's total, the running cost per km (gas burnt plus every
other cost since the first fill-up, over the km logged) and a six-month chart by category. **Recent**
lists the last three entries; *See All* opens the **History**: fill-ups, empty tanks and costs in one timeline,
month by month with each month's total, filtered to all, fill-ups or costs. Its share button exports
the whole log as one CSV (fill-ups, empty tanks and costs in the same columns: date, type, km, litres, AMD, AMD/L,
category, station, coordinates, note), for Numbers or Google Sheets.

The **Service** tab holds the reminders: they repeat every so many km and/or months, whichever comes
first (presets for the usual items, intervals to check against the car's and the LPG installer's).
Those due within 500 km or two weeks, or overdue, are listed first under *Needs Attention* with a
**Done** button, and badge the tab; every reminder has a bar showing how far through its interval it
is. Date reminders are local notifications two weeks ahead and on the day; km reminders fire when
TrailDash's odometer, read during a drive, comes within 500 km of the due km — the app runs in the
background then, so the phone can stay locked. *Done* (also a swipe right, or *Mark Done…* in the
reminder) restarts the interval and, with a cost, adds it to the costs.

The log is stored with SwiftData and synced through the user's private iCloud database (container
`iCloud.<bundle ID>`, registered by automatic signing). Debug launch arguments: `-fuelTab`,
`-serviceTab`, `-history`, `-fillUpForm`, `-costForm`, `-serviceForm` (with `-demoDevice`: sample data).

## EcoFlow Delta 2 — power screen

The power screen shows a Delta 2's charge level (ring and %), the power going in (green while
charging) and out, the time to full or empty as the unit estimates it, where the charge comes from
(AC, or the XT60 input: car charger / solar) and the charge limit set in the EcoFlow app (tick on the ring).
All read directly over Bluetooth (`src/ecoflow.cpp`), no cloud.

- **Charge level** needs no setup: the Delta 2 (serial `R331…` / `R335…`) puts it in its Bluetooth
  advertisement, so it shows without connecting (*LEVEL ONLY*).
- **Power and times** need a connection. Current Delta 2 firmware encrypts it (encryption type 7):
  TrailDash then does the EcoFlow handshake and logs in with the **user ID of the EcoFlow account**
  the unit is registered to. Put it in `config.txt` as `ecoflow_user = 1234567890123456789`, or send
  `u1234567890123456789` over serial. Without it TrailDash never connects.
  To find the ID, log in to EcoFlow's API with your account (run it yourself; EU accounts may need
  `api-e.ecoflow.com`):
  ```sh
  curl -s https://api.ecoflow.com/auth/login -H 'Content-Type: application/json' \
    -d '{"email":"YOU@EXAMPLE.COM","password":"'"$(printf %s 'YOUR-PASSWORD' | base64)"'","scene":"IOT_APP","userType":"ECOFLOW","appVersion":"1.0.0","oauth":{"bundleId":"com.ef.EcoFlow"}}' \
    | grep -o '"userId":"[0-9]*"'
  ```
- **Outputs**: the screen's menu has switches for AC, USB and 12 V (the car socket). A tap is enough. A
  switch is lit while the unit reports that output on and shows *...* until the unit confirms the change;
  if it hasn't within 8 s the switch goes back to the real state. They need the connection above (`--` without it).
- The Delta 2 takes **one Bluetooth connection**: while TrailDash is connected the EcoFlow app
  can't reach it over Bluetooth (Wi-Fi still works), and while the app is connected the unit
  doesn't advertise at all (*LOOKING FOR DELTA 2*). After a refused login TrailDash leaves it
  alone for 10 minutes.
- Protocol: frames and fields in `src/ecoflow_proto.h`, from the community reverse engineering
  ([ha-ef-ble](https://github.com/rabits/ha-ef-ble),
  [ecoflow-api-py](https://github.com/anton-ptashnik/ecoflow-api-py),
  [ecoflow-bt-reverse-engineering](https://github.com/nielsole/ecoflow-bt-reverse-engineering)).
  The handshake's key table (`src/ecoflow_keydata.h`) comes from ha-ef-ble (Apache 2.0,
  `licenses/ha-ef-ble-LICENSE`); the secp160r1 key exchange uses micro-ecc (BSD, vendored in
  `lib/ef_uecc` with renamed symbols, as NimBLE has its own copy).
- Diagnostics: `/incl/ecoflow.txt` (and serial) logs the advertisement, GATT services, handshake
  steps and the first raw bytes; serial `e` prints the current values and raw heartbeats.
- Host test of the frame code against frames captured from a real unit: `tools/test/run.sh`.

## Remote IMU (`remote/`) — the tilt sensor

Pitch and roll come from a separate sensor — Seeed **XIAO ESP32-C6** + **MPU-6050/6500** (GY-521
style board) — mounted somewhere solid in the car (e.g. bolted to the floor/tunnel), streaming to the
display over Bluetooth LE. The display's own IMU is not used, so the display can sit anywhere.

Wiring: XIAO `3V3`→VCC, `GND`→GND, `D4` (GPIO22)→SDA, `D5` (GPIO23)→SCL.

```sh
cd remote && pio run -t upload
```

- Mount it with the board's **X arrow pointing forward** (or set `remote_forward` in `config.txt`,
  e.g. `-y`), any tilt is fine. Power it up with the car standing still: it measures its gyro bias in the
  first 2 s (and remembers it for power-ups while driving).
- It finds TrailDash on its own (LED: fast blink = searching, short flash every 3 s = connected).
- Without data for 0.5 s the gauge shows **NO SENSOR** (no angles, no alarm, peaks paused); when the
  sensor is back the filter re-seeds from it in ~0.1 s.
- Raw samples (250 Hz, sent 10 per packet) go through the tilt filter on the display.
  Protocol: `shared/imu_link.h`. Serial `i` on the display prints link statistics: samples lost,
  packets that came late and the longest wait.
- The sensor's settings are read back at start-up. If it stops answering, or comes back from a
  brown-out asleep, the remote sets it up again within 100 ms (`shared/imu_health.h`); its serial
  status counts read errors, set-ups and late samples.
- **Recording for tuning**: `imu_log = 1` in config.txt (then restart) writes everything the tilt
  filter is fed to `/incl/imu.bin` (samples, speed readings, Set Level, about 12 MB an hour).
  `tools/replay/build.sh` builds a PC tool that runs the firmware's own filter over it:
  `.pio/test/imu_replay imu.bin > angles.csv`. Change `TILT_*` in `src/config.h`, build again and
  compare. Format: `src/imu_log.h`.
- The same script builds `can_replay`, which runs the firmware's decoding of the car's own frames
  over a bus capture: `.pio/test/can_replay can.txt > values.csv` (speed, rpm, lever, gear, and
  a summary with the distance).

## Air bag pressure (`air/`)

The air bag screen shows the pressure in the left and right air bags: red outside the limits
(`air_low` / `air_high` in `config.txt`, 5 and 35 psi by default), amber within 3 psi of them.
A second XIAO ESP32-C6 reads two pressure sensors and sends them over Bluetooth LE.
Wiring, flashing, calibration and the printable outdoor box: [docs/air-pressure.md](docs/air-pressure.md).

## OBD wiring

The display talks to the car's engine computer itself, through the ESP32-S3's built-in CAN
controller and an SN65HVD230 transceiver board on the 4-pin UART header. Wiring, the swapped
pins, listen-only mode, status messages and the Toyota gear decoding:
[docs/obd-wiring.md](docs/obd-wiring.md). Without a working transceiver, a Bluetooth ELM327 adapter in
the OBD port can stand in (`obd_elm = 1`, same document).

## Firmware update from the phone

After one USB flash of a firmware that has it, the display can be updated from the app:
*TrailDash → Advanced → Check for Update* asks your server what it has (only when you tap it),
*Install* downloads the image and sends it over Bluetooth. The app shows a progress bar, the display a
progress ring. A transfer takes a few minutes; stay near the car with the ignition on.

1. The display collects the image in PSRAM and checks its SHA-256.
2. It writes the image to the SD card (`/incl/update.bin`, then `update.txt`) and restarts.
3. At start-up, before anything is shown, it copies the image from the card to the spare app partition
   (flash can't be written while the panel runs), checks it again and restarts into it. The screen is dark
   for about half a minute in all.
4. The new firmware runs on trial: if it resets within its first 15 s of showing frames, the bootloader
   starts the previous firmware again. The screen blinks once when the trial is over.

Updates need the SD card, are taken only from the [paired](#pairing) phone (an unpaired display takes
settings from anyone nearby, but not firmware) and are refused above 3 km/h. If anything fails, the
old firmware keeps running and the app says why. A USB flash (`pio run -t upload`) always works too.

**Server**: any HTTPS host that serves a directory as `https://<host>/traildash/display/`. Put its host
name in `ios/Local.xcconfig` (gitignored, so it stays out of this repo):

```
FIRMWARE_HOST = firmware.example.com
```

`tools/publish_firmware.sh ["what changed"]` builds the firmware and uploads `traildash-<revision>.bin`
and `manifest.json` (version, size, SHA-256, file, date, notes) to `/var/www/traildash/display/` on that
host over ssh (`root@<host>`, or `$TRAILDASH_FW_SSH`), keeping the last five images. It refuses
uncommitted changes, because the version is the git revision. The app offers the server's image
whenever its version differs from what the display runs.

Protocol: `src/ota.h`. Host test: `tools/test/ota_test.cpp`.

## SD card files from the phone

*TrailDash → Advanced → Files* browses the display's SD card over Bluetooth, no card reader needed.
Tap a file to download it: it opens in Quick Look, and *Share* saves it to Files, AirDrops it and so on.
**+** uploads a file from the phone into the open folder (a file of the same name is replaced, after a
question), or makes a folder. Swipe left to delete a file or a folder, or tap *Select* to pick several and delete
them at once; a folder goes with everything in it (firmware before this asks for an empty one). Pull down to read
the folder again.

Only the [paired](#pairing) phone can use it. A transfer runs at Bluetooth LE speed: fine for drive logs and text files,
slow for a 30 MB `imu.bin` (a card reader is quicker for those); keep the phone near the display. The display keeps
logging meanwhile, also while a big folder is deleted (a few files per pass). The drive log being written can be
downloaded, but not replaced or deleted, nor the folders it is in. An upload is
written to `/.tdupload.tmp` and takes the file's place only once all of it is on the card, so a broken transfer never
leaves half a file. TrailDash reads `config.txt` only at start-up, and rewrites it with every settings change, so restart
it after uploading one.

Protocol: `src/files.h` (control + data characteristics, listing format, flow control). Host tests:
`tools/test/files_test.cpp` (firmware) and `tools/test/files_swift_test.swift` (app).

## Settings and SD card

`src/config.h` holds the defaults (and filter tuning). With a microSD card (FAT32) in the display,
the user settings are in `/incl/config.txt` — written with the defaults on first start; edit it on a
computer and restart, or send `C<key> = <value>` over USB serial (e.g. `Ccan_listen = 0`), which saves it like a
change from the app (CAN and Bluetooth adapter settings still need a restart).
Use `1` or `true` for enabled and `0` or `false` for disabled.
An invalid `can_listen` value selects listen-only mode. The CAN mode and bus log (`can_log`), the IMU recording (`imu_log`), air bag
limits and EcoFlow account ID are local settings and cannot be changed from the phone. The card also stores:

| File | Content |
|---|---|
| `/incl/config.txt` | warning/danger angles, buzzer, backlight, drive log on/off + interval, remote IMU forward axis, rev gauge red zone, car speed correction, IMU recording on/off, OBD probe on/off, CAN listen-only on/off, CAN bus log on/off, Bluetooth ELM327 adapter on/off + name, air bag pressure limits and sensor calibration |
| `/incl/rlevel_a.txt`, `rlevel_b.txt` | level reference (of the remote IMU) |
| `/incl/state_a.txt`, `state_b.txt` | peak angles, max speed, trips A and B, fuel used for the average, odometer, drive log counter |
| `/incl/link_a.txt`, `link_b.txt` | Bluetooth [pairing](#pairing): the phone's key, the sensors' addresses |
| `/incl/logs/NNNNN.csv` | drive log, one file per power-up: angles, speed + source, heading, OBD values, trips A and B, air bag pressures |
| `/.tdupload.tmp` | a file [coming in from the phone](#sd-card-files-from-the-phone), until all of it is there |
| `/incl/update.bin`, `update.txt` | a [firmware update](#firmware-update-from-the-phone) waiting for the next start-up; removed when it is installed |
| `/incl/ecoflow.txt` | EcoFlow Delta 2 diagnostics: advertisement + encryption type, services, first frames |
| `/incl/can.txt` | CAN bus log (`can_listen = 1` and `can_log = 1`): every changed frame of the car's bus, `seconds ID len data`; renamed to `can.txt.old` above 64 MB |
| `/incl/imu.bin` | IMU recording (`imu_log = 1`): the tilt filter's input, for `tools/replay`; a file above 32 MB becomes `imu.bin.old` at the next start |
| `/incl/probe.txt` | OBD probe (`obd_probe = 1`, bench firmware, Toyota only): the gear / selector data blocks (21DA, 21E6, 21D9), each reply logged when it changes (also printed to serial), with speed / rpm / throttle / gear / selector |

Records are written alternately to the `_a`/`_b` file with a sequence number and checksum, so a power
cut during a write keeps the previous version. The drive log reaches the card every 10 s.
Without a card the level reference falls back to internal flash (screen blinks while saving) and
nothing else is kept. A level reference already in flash is copied to a new card automatically.

Without a card reader: the app's [file browser](#sd-card-files-from-the-phone), or over USB serial: `s` lists the files, `o` prints the end of `obd.txt`,
`b` the end of `probe.txt` (`b500` = its last 500 KB),
`c21` prints drive log 21, `v` prints the current screen, trips, fuel and comparison totals.
`t` resets trip A + max, `T` trip B + average fuel, `e` prints the EcoFlow state, `a` the air bag sensors, `y` the boot timing, `u<digits>` sets `ecoflow_user`,
`w` opens pairing for a minute, `W` forgets the pairing. `m` prints the memory and the margins
(`src/health.h`): unused stack of each task, least internal DMA memory free, the longest sensor
tick, frame and SD pass, and what was lost (IMU samples, CAN frames, log lines). The same line
goes to `obd.txt` whenever one of them got worse, and so does anything that failed at start-up.

The firmware reports the git revision it was built from (`3016e4e`, or `3016e4e-dirty` with uncommitted
changes): in the first serial line after power-up, at each power-up in `/incl/obd.txt`, and at the
bottom of the app's *TrailDash → Advanced* page.

## Troubleshooting

| What you see | What it means, what to do |
|---|---|
| Speed screen, first line amber: **OBD NO ANSWER** (engine screen: **IGNITION OFF?**) | Nothing answers on the bus: ignition off, or CAN-H / CAN-L not connected. |
| **CAN BUS ERROR** | The controller went bus-off: CAN-H and CAN-L swapped, a bad connection, or a transceiver that can't drive the bus (use `can_listen = 1` with those). |
| **CAN FAILED** | The CAN driver didn't start; see `/incl/obd.txt`. |
| **CAN LISTEN** | Listen-only mode and the car doesn't send the speed frames the display knows (it is not a 4Runner of that generation): set `can_listen = 0` with a transceiver that transmits. |
| **OBD NO SPEED** | The engine computer answers but gives no speed. |
| No CAN at all, bench or car | The display is powered through the "UART" USB-C port, which cuts the header off: use the other port. The 120 Ω terminator is still on the transceiver board. |
| Coolant, voltage, fuel use stay `--`, speed and rpm work | Listen-only mode (the default): they need requests, `can_listen = 0`. |
| **NO PHONE** / **NO GPS FIX** in amber | No car speed either. Open the app once, allow Location *Always*; after swiping the app away see *Restart After Swipe-away*. |
| **NO SENSOR** on the inclinometer | The remote IMU isn't connected (power, range, or not paired: [Pairing](#pairing)). The remote restarts its sensor by itself after 25 bad reads. |
| **LEVEL: KEEP STILL** / **CHECK FORWARD AXIS** | Set Level was refused: the car moved, or the sensor's forward axis points up or down ([Use](#use)). The old reference stays. |
| A red note that stays (**BLUETOOTH FAILED**, **SD CARD TASK FAILED**, ...) | That part didn't start; the rest runs. Restart from the menu; if it comes back, serial `m` shows how much memory is left. |
| Three chirps at power-up, dark screen | The display could not be started. It restarts by itself if the sensors can't run either. |
| Washed-out greys or ghost images | The panel lost its settings: RESTART in the menu. |
| A setting changed in config.txt has no effect | Most apply at once; the CAN mode, `can_log`, `imu_log` and the ELM adapter need a restart. |

Logs: `/incl/obd.txt` (serial `o`) has the bus status, start-up failures and memory margins; serial
`n` prints the CAN counters, `m` the memory margins, `y` the start-up stages.

## How it works

- `tilt.cpp` — complementary tilt filter. The gyro turns the reading instantly when the car really
  tilts; the heavily smoothed accelerometer keeps it true, so gyro errors fade instead of building up
  (no trust gating, no integral term, no bias learning while driving). Before that: a median of 5
  against spikes; the car's own forward acceleration, worked out from its speed (car or GPS), is
  taken off the accelerometer, so accelerating and braking don't read as pitch — without a speed
  source, or for the half second the speed lags, they briefly do; samples where the total
  acceleration jumps (bumps) are skipped for up to 0.5 s. An error of more than 5–10° that
  persists speeds the filter up, so a wrong angle can't stick. `TILT_GYRO_CARRY 0`
  in `config.h` switches to accelerometer-only angles. Readout is whole degrees with hysteresis.
  Set Level averages a window and refuses it if the car wasn't still (`TILT_LEVEL_*`).
  `imu_log = 1` records the raw samples to `/incl/imu.bin`; `tools/replay` runs them through the
  same filter on a PC.
- `ble.cpp` — NimBLE peripheral; the phone writes GPS packets to it. Initialised before the display
  (the BT stack touches NVS flash), no bonding, so nothing is written to flash afterwards.
  `pairing.cpp` decides which phone and sensors it listens to (see [Pairing](#pairing)).
- `obd.cpp` — the CAN driver and the polling task; `obd_proto.cpp` — what the replies mean: putting
  single and multi-frame answers together with their deadlines, the ELM327's text answers, the
  mode-01 values, the Toyota gear and selector blocks; `obd_elm.cpp` — the Bluetooth ELM327 adapter
  (fallback, `obd_elm = 1`); `obd_diag.cpp` — the wiring diagnostics (serial `k` and `x`).
- `vehicle.h` — the vehicle state the sensor task owns, and the whole copies of it that the render,
  SD and console tasks read.
- `trip.cpp` — trips, odometer, fuel use and the car-vs-GPS comparison, from the OBD speed, the GPS
  speed and the mass airflow.
- `main.cpp` — the tasks: sensors (250 Hz tilt filter, touch, alarm) and rendering, both watched by
  the task watchdog (a 5 s hang restarts the device); SD card and serial console (`console.cpp`) at
  low priority. The sensor task never prints: what it has to say is left for the console task, so a
  log file being printed can't hold it up.
- `ui_state.cpp` — what a frame shows, from the vehicle state, the fault codes, the power station
  and the air bags (what counts as stale, readout hysteresis, easing of the needles);
  `drive_log.cpp` — the drive log's columns, names and cells in one table.
- `settings.cpp` — every setting is one row of a table (key, who may change it, how it is read and
  written, its comment in config.txt); config.txt, the phone's settings and the checks of both are
  made from it. A new setting: its member in `settings.h`, one row, and for the app its key in
  `DeviceConfig.swift`.
- `gfx.cpp` — small antialiased vector renderer (polygons, arcs, gradients, dithering, smooth fonts).
- `board.cpp` — ST7701 RGB panel with two PSRAM frame buffers. Frames are drawn in 16-row strips in
  internal SRAM and moved to/from PSRAM by GDMA (the CPU path to PSRAM is too slow); strips whose
  content didn't change are skipped. Screen changes are instant (the slide animation was dropped:
  in the car the panel came out of it with corrupted settings).
- Flash is never accessed while the display runs (the panel interrupt reads PSRAM, which is
  unavailable during flash operations) — without an SD card the panel is stopped for a moment when the
  level reference is saved, and a firmware update is installed at start-up from the SD card
  (`ota_flash.cpp`). The SD card (`storage.cpp`, 1-bit SDMMC on the panel's init-SPI pins, which
  are released after display init) has no such restriction; it is written from a low-priority task.

## UI preview on a PC

```sh
tools/preview/build.sh     # renders all screens to preview/*.png
```

`tools/preview/check.sh` renders them into a temporary directory and compares the pixels with the
checked-in PNGs. `tools/test/run.sh` runs the host tests: settings, storage, UI strips, the vehicle state, what a frame shows and
the drive log's rows, start-up failures and margins, tilt, the IMU recording and
controls, air pressure, trips and fuel, OBD replies, pairing, the EcoFlow frames, and the app's status, settings
sync, pairing and car log logic (Swift, macOS). Three of them guard what no single test sees:

- The C++ tests are built with AddressSanitizer and UBSan, so reading or writing out of bounds stops
  a test even where its checks pass (`TRAILDASH_SANITIZE=0` builds without them).
- `protocol_test.cpp` compares the Bluetooth link's UUIDs, commands, flags and setting names in the
  firmware's headers with the app's Swift sources.
- `fuzz_test.cpp` feeds random input, made from valid examples, to everything that takes bytes from
  outside (the phone's writes, the firmware update, sensor packets, CAN frames, the ELM adapter's
  text, EcoFlow frames, the files read back from the card): 20000 inputs per parser on every run,
  `TRAILDASH_FUZZ_ITERATIONS=1000000 .pio/test/fuzz_test` for a longer one. A failure prints the
  input and the command that repeats it.

The picture at the top of this page is made from those renders:
`enclosure/.venv/bin/python tools/gen_hero.py`.

Fonts: Roboto / Roboto Condensed (Apache 2.0), regenerated with `swift tools/gen_fonts.swift > src/fonts_data.h`.

## Checks

Everything that needs no hardware, also run for every push and pull request
(`.github/workflows/ci.yml`):

| What | Command |
|---|---|
| Host tests (C++, and Swift on a Mac) | `tools/test/run.sh` |
| Screen previews against the checked-in PNGs | `tools/preview/check.sh` |
| Display firmware, car and bench | `pio run -e ws-s3-lcd-2_8c -e bench` |
| Remote IMU and air pressure firmware | `pio run -d remote`, `pio run -d air` |
| iPhone app, unsigned | `xcodebuild -project ios/TrailDashLink.xcodeproj -scheme TrailDashLink -destination 'generic/platform=iOS Simulator' CODE_SIGNING_ALLOWED=NO build` |
| Enclosure parts | `cd enclosure && .venv/bin/python check.py` |

`check.py` builds every printed part without writing files and fails if a part is not one valid
solid, if two parts (or a part and the hardware it holds) overlap, if a fit rule of its script is
broken, or if a checked-in STL is not a closed mesh.

## Contributing

Issues and pull requests are welcome — especially OBD data from other vehicles (the
`obd_probe` setting of the bench firmware logs the Toyota data blocks to the SD card) and photos of installs.
Licensed under the [MIT License](LICENSE).

## Development — use git

The project is under git (branch `main`). Work like this:

- Check `git status` / `git log --oneline` before starting, so you know the current state.
- Commit a working state before any risky change (filter rewrites, display/flash code), and
  commit each finished change separately with a message that says *why*.
- Don't make ad-hoc backup copies of files — revert with git instead
  (`git diff`, `git restore <file>`, `git revert <commit>`).
- Generated files are ignored (`.pio`, preview `.bmp`/binary, Xcode `xcuserdata`); the preview
  PNGs, enclosure STEP/STL and renders are committed — regenerate and commit them with the change
  that affects them.
- The enclosure STEP/STL files are stored with [Git LFS](https://git-lfs.com) (`.gitattributes`):
  every rebuild rewrites about 10 MB, which would otherwise stay in the history for good. Install
  it once (`brew install git-lfs`, then `git lfs install`) before cloning or committing them;
  without it the files are small text pointers.

### Enclosure CAD tools

The CAD scripts run from a local environment in `enclosure/.venv` (git-ignored, Python 3.11, versions
pinned in `enclosure/requirements.txt`). Create it once, with [uv](https://docs.astral.sh/uv/):

```
cd enclosure
uv venv --no-project --python 3.11 .venv
uv pip sync --python .venv requirements.txt
```

Then `.venv/bin/python enclosure_open.py`, `.venv/bin/python cluster_insert.py` and
`.venv/bin/python air_box.py` rebuild the STEP/STL files, and `.venv/bin/python check.py` checks
all parts ("Checks" above).
To add a package, put it in `requirements.in`, run
`uv pip compile --python-version 3.11 requirements.in -o requirements.txt` and sync again.

