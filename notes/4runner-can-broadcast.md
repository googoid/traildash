---
name: 4runner-can-broadcast
description: "4Runner's own CAN frames on the OBD port: 3D0 A = speed km/h, 2C4 A B = rpm x 1.28, 2D0 = gearbox input shaft (not speed); 2C1/224/025/022/023 guesses"
metadata:
  type: project
---

Decoded 2026-12-20 from a 47 min listen-only drive (can.txt, 19 IDs, ~540 frames/s, ~265 changed/s). No OBD reference that drive (the LPG controller only asks fuel trims / O2 / codes, see [[lpg-controller-obd]]), so by behaviour:

- **3D0 A = speed, whole km/h** (~4/s, 1 byte): 0 when parked, max 84; summed over the drive 15.7 km (user drove ~14.6).
- **2C4 A B = rpm × 1.28** (rpm = raw × 0.78125, ~39/s): raw 905 while PID 0C read 709–710.
- **2D0 A B = gearbox input (turbine) shaft speed, NOT road speed**: 0 when stopped in D, but ~2.5 × rpm in P/N. First taken for speed (0.01 km/h) — in the car the speedometer then followed the revs. 2D0 raw ÷ 3D0 km/h clusters at 250 / 143 / 98 / 70 / 50 = the five gears (A750 ratios 3.52 / 2.04 / 1.40 / 1.00 / 0.72), so the gear can be computed from these two frames.
- **2D0 also = lever and gear** (checked on the car, lever held in each position): byte C `08` = P or N (identical, also the shaft speed — P vs N is not in this frame), `02` = R, `10` = D, bit `80` on briefly around shifts; byte D `08` = 4, `04` = 3, `02` = 2, `01` = L (C = 00); byte E `20`..`24` = 1st..5th gear. Decoder: `obdproto::toyota::shifter`; while 2D0 comes, the mode-21 gear/selector requests are skipped (unless obd_probe).
- Guesses, unverified: 2C1 byte 6 = accelerator 0–180 (byte 0 = 08 when released); 224 bytes 4–5 = brake pressure (non-zero only around stops); 025 = steering angle; 022/023 = yaw rate / G sensors (values ~0x200 centred).
- No 0AA / 0B4 (the wheel-speed / speed IDs of other Toyotas).

**Why:** listen-only mode never transmits (no collisions, no risk on the ABS/VSC bus) and now shows speed + rpm from these (`obdproto::toyota::broadcast`); everything else still needs `can_listen = 0`. Normal mode also takes speed + rpm from them (dual CAN filter: 7E8–7EF + 2C4/3D0) and only polls 0D/0C while they're missing.
**How to apply:** to decode more, record listen-only with known values (OBD in normal mode gives coolant, throttle, gear — a mixed "record" mode was proposed, not built). Related: [[vehicle-4runner]].
