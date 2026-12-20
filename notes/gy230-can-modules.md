---
name: gy230-can-modules
description: "The first two blue GY-230 'VP230' CAN modules only receive (0 V differential when driven); a third GY-230 bought later drives fine (bench, 2026-12-19)"
metadata:
  type: project
---

2026-12-02: two blue GY-230 boards (chip marked VP230 + TI logo, R1 Rs resistor, R2 121) tested on the display (ESP32-S3) and on a XIAO ESP32-C6 tester (`obdtest/`):

- In the car: listen-only clean (17 IDs, ~530 frames/s, 0 errors), but every transmitted frame fails with a bus error, no ECU ever answers 0100 — with short twisted wires, Rs bridged or not, bus resistance at the module 67.7 Ω.
- Bench, 100 Ω load, TX pulsed 98 % dominant (`obdtest` serial `d`): 0 V between chip pins 7/6, while the chip's own RXD reports dominant 97 %. Recessive CANH/CANL 1.5 V each (TI spec ≥ 2.3 V).

**Why:** a genuine SN65HVD230 drives 1.5–3 V differential into 60 Ω; these only listen (likely copies), so OBD over CAN can't work with them.
**How to apply:** don't debug wiring/firmware again for "receives fine, sends fail" with these boards; use a TJA1051T/3 (VCC 5 V, VIO 3.3 V) or a genuine-source SN65HVD230 (Waveshare), and check with `obdtest` first. Related: [[vehicle-4runner]]. The CAN firmware and the obdtest tester are in `main`; the stash from 2026-12-08 was dropped on 2026-12-17, a copy is on the local branch `stash/can-obd-twai`.

2026-12-19: a newly bought GY-230 (R2 removed) on the display passed the bench test against the XIAO tester (100 Ω across the bench bus): the display's loopback self-test 20/20, and frames both ways get ACKed (each side's tx error counter falls). So not every GY-230 is a copy — bench-test each board this way before trusting it. Bench gotchas: with only two nodes, one must be in normal mode (ACKing) or every frame ends in an error flag and counts as a bus error on both; and the bench bus needs one terminator (60–120 Ω) or the loopback fails with thousands of arbitration losses.
