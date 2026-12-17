---
name: gy230-can-modules
description: "The blue GY-230 'VP230' CAN modules (2 pcs) receive the 4Runner's bus fine but never get a frame ACKed; bench: 0 V differential when driven — treat as non-driving copies"
metadata:
  type: project
---

2026-12-02: two blue GY-230 boards (chip marked VP230 + TI logo, R1 Rs resistor, R2 121) tested on the display (ESP32-S3) and on a XIAO ESP32-C6 tester (`obdtest/`):

- In the car: listen-only clean (17 IDs, ~530 frames/s, 0 errors), but every transmitted frame fails with a bus error, no ECU ever answers 0100 — with short twisted wires, Rs bridged or not, bus resistance at the module 67.7 Ω.
- Bench, 100 Ω load, TX pulsed 98 % dominant (`obdtest` serial `d`): 0 V between chip pins 7/6, while the chip's own RXD reports dominant 97 %. Recessive CANH/CANL 1.5 V each (TI spec ≥ 2.3 V).

**Why:** a genuine SN65HVD230 drives 1.5–3 V differential into 60 Ω; these only listen (likely copies), so OBD over CAN can't work with them.
**How to apply:** don't debug wiring/firmware again for "receives fine, sends fail" with these boards; use a TJA1051T/3 (VCC 5 V, VIO 3.3 V) or a genuine-source SN65HVD230 (Waveshare), and check with `obdtest` first. Related: [[vehicle-4runner]]. The CAN firmware and the obdtest tester are in `main`; the stash from 2026-12-08 was dropped on 2026-12-17, a copy is on the local branch `stash/can-obd-twai`.
