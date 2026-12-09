---
name: lpg-consumption-baseline
description: "The 4Runner's real LPG use from 22 logged tanks: 25.4 L/100 km long-term; tank fills up to ~79 L"
metadata:
  type: project
---

From the user's own fuel sheet (22 LPG fill-ups, read 2026-12-09, before the app's car log existed):

- **25.4 L/100 km long-term** (1516 L over 5961 km). Single tanks 17.7–32.4. Highway ~22.4, mixed ~26,
  city ~28.9, off/on road ~28.1 L/100 km.
- Method in the sheet: drive until the LPG runs out (first low-gas beep, then "empty"), fill up, litres ÷ km
  driven on that tank. Fills 47–79 L, average 69 L, ~270 km per tank; the beep comes 0–40 miles before empty.
- The car's odometer / trip meter reads miles (US-market 4Runner); the sheet converts with ×1.6
  (not 1.609, so its L/100 km read ~0.6 % high). The user won't use the car's odometer for the app
  (2026-12-09): fill-ups take their km from TrailDash's own odometer, which starts at 0.
- Not imported into the app's car log: the user chose to start the log fresh (2026-12-09). The sheet
  stays a reference only, so the app's long-term figure starts from its own first fill-up.
- Price went from ~170–180 AMD/L to ~240–250 AMD/L over those fills; ~53 AMD/km overall.

**Why:** the reference to check TrailDash's MAF fuel estimate (`fuel = lpg`, 530 g/L) against.
**How to apply:** after a few hundred km with the LPG setting, compare trip B's average with ~25 L/100 km and
adjust FUEL_LPG_G_PER_L / AFR if it's far off. See [[vehicle-4runner]].
