---
name: ecoflow-delta2-ble
description: EcoFlow Delta 2 over BLE - advert carries the level, encrypted login works; link is flaky while the unit is half asleep
metadata:
  type: project
---

Learned on 2026-11-30 with the owner's Delta 2 (serial R331..., encryption type 7, advert version byte 0x13):

- The advertisement (manufacturer 0xB5B5) byte 17 after the company id is the charge level in % (confirmed: 97 % on the unit's screen). Level-only mode needs no connection and no RAM.
- The type-7 handshake from ha-ef-ble works on the ESP32 (micro-ecc secp160r1, renamed as lib/ef_uecc because NimBLE's tinycrypt has the same uECC_* names). Login reply 00 = accepted; then PD (src 02, 147 B), EMS (src 03, 55 B), BMS (20/32, 188 B), MPPT (src 05) heartbeats stream. Unanswered pings did not drop the link over 2.5 min.
- The unit's BLE is flaky when half asleep: garbled service table, failed writes, or service discovery that never returns (NimBLE waits forever -> watchdog in ecoflow.cpp). One attempt got "login refused" with the same ID that worked minutes before (code not captured).
- While the unit is connected (to TrailDash or the EcoFlow app) it stops advertising.
- RAM: a live Delta 2 link costs ~5 KB internal DMA RAM. Before 15 KB of renderer tables moved to PSRAM that starved everything (DMA 0-1 KB with OBD too, IMU link dropped); since then it streams with ~16 KB DMA free.
- Hangs seen while the unit was half asleep (task stuck in "connecting"); serial `e` now prints which step the EcoFlow task is in and for how long.

**Why:** the unit's BLE side is the unreliable part; the protocol itself is solid once it answers.
**How to apply:** when it misbehaves, wake the unit (press its power button) and read `e` / ecoflow.txt before changing code. Related: [[internal-ram-tight]]
