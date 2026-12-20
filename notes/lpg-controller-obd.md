---
name: lpg-controller-obd
description: "The car's LPG controller is a second OBD tester on the bus: polls 7DF 01 09 (LTFT bank 2) ~5-7/s, always"
metadata:
  type: project
---

Seen 2026-12-20 in a listen-only sniff in the car (display sending nothing): `7DF 02 01 09` requests and `7E8 03 41 09 ..` replies, 14–21 per 3 s, from the LPG system's controller (user-confirmed), which reads the petrol ECU's fuel trims.

**Why:** with TrailDash sending too (`can_listen = 0`), it periodically showed CAN BUS ERROR: 5 failed sends in a row (last error "bit error, transmitting"), then a 30 s send pause. Likely collisions with the LPG controller — same ID 7DF during discovery (data differs → bit error), and 7DF out-arbitrating 7E0 later; sends are single-shot, so each collision counts as a failure. Not the transceiver ([[gy230-can-modules]]).
**How to apply:** expect a second tester on this bus. In normal mode: discover on 7E0 instead of 7DF, and retry a failed send once after a short random delay before counting it toward the backoff. In listen-only the LPG's requests give LTFT bank 2 for free. Related: [[vehicle-4runner]], [[lpg-consumption-baseline]].
