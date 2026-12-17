# TrailDash — off-road dash display for the Waveshare ESP32-S3-Touch-LCD-2.8C

**A round 480×480 dash display for trucks and 4x4s: inclinometer with tilting vehicle silhouettes,
cluster-style speedometer with gear indicator, engine gauges and fuel use — on a Waveshare ESP32-S3 round LCD board,
with a wireless tilt sensor and a companion iPhone app.** Built for a 2005 Toyota 4Runner (with an
insert for its speedometer pod), but the inclinometer and GPS speed work in any vehicle, and the
OBD screens with CAN-bus OBD-II cars through an SN65HVD230 CAN transceiver wired to the OBD port.

![TrailDash screens: speed with gear, roll/pitch inclinometer, engine gauges, speedometer check](docs/hero.png)

## Features

- **Inclinometer** — roll and pitch with tilting vehicle silhouettes, amber/red warning zones,
  buzzer alarm and peak-angle memory. A gyro + accelerometer filter keeps it steady over bumps
  and quick when the truck really tilts.
- **Wireless tilt sensor** — a XIAO ESP32-C6 + MPU-6050 bolted somewhere solid streams raw IMU
  data over BLE, so the display can sit anywhere, at any angle.
- **Speedometer** — car speed read straight from the OBD port's CAN bus, or GPS speed from the iPhone app;
  rev needle, two trip meters, max speed.
- **Gear indicator** — R / N / 1–5 and hold positions D4 / D3 / D2 / DL, decoded from Toyota's
  undocumented mode-21 data blocks (documented below).
