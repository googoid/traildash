# OBD wiring (SN65HVD230)

Part of [TrailDash](../README.md).

The display talks to the car's engine computer itself, through the ESP32-S3's built-in CAN
controller and an SN65HVD230 transceiver board (3V3, GND, CTX, CRX, CANH, CANL; a genuine-source
one such as Waveshare's, or a TJA1051T/3 — the cheap blue GY-230 "VP230" boards only receive, see
listen-only below). CAN, 500 kbit/s, 11-bit IDs — every CAN OBD-II car (US 2008+, many earlier ones,
the 2005 4Runner). Older K-line / J1850 cars don't work this way.

![Wiring: the display's UART header to the SN65HVD230 board (3V3, GND, GPIO44 to CTX with a 10k pull-up to 3V3, GPIO43 from CRX through 1k), and the board's CANH, CANL and GND to OBD-II pins 6, 14 and 5](obd-wiring.png)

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
- Status on the engine screen (the speed screen shows it on its first status line, apart from the
  phone's GPS state on the second): **IGNITION OFF?** = nothing answers (car off, or CAN-H/L not
  connected), **CAN BUS ERROR** = bus off (CAN-H and CAN-L swapped, or a bad connection),
  **CAN FAILED** = the driver didn't start. Details in `/incl/obd.txt` (serial `o`). Serial `n` prints the CAN
  controller's counters, how many requests were answered, timed out or refused, and how many frames or log
  lines were lost.
- It only sends diagnostic requests (`7E0`, `7DF` only if the engine doesn't answer there) and the reply
  flow control; at 10 rounds a second that is a few percent of the bus. Otherwise it only acknowledges
  frames, like every node on the bus. A request that collides with another tester's (the LPG
  controller polls `7DF` several times a second) is sent once more after a short random gap.
- **Speed and rpm from the car's own frames:** the CAN filter also lets `3D0` (speed, whole km/h) and
  `2C4` (rpm) through — the 2005 4Runner sends them ~4 and ~40 times a second. While they come, the
  display doesn't ask for PIDs 0D / 0C, only for airflow and the slow values (coolant, gear, ...): half
  the requests. On a car without these frames it asks for speed and rpm as before.
  Frame `2D0` brings the lever position and the current gear the same way, so the Toyota mode-21
  requests for them are skipped too (listen-only mode shows gear and lever as well).
- **Listen-only** (`can_listen = 1` in config.txt, the default for now): the CAN controller never
  transmits, not even ACKs, so it can't ask for OBD values. On the 2005 4Runner it reads speed and rpm
  from the car's own frames instead (`3D0` byte A = km/h, `2C4` A B = rpm × 1.28, decoded from a drive;
  `obdproto::toyota::broadcast`): the speedometer shows **OBD**, the rev gauge, trips, gear and lever
  work; coolant, voltage and fuel use stay `--`. Without those frames (another car) the speed comes from the
  phone's GPS and the status reads **CAN LISTEN**. With `can_log = 1` as well, the car's own bus traffic goes to `/incl/can.txt`: one line
  `seconds ID len data` per frame whose ID is new or whose data changed (repeats are only counted),
  and every 10 s `obd.txt` gets the frame rate, number of IDs and receive errors. For the blue GY-230
  "VP230" boards, which receive but can't drive the bus; use `can_listen = 0` with a transceiver that
  can (TJA1051T/3, genuine SN65HVD230). Serial `x` still prints a 3 s per-ID summary.

## CAN modes

| Mode | Settings | Transmits | Gives |
|---|---|---|---|
| Listen-only (default) | `can_listen = 1` | nothing, not even ACKs | speed, rpm, gear and lever from the 2005 4Runner's own frames; GPS speed on other cars |
| Listen-only with bus log | `can_listen = 1`, `can_log = 1` | nothing | the same, and all bus traffic in `/incl/can.txt` (the filter is opened for it) |
| Active | `can_listen = 0` | OBD requests to the engine computer, ACKs | everything: also coolant, voltage, fuel use, fault codes |
| Bench firmware (`pio run -e bench`) | as above, plus `obd_probe`, serial `k` | also the loopback self-test and the Toyota data block probe | diagnostics; not for daily driving |
| Bluetooth ELM327 | `obd_elm = 1` | through the adapter | as active, slower; the transceiver is left alone |

A change of mode takes effect after a restart.

## Fallback: a Bluetooth ELM327 adapter

Without a working transceiver, a BLE ELM327 adapter in the OBD port (e.g. Vgate iOS-Vlink) gives the
same values: `obd_elm = 1` in config.txt, or *Advanced → Bluetooth Adapter* in the app, then restart.
The CAN transceiver is then left alone (`can_listen` doesn't matter, serial `k` / `x` do nothing).

- TrailDash finds the adapter by its Bluetooth name: one containing `vlink`, `obd`, `icar` or `elm327`,
  or `obd_name` (part of the name, e.g. `obd_name = vgate`) if it's called something else.
- It sets the adapter up with an automatic protocol search, so non-CAN cars (K-line, J1850) work too.
  On CAN it then asks the engine ECU alone (`7E0`), which also gives the Toyota gear and selector.
- Status: **FINDING ADAPTER**, **OBD CONNECTING**, then as above. The adapter's services, version,
  protocol and voltage go to `/incl/obd.txt`. Where the car has no PID 42, the voltage is the adapter's
  own reading (`ATRV`).
- Slower than the transceiver: every request is a Bluetooth round trip, so values update a few times
  a second rather than 10. The adapter takes one of TrailDash's five Bluetooth links.
