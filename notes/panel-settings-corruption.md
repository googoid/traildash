---
name: panel-settings-corruption
description: In the car, after a swipe, the panel showed washed-out greys + ghost ticks until power-off; slide animation dropped, settings-refresh workaround kept on a branch
metadata:
  type: project
---

Symptom (2026-11, engine running): after swiping screens the image stays "a bit distorted" until a restart.
Photos: the dark-grey speed track turned pale blue, ghost copies of tick marks left of the ring, doubled
outer edge. Geometry and content were correct, so the frame buffer was fine and the panel's analog
settings were not.

Likely cause: the ST7701's 3-wire SPI shares GPIO1/2 with the SD card's CLK/CMD; only the panel CS
(EXIO3 on the TCA9554) keeps SD traffic out of its registers. A swipe saves the screen to SD within 2 s.
Car electrical noise presumably lets SD traffic through as register writes.

What was done (2026-11-30): the slide animation was dropped, at the user's request; swipes switch screens
instantly. The slide also raised the panel clock to 16.8 MHz and loaded PSRAM hard, so it was a suspect too.
A workaround that rewrites the ST7701 settings every second (bit-banged on the shared pins, then the SDMMC
pin routing restored) was written and run briefly on the device, but not adopted. It is in
the local branch `stash/panel-refresh-workaround` ("ST7701 settings refresh every second"; the stash itself was dropped on 2026-12-17). Its bit stream was checked: from an idle card it
contains no valid SD command (start bits + CRC7), and 48 trailing idle clocks end any partial frame.

**Why:** the corruption stays until power-off, so it matters if it comes back.
**How to apply:** if washed-out greys or ghosting still appear without the slide, the SD-traffic theory
holds: bring back the refresh from that branch, or fix the hardware (filter on the panel CS line, cleaner supply).
