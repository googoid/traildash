# Air bag pressure: implementation plan

Status: software written (steps 2-6), not yet run on hardware. Steps 1, 7 and 8 are open.
Wiring and calibration as built: [air-pressure.md](air-pressure.md).

Show the pressure in the left and right Air Lift bags on a new TrailDash screen.
A second XIAO ESP32-C6 near the bags reads two pressure sensors and sends the
values to the display over Bluetooth LE, the same way the remote IMU does.

## Decisions

| Topic | Choice |
|---|---|
| Measured | left bag and right bag, on separate air lines with a valve that can link them |
| Power | ignition-switched 12 V, fused, through a 5 V buck converter |
| Display | new AIR screen after the power screen, plus two drive log columns |
| Warnings | colors on the AIR screen only: no message, no sound |
| Units | whole psi |
| Limits | `air_low = 5`, `air_high = 35` in config.txt (confirmed) |
| Calibration | in the iPhone app only, kept on the display |
| Not included | leak detection, readings while parked |

## Sensor

From the listing: 0-100 psi, 1/8-27 NPT, 5-16 V supply, linear 0.5-4.5 V output
(0 psi = 0.5 V, 50 psi = 2.5 V, 100 psi = 4.5 V), ±1 %, IP65, -40 to 105 °C.

- The bags use only the lower third of the range. The sensor's ±1 % is ±1 psi if
  it refers to full scale, and the XIAO's ADC adds to that. Expect about ±2 psi
  after calibration.
- The listing doesn't say which wire is which. The photos show red, black and
  green; red = supply, black = ground and green = signal is likely. Check before
  connecting a XIAO (step 1).

## Hardware

```
12 V switched --[fuse 1 A]-- buck 5.0 V --+-- left sensor supply
                                          +-- right sensor supply
                                          +--[Schottky]-- XIAO 5V
                                          +--[10k]--+-- D0 (A0)   supply check
                                                    +--[10k]-- GND
left sensor signal  ----[10k]--+-- D1 (A1)
                               +--[10k]-- GND
                               +--[100 nF]-- GND
right sensor signal ----[10k]--+-- D2 (A2)   same 10k and 100 nF to GND
all grounds common
```

- The divider turns 4.5 V into 2.25 V. Even 5.25 V gives only 2.63 V, so a fault
  can't put more than 3.3 V on a pin. Never connect a sensor output directly.
- D0-D2 are the only analog pins on the XIAO's edge, so this uses all of them.
- The Schottky diode keeps USB from feeding the buck converter and sensors while
  the XIAO is being flashed. The firmware then reports "no sensor supply".
- A broken signal wire reads 0 V, below the sensor's 0.5 V minimum, so it shows
  as a fault and not as 0 psi.
- Set the buck to 5.0 V before connecting anything. Use one rated for automotive
  input, since a car's 12 V line has spikes.

Parts besides the sensors and XIAO: buck converter, 1 A fuse and holder, Schottky
diode (1N5819), six 10k resistors (1 %), three 100 nF capacitors,
two tees (air line tube on two sides, 1/8 NPT female on the third), thread sealant,
sealed box printed from `enclosure/air_box.py`, 8 M3x12 screws with nuts. Air Lift replacement kits use 1/4" line; measure yours before
buying tees.

Plumbing: one tee in each bag's line, between the bag and the link valve, so each
sensor still reads its own bag when the valve is closed. Let all air out first. Keep lines at least 8 inches from the exhaust and leave slack for axle
movement. The box goes outside the cabin: mount it with the cables
leaving downwards, away from the exhaust and from direct wheel spray.

Link valve: while it is open, both sides settle to the same pressure and the screen
shows two matching values. The firmware doesn't label this as linked, because equal
pressures look the same with the valve closed. An open valve is also a good check:
once the air settles, any remaining difference is sensor error.

## Firmware

### `shared/air_link.h` (new)
Service and characteristic UUIDs, and a fixed-size versioned packet: sequence number, supply
millivolts, and the millivolts of each sensor. Raw voltages only.

### `air/` (new PlatformIO project, XIAO ESP32-C6)
- Average many calibrated ADC readings per channel, send twice a second. No pressure math, no
  calibration, nothing stored.
- Find and reconnect to TrailDash like `remote/` does, with the same LED signals.
  `remote/` itself stays unchanged.