- **Engine screen** — rpm, coolant, battery voltage, instant and average fuel use from the MAF sensor.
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
| SN65HVD230 CAN transceiver board + OBD-II male plug/cable, 1 kΩ and 10 kΩ resistor | optional: car speed, rpm, gear, engine data ([wiring](#obd-wiring-sn65hvd230)) |
| EcoFlow Delta 2 | optional: power screen |
| Seeed Studio XIAO ESP32-C6 + two 0–100 psi, 0.5–4.5 V pressure sensors | optional: air bag screen ([wiring](#air-bag-pressure-air)) |
| iPhone | optional: GPS speed, live settings (`ios/`, SwiftUI) |
| microSD card (FAT32) | optional: settings, trips, drive logs |
| 3D printer, PETG or ASA (and TPU for the seals of the air pressure box) | optional: `enclosure/` |

## Quick start

1. Install [PlatformIO](https://platformio.org/) and flash the display:
   `pio run -t upload`
2. Wire the MPU-6050 to the XIAO (see [Remote IMU](#remote-imu-remote--the-tilt-sensor)) and flash it:
   `cd remote && pio run -t upload`
3. Mount the sensor rigidly and park on flat ground. Tap through to the **inclinometer**
   (ROLL / PITCH), wait for live angles, then **hold for 2 s** and keep still until **LEVEL SET**.
   A hold on the speed screen resets trip A and max speed.
4. Optional: build the iPhone app (`ios/`), wire the CAN transceiver to the OBD port, insert a microSD card.

The default **CAN LISTEN** mode records bus traffic without sending requests. GPS speed
still works, but the trips and odometer won't advance and engine data is unavailable.
See [OBD wiring](#obd-wiring-sn65hvd230) for transceiver requirements and configuration.

To see the UI without any hardware: `tools/preview/build.sh` renders every screen to `preview/*.png`.

## Use

| Action | Effect |
|---|---|
| Tap | Next screen: speed → engine → inclinometer → peaks → speed check → power → air bags. The screen shown is remembered across power-ups (SD card). |
| Swipe left / right | Next / previous screen |
| Hold 2 s on the inclinometer, peaks or power screen | **Set level** — park on flat ground first. Without an SD card the screen blinks briefly while saving. |
| Hold 2 s on the speed screen | Reset max speed and trip (A) |
| Hold 2 s on the engine screen | Reset trip B and average fuel use |
| Hold 2 s on the speed check screen | Restart the car-vs-GPS average |
| Hold 2 s on the air bag screen | Open Bluetooth **pairing** for a minute (see [Pairing](#pairing)) |
| Double-tap | Reset peak angles |
| BOOT button | Short = next screen, long = same as hold |

Mount the display wherever you like; the angles come from the remote IMU (below). Mount that
rigidly, then **set level once** on flat ground with it connected. If sensor data stops
during leveling or the measurement times out, the previous reference stays in use.
Wait for live angles and start Set Level again on flat ground.

## Pairing

The Bluetooth link is not encrypted and its IDs are public (they are in this repository). Out of the
box TrailDash therefore takes settings, resets and sensor data from any device in range. Pair once to
close that:

1. With the tilt sensor and the air pressure board powered and connected, hold the **air bag screen**
   for 2 s (or the BOOT button on that screen). The display shows **PAIRING OPEN 60 S**.
2. Within that minute, tap *TrailDash Link → Device Settings → Pair This Phone*.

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
  is still shown then, but not added to the trips. Trip A resets with max speed (hold on the speed
  screen), trip B with the average fuel use (hold on the engine screen), so B can run long-term.
- With the CAN transceiver on the OBD port, speed comes from the car instead (status shows **OBD**);
  see `src/obd.cpp` and [OBD wiring](#obd-wiring-sn65hvd230).
- The **speed screen** looks like a car cluster: a rev needle (OBD rpm; it rests on 0 without OBD,
  red zone from `redline`), the current gear next to a lamp (green = speed source live, amber =
  OBD not delivering yet, grey = no speed), the speed, trip A / max below it, then trip B
  and the source (a long warning like CAN BUS ERROR takes that whole line).
  The box shows **N** in P or N (the car doesn't tell them apart), **R** in reverse and the current
  gear (1–5) in D. A gear hold position lights orange as **D4**, **D3**, **D2** or **DL**. It comes from the engine ECU's Toyota data blocks, found by probing a 2005 4Runner:
  `21DA` byte A = gear, `21E6` byte A bit 0x10 = P/N (0x04 = brake pedal), `21D9` bytes C, D = lever
  (R `04 00`, D `00 04`, 4 `00 06`, 3 `00 01`, 2 `02 00`, L `03 00`).
  On other cars it shows `-`.
- The **engine screen** (OBD only) shows a rev gauge (red zone: `redline` in config.txt), coolant
  (blue = cold, amber from 105 °C, red from 110 °C), voltage (PID 0x42, if the car has it), fuel use now (L/100 km, or L/h
  when standing) and the average since trip B was reset, plus intake temperature and engine load.
  Fuel use is calculated from the mass airflow sensor (air ÷ air/fuel ratio): right at cruise, low
  under full throttle. Set the fuel in the app (*Device Settings → Fuel Use*) or `fuel` in
  config.txt: `lpg` (default: air ÷ 15.5, 530 g/L) or `petrol` (air ÷ 14.7, 745 g/L). An LPG car's
  minutes on petrol while warming up then read a little high.
- The **speed check** screen shows the car's (OBD) and the phone's GPS speed side by side, the
  difference now, and the average difference over the distance driven with both above 20 km/h
  (GPS lags about a second, which averages out). That is the speedometer / tyre-size error.
  It also shows the **speed correction** that would cancel it ("SET SPEED CORRECTION +8.7 %"):
  enter that in the app (*Device Settings → Car Speed*, or `speed_correction` in config.txt). The
  car's speed is then multiplied by 1 + correction / 100 everywhere: speed screen, trip, max, fuel
  use, and the car side of the speed check (its label shows the correction in use).
- GPS runs only while TrailDash is connected. Set Location to **Always** so GPS can start
  when the device connects while the phone is locked.
- iOS doesn't reopen a swiped-away app for Bluetooth. The in-app option *Restart after swipe-away*
  covers that with low-power location monitoring (the location arrow then stays on).
- With a free Apple ID the app must be re-installed from Xcode every 7 days.

### Device settings in the app

*TrailDash Link → Device Settings* (while TrailDash is connected) changes the `config.txt`
settings live: warning/danger angles, alarm sound, brightness (the screen follows the slider), rev
gauge red zone, fuel (LPG / petrol), car speed correction, drive log on/off + interval, remote IMU
forward axis and OBD probe.
**Odometer**: TrailDash counts a total km that is never reset (from the car's corrected speed, kept in
the state file); it starts at 0 and the car's own odometer isn't used. *Distance → Correct Odometer*
sets it, e.g. to add a drive TrailDash missed. The
app remembers the last value it read, for logging fill-ups with the ignition off. Drives without
TrailDash running aren't counted.
Changes apply at once and are written to `config.txt` a second after the last one (without an SD
card they last until power-off). It also has **Set level**, **Reset peaks**, **Reset trip** (A + max speed) and **Reset trip B** (+ average fuel).
Only the OBD probe needs a restart; a new forward axis needs *Set level* again.
Debug builds started with the launch argument `-demoDevice` show the screen with a pretend device.

Protocol (service/characteristic UUIDs, 10-byte packet, settings text, action bytes) is documented in `src/ble.h`.

### Fuel & Costs (car log)

The app's second tab logs LPG fill-ups: tap **Fill-up**, type the litres and the total paid (AMD); the
km are filled in from TrailDash's odometer (re-read every minute while connected, so it is current at
the pump with the ignition off) and can be corrected. It shows the long-term consumption (all litres
after the first fill-up ÷ km from the first to the last one; the pumps don't stop at the same level
every time, so single fill-ups mean little), gas cost per km, this month's spend and the average price.
A new fill-up records where the phone is (one GPS fix while the form is open) and names the gas
station: the name given to an earlier fill-up within 150 m, else the nearest gas station Apple Maps
knows within 300 m (the menu next to the name lists the others); type it once where Maps knows
none, and the next fill-up there gets it.

**Cost** logs anything else (service, LPG system, repair, parts, insurance, wash, other) with an
optional km. **All Costs** shows the running cost per km (gas burnt plus every other cost since the
first fill-up, over the km logged), this year's total and a six-month chart by category; *Other Costs*
lists them. **Service** reminders repeat every so many km and/or months, whichever comes first
(presets for the usual items, intervals to check against the car's and the LPG installer's). Date
reminders are local notifications two weeks ahead and on the day; km reminders fire when TrailDash's
odometer, read during a drive, comes within 500 km of the due km — the app runs in the background
then, so the phone can stay locked. Due or overdue items badge the tab. Swipe a reminder right (or
*Mark Done…*) when it is done: that restarts its interval and, with a cost, adds it to the costs.
The share button exports the whole log as one CSV (fill-ups and costs in the same columns: date,
type, km, litres, AMD, AMD/L, category, station, coordinates, note), for Numbers or Google Sheets.

The log is stored with SwiftData and synced through the user's private iCloud database (container
`iCloud.<bundle ID>`, registered by automatic signing). Debug launch arguments: `-fuelTab`,
`-fillUpForm`, `-costForm`, `-serviceForm` (with `-demoDevice`: sample data).

## EcoFlow Delta 2 — power screen

The last screen shows a Delta 2's charge level (ring and %), the power going in (green while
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
  Protocol: `shared/imu_link.h`. Serial `i` on the display prints link statistics.

## Air bag pressure (`air/`)

The last screen shows the pressure in the left and right air bags: red outside the limits
(`air_low` / `air_high` in `config.txt`, 5 and 35 psi by default), amber within 3 psi of them. There is no
alarm. Both values are in the drive log. A second **XIAO ESP32-C6** reads two sensors
(1/8 NPT, 0–100 psi, 5 V supply, 0.5–4.5 V output) and sends them over Bluetooth LE.

![Wiring: 12 V through a fuse and a 5 V converter; each sensor signal through a 10k/10k divider to D1 (left) and D2 (right), the 5 V supply through another to D0](docs/air-wiring.png)

- **Never connect a sensor output straight to the XIAO**: 4.5 V damages its 3.3 V pins.
- Set the converter to 5.0 V before connecting anything. The diode keeps USB from powering the
  converter and sensors, so on USB alone the screen shows **NO SUPPLY**.
- Wire colors differ between sellers. Find supply, ground and signal with a multimeter first: the
  signal is about 0.5 V with the sensor open to the air. By default TrailDash expects an output that
  follows the supply (20 % more at 6 V than at 5 V; test that without the XIAO connected). If yours stays
  the same, set `air_ratiometric = 0` in `config.txt`.
- Put one tee in each bag's line, between the bag and any valve linking the two sides. Let the air
  out first, and check every joint with soapy water afterwards.

```sh
cd air && pio run -t upload
```

The XIAO only sends voltages. TrailDash works out the pressures and keeps the calibration in `config.txt`,
so it needs an SD card, and the XIAO never has to be reflashed or opened for it.

**Calibrate in the iPhone app**: *Device Settings → Calibrate Sensors*, with the ignition on. Tap a side, then:

1. **Zero:** let all the air out of that bag, leave its valve open and tap *Set to Zero*. Refused if the sensor
   reads more than 4 psi above or 6 psi below its nominal zero.
2. **Gauge:** inflate the bag to about 30 psi, measure it with a gauge you trust, type that value (10–100 psi)
   and tap *Match to Gauge*. Refused if the sensor is more than 15 % off.

Close the valve linking the two bags first, or do both sides with it open. Both steps wait for a steady reading.
*Reset* brings back the nominal values. If the page is missing after a firmware update, turn the phone's
Bluetooth off and on.

Status: **NO SENSOR** = no Bluetooth link or no data for 3 s, **CHECK WIRE** = the signal is outside
what the sensor can produce, **NO SUPPLY** = the sensors have less than 4.6 V, **OVER RANGE** = above
100 psi. LED as on the remote IMU; the XIAO's own serial output shows the raw voltages. Protocol: `shared/air_link.h`. Serial `a` on the display
prints link and sensor values.

### Outdoor box (`enclosure/air_box.py`)

![Exploded view: base, TPU gasket, lid, TPU cable bushings, the clamp plate and eight screws](enclosure/renders/air_box_exploded.png)

Holds the XIAO (wires soldered directly, no pin headers), an MP1584 mini buck converter (22 × 17 mm) and
a 30 × 20 mm piece of perfboard for the other parts. 86 × 79 × 23 mm with the mounting ears.

| Print | Material | Settings |
|---|---|---|
| `air_box_base`, `air_box_lid`, `air_box_clamp` | ASA or PETG | 0.2 mm layers, 5+ walls, 6+ top and bottom layers, no supports |
| `air_box_gasket`, `air_box_bushings` | TPU | 0.1–0.15 mm layers, 100 % infill, slow |

Screws: 8× M3×12 with M3 nuts, stainless; 6 for the lid, 2 for the clamp.

1. The **L** and **R** ports take the 4 mm sensor cables (supply, ground and signal in each). The **12V GND**
   port takes two separate wires, 2.5 mm thick over the insulation, through the bushing with two holes. The
   spare one-hole bushing is for a 12 V feed in one round 4 mm cable. Other sizes: `CABLE` and `FEED`.
   Inside, join all grounds: 12 V ground, converter IN− and OUT−, both sensors, XIAO GND, resistors, capacitors.
2. Put the clamp plate, then a bushing, on each cable. Feed the cables in, and only then solder. Tighten a zip
   tie around each cable just inside the wall, so it can't be pulled out.
3. Set the converter to 5.0 V, press it into its clips with the IN end towards the cables. Drop the XIAO and
   the perfboard into their corners; the lid holds them. Leave a few cm of slack in the XIAO's wires.
4. Slide two nuts into the slots in the bottom and tighten the clamp evenly until the bushings grip the cables; a small gap under it is normal.
5. Slide six nuts into the slots in the sides, put a little silicone grease on the gasket and tighten the
   lid crosswise until it touches the rim.
6. **Test it before the electronics go in:** short pieces of cable in the bushings, a dry paper towel inside,
   30 minutes under water. The nut slots fill with water; they don't lead inside.

There is no USB opening. To flash the XIAO, take the lid off and lift the XIAO out. Mount the box with
the cables leaving downwards, so water runs off them. Coat the boards with conformal coating (not the
USB connector) and add a small silica gel bag: a warm box that gets splashed sucks in moist air.

## OBD wiring (SN65HVD230)

The display talks to the car's engine computer itself, through the ESP32-S3's built-in CAN
controller and an SN65HVD230 transceiver board (3V3, GND, CTX, CRX, CANH, CANL; a genuine-source
one such as Waveshare's, or a TJA1051T/3 — the cheap blue GY-230 "VP230" boards only receive, see
listen-only below). CAN, 500 kbit/s, 11-bit IDs — every CAN OBD-II car (US 2008+, many earlier ones,
the 2005 4Runner). Older K-line / J1850 cars don't work this way.

```
 Waveshare 2.8C (4-pin UART header)  SN65HVD230 board             OBD-II plug (car)
 ───────────────────────────        ────────────────             ─────────────────
 3V3  ───────────────────────────── 3V3
 GND  ───────────────────────────── GND ──────────────────────── pin 5  signal ground
 GPIO44 (RXD) ──────────┬────────── CTX  (D, driver input)
                        └─[10 kΩ]── 3V3   (keeps the bus quiet during reset)
 GPIO43 (TXD) ──[1 kΩ]───────────── CRX  (R, receiver output)
                                    CANH ─────────────────────── pin 6  CAN-H
                                    CANL ─────────────────────── pin 14 CAN-L
```

- **Pins are swapped on purpose.** At every reset the ESP32's boot ROM prints its log on GPIO43
  (TXD). On the CAN TX line that would be ~30 ms of garbage on the car's bus, enough to push other
  ECUs towards bus-off and set U-codes. So CAN TX is on GPIO44, held recessive by the 10 kΩ pull-up
  until the driver starts, and GPIO43 only receives; the 1 kΩ keeps the boot log and the transceiver
  output from fighting while both drive that pin for a moment. Pins: `PIN_CAN_TX` / `PIN_CAN_RX` in
  `src/config.h`.
- The board's 4-pin **UART header** has everything: GND, 3V3, TXD (GPIO43), RXD (GPIO44).
  **Power the display through the USB-C port, not the "UART" USB-C port**: while that one is
  plugged in, a switch chip (FSUSB42) connects GPIO43/44 to the on-board USB-serial chip instead
  of the header, and the CAN transceiver is cut off.
- **Remove the 120 Ω terminator** on the transceiver board (usually `R2`, marked `121`, across
  CANH/CANL). The car's bus is already terminated at both ends; a third one loads it down.
- Ground through OBD **pin 5** (signal ground). The display is powered as before (USB from the car);
  don't feed OBD pin 16 (+12 V) into the 3V3 / 5V pins.
- Twist CAN-H and CAN-L together; keep the run to the OBD port short (< 1 m is easy).
- The `Rs` pin is tied to GND on these boards (full speed): leave it.
- Status on the engine screen: **IGNITION OFF?** = nothing answers (car off, or CAN-H/L not
  connected), **CAN BUS ERROR** = bus off (CAN-H and CAN-L swapped, or a bad connection),
  **CAN FAILED** = the driver didn't start. Details in `/incl/obd.txt` (serial `o`).
- It only sends diagnostic requests (`7DF` / `7E0`) and the reply flow control; at 10 rounds a second
  that is a few percent of the bus. Otherwise it only acknowledges frames, like every node on the bus.
- **Listen-only** (`can_listen = 1` in config.txt, the default for now): the CAN controller never
  transmits, not even ACKs, so there are no OBD values (the speed comes from the phone's GPS; the
  status reads **CAN LISTEN**). Instead the car's own bus traffic goes to `/incl/can.txt`: one line
  `seconds ID len data` per frame whose ID is new or whose data changed (repeats are only counted),
  and every 10 s `obd.txt` gets the frame rate, number of IDs and receive errors. For the blue GY-230
  "VP230" boards, which receive but can't drive the bus; use `can_listen = 0` with a transceiver that
  can (TJA1051T/3, genuine SN65HVD230). Serial `x` still prints a 3 s per-ID summary.

## Settings and SD card

`src/config.h` holds the defaults (and filter tuning). With a microSD card (FAT32) in the display,
the user settings are in `/incl/config.txt` — written with the defaults on first start; edit it on a
computer and restart. Use `1` or `true` for enabled and `0` or `false` for disabled.
An invalid `can_listen` value selects listen-only mode. The CAN mode, air bag
limits and EcoFlow account ID are local settings and cannot be changed from the phone. The card also stores:

| File | Content |
|---|---|
| `/incl/config.txt` | warning/danger angles, buzzer, backlight, drive log on/off + interval, remote IMU forward axis, rev gauge red zone, car speed correction, OBD probe on/off, CAN listen-only on/off, air bag pressure limits and sensor calibration |
| `/incl/rlevel_a.txt`, `rlevel_b.txt` | level reference (of the remote IMU) |
| `/incl/state_a.txt`, `state_b.txt` | peak angles, max speed, trips A and B, fuel used for the average, odometer, drive log counter |
| `/incl/link_a.txt`, `link_b.txt` | Bluetooth [pairing](#pairing): the phone's key, the sensors' addresses |
| `/incl/logs/NNNNN.csv` | drive log, one file per power-up: angles, speed + source, heading, OBD values, trips A and B, air bag pressures |
| `/incl/ecoflow.txt` | EcoFlow Delta 2 diagnostics: advertisement + encryption type, services, first frames |
| `/incl/can.txt` | CAN listen-only log (`can_listen = 1`): every changed frame of the car's bus, `seconds ID len data`; renamed to `can.txt.old` above 64 MB |
| `/incl/probe.txt` | OBD probe (`obd_probe = 1`, Toyota only): the gear / selector data blocks (21DA, 21E6, 21D9), each reply logged when it changes (also printed to serial), with speed / rpm / throttle / gear / selector |

Records are written alternately to the `_a`/`_b` file with a sequence number and checksum, so a power
cut during a write keeps the previous version. The drive log reaches the card every 10 s.
Without a card the level reference falls back to internal flash (screen blinks while saving) and
nothing else is kept. A level reference already in flash is copied to a new card automatically.

Without a card reader, over USB serial: `s` lists the files, `o` prints the end of `obd.txt`,
`b` the end of `probe.txt` (`b500` = its last 500 KB),
`c21` prints drive log 21, `v` prints the current screen, trips, fuel and comparison totals.
`t` resets trip A + max, `T` trip B + average fuel, `e` prints the EcoFlow state, `a` the air bag sensors, `y` the boot timing, `u<digits>` sets `ecoflow_user`,
`w` opens pairing for a minute, `W` forgets the pairing.

The firmware reports the git revision it was built from (`3016e4e`, or `3016e4e-dirty` with uncommitted
changes): in the first serial line after power-up, at each power-up in `/incl/obd.txt`, and at the
bottom of the app's Device Settings.

## How it works

- `tilt.cpp` — complementary tilt filter. The gyro turns the reading instantly when the car really
  tilts; the heavily smoothed accelerometer keeps it true, so gyro errors fade instead of building up
  (no trust gating, no integral term, no bias learning while driving). Median filter against spikes
  and bump rejection. Accelerating/braking briefly shows as pitch — by design. `TILT_GYRO_CARRY 0`
  in `config.h` switches to accelerometer-only angles. Readout is whole degrees with hysteresis.
- `ble.cpp` — NimBLE peripheral; the phone writes GPS packets to it. Initialised before the display
  (the BT stack touches NVS flash), no bonding, so nothing is written to flash afterwards.
- `gfx.cpp` — small antialiased vector renderer (polygons, arcs, gradients, dithering, smooth fonts).
- `board.cpp` — ST7701 RGB panel with two PSRAM frame buffers. Frames are drawn in 16-row strips in
  internal SRAM and moved to/from PSRAM by GDMA (the CPU path to PSRAM is too slow); strips whose
  content didn't change are skipped. Screen changes are instant (the slide animation was dropped:
  in the car the panel came out of it with corrupted settings).
- Flash is never accessed while the display runs (the panel interrupt reads PSRAM, which is
  unavailable during flash operations) — without an SD card the panel is stopped for a moment when the
  level reference is saved. The SD card (`storage.cpp`, 1-bit SDMMC on the panel's init-SPI pins, which
  are released after display init) has no such restriction; it is written from a low-priority task.

## UI preview on a PC

```sh
tools/preview/build.sh     # renders all screens to preview/*.png
```

Fonts: Roboto / Roboto Condensed (Apache 2.0), regenerated with `swift tools/gen_fonts.swift > src/fonts_data.h`.

## Contributing

Issues and pull requests are welcome — especially OBD data from other vehicles (the
`obd_probe` setting logs the Toyota data blocks to the SD card) and photos of installs.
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

### Enclosure CAD tools

The CAD scripts run from a local environment in `enclosure/.venv` (git-ignored, Python 3.11, versions
pinned in `enclosure/requirements.txt`). Create it once, with [uv](https://docs.astral.sh/uv/):

```
cd enclosure
uv venv --no-project --python 3.11 .venv
uv pip sync --python .venv requirements.txt
```

Then `.venv/bin/python enclosure_open.py`, `.venv/bin/python cluster_insert.py` and
`.venv/bin/python air_box.py` rebuild the STEP/STL files.
To add a package, put it in `requirements.in`, run
`uv pip compile --python-version 3.11 requirements.in -o requirements.txt` and sync again.

