# OBD wiring (SN65HVD230)

Part of [TrailDash](../README.md).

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
  **CAN FAILED** = the driver didn't start. Details in `/incl/obd.txt` (serial `o`). Serial `n` prints the CAN
  controller's counters, how many requests were answered, timed out or refused, and how many frames or log
  lines were lost.
- It only sends diagnostic requests (`7DF` / `7E0`) and the reply flow control; at 10 rounds a second
  that is a few percent of the bus. Otherwise it only acknowledges frames, like every node on the bus.
- **Listen-only** (`can_listen = 1` in config.txt, the default for now): the CAN controller never
  transmits, not even ACKs, so there are no OBD values (the speed comes from the phone's GPS; the
  status reads **CAN LISTEN**). Instead the car's own bus traffic goes to `/incl/can.txt`: one line
  `seconds ID len data` per frame whose ID is new or whose data changed (repeats are only counted),
  and every 10 s `obd.txt` gets the frame rate, number of IDs and receive errors. For the blue GY-230
  "VP230" boards, which receive but can't drive the bus; use `can_listen = 0` with a transceiver that
  can (TJA1051T/3, genuine SN65HVD230). Serial `x` still prints a 3 s per-ID summary.