### Calibration: iPhone app only
- `src/pressure.h`: voltage to pressure, faults, smoothing (1.5 s) and the limits for a calibration.
- `src/air.cpp`: zero, gauge and reset for one side at a time, stored with the settings
  (`air_zero_*`, `air_gain_*` in config.txt). Zero is accepted from 6 psi below nominal to 4 above:
  air left in a bag only reads high.
- `src/ble.h`: a characteristic with the live readings (read) and the three commands (write).
- App: `AirCalibrationView`, opened from the Calibration page, with live readings of both sides.

### Display
- `src/air.cpp`, `src/air.h` (new): check packets, work out the pressures, mark
  them stale after 3 s or on disconnect. Free of BLE code so it can be host-tested.
- `src/ble.cpp`: add the AIR service. Allow three incoming links instead of two.
  Don't count the air XIAO as the phone.
- `platformio.ini`: `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` from 3 to 4 (phone, IMU, air,
  EcoFlow).
- `src/ui.cpp`: the AIR screen, with LEFT and RIGHT values and a bar each. Green in
  range, amber within 3 psi of a limit, red beyond it. `NO SENSOR` without a link,
  `CHECK WIRE` or `NO SUPPLY` on a fault.
- Add the screen at the end of the list so the saved screen number stays valid.
  Holding on it does nothing; by default a hold would start Set Level.
- `src/settings.*`: `air_low` and `air_high`, range-checked and only in config.txt.
- `src/main.cpp`: drive log columns `air_left_psi` and `air_right_psi` at the end,
  empty when there is no valid reading. Serial `a` prints link and sensor state.
- README: features, parts, wiring, calibration, settings.

## Steps

1. **Bench check of both sensors** (you, with a multimeter): 5 V supply, confirm the
   wires, expect about 0.5 V open to the air. Repeat at about 6 V. If the output
   rises with the supply, the firmware must correct for supply voltage; D0 is there
   for that. The default follows the listing: fixed output.
   Measured on the bare signal wire, open to the air (red supply, black ground, green signal):

   | Sensor | 5 V supply | 6 V supply | Zero error at 5 V |
   |---|---|---|---|
   | first | 0.3211 V | 0.385 V (+20 %) | -4.5 psi |
   | second | 0.4178 V | 0.4283 V (+2.5 %) | -2.1 psi |

   Both are outside the listed ±1 %, and only the first follows its supply. Open: test both
   at a known pressure and with the divider connected, or replace them. `air_ratiometric`
   (config.txt) is 1 for now and must be decided for the sensors that get installed.
2. Packet format, display-side module and host tests.
3. `air/` firmware, with host tests for the voltage-to-pressure math.
4. BLE service, settings, log columns and serial command.
5. AIR screen and previews: normal, low, high, fault, no sensor. The extra page dot
   also changes most existing reference images, so they get regenerated and checked.
6. README, then `graphify update .`.
7. Upload and calibrate on the bench when you say the devices are connected.
8. Install in the car, check for leaks with soapy water, compare with a tire gauge.
   Open the link valve and check that both readings settle within 2 psi of each other,
   then close it and check that they can differ.

Steps 2-6 don't need the hardware. `PLAN.md` is not touched. Changes stay
uncommitted until you ask for a commit.

## Checks

- Host tests: wrong version or length, sequence wrap, stale data, reconnect, each
  fault, both limits, 0.5 / 2.5 / 4.5 V points, refused zero.
- `tools/test/run.sh`, `tools/preview/check.sh`, and builds of the display, `air/`
  and `remote/`.
- On the device: phone, IMU, air and Delta 2 connected together. The IMU must not
  lose more samples than before (serial `i`), and free DMA memory must stay above
  about 5 KB (serial `m`, after a power cycle).
- Unplug a signal wire, the sensor supply and the XIAO in turn. Each must show its
  own state and never a plausible pressure.

## Risks

- **Internal memory.** Each extra link costs roughly 1-4 KB of the display's scarce
  internal RAM. If the device check fails, the fallback is to broadcast the pressure
  in BLE advertisements, which needs no connection.
- **ADC accuracy.** If readings wander more than 2 psi after calibration, add an
  ADS1115 converter on the XIAO's I2C pins (D4/D5); the packet stays the same.
- **Water.** The box is sealed with printed TPU parts and has not been tested. Soak it empty
  before use (README). Outside the cabin the Bluetooth link also has to pass the car's body;
  check it at the mounting place before fixing the box.
- **Air leaks.** Every tee is a new place to leak. Check pressures over the first
  few days before relying on the bags under load.
