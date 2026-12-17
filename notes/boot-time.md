---
name: boot-time
description: Boot is ~0.5-0.6 s from app start to the first frame (was 3.9 s); what fills the panel waits, how to measure, and the esp_restart hang
metadata:
  type: project
---

Measured 2026-12-16 with serial `y` (ms since the app started; the ROM + bootloader add ~0.24 s before that):
first frame 598 ms after a power-up, ~500 ms after a software restart. Before: 3923 ms, plus a 400 ms fade.

What made it slow: a 2 s boot badge, and 1.37 s drawing all 8 static backgrounds up front. Now only the base
gradient and the first screen's background are drawn before the first frame (`ui::prepare`); the rest follow one
per frame (`ui::buildNext`, done by ~1.1 s). Order in `setup()`: BLE runs during the ST7701's 50 ms reset wait,
the gradient during its 120 ms wake-up wait, touch init (170 ms of waits) in the sensor task.

**Constraints:** BLE and NVS before the RGB panel (flash access), SD after the panel's SPI init (shared pins).
What is left is mostly the gradient (~215 ms, longer than the 120 ms wait it fills) and the SD card (65-160 ms).

**esp_restart() sometimes hangs** for ~1 s until the RTC watchdog resets the chip (reset reason 7). Seen with the
old firmware too (5 of 14 restarts), before any boot code runs; cause unknown. Once USB stayed dead until a replug,
so after a serial-triggered restart a silent port is not necessarily a boot bug. Power-up is not affected.
