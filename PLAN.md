# TrailDash improvement plan

Baseline for the review is `bffb8a3`. Work in small changes with a regression test for
each reproduced failure. A checked item means the implementation and its local checks
passed. Hardware validation is tracked separately. After each completed step, run
the relevant checks and make a separate local commit with the implementation,
its tests and the updated checklist. Explain why the change is needed.

## 1. Protect calibration and controls

- [x] Cancel Set Level on disconnect, stale samples or timeout. Discard old samples,
  keep the previous mount and require a new request after reconnection. Replay the
  interrupted calibration with the sensor returning at 30° and verify it still reads 30°.
- [x] Report the outcome over BLE. The iPhone must show an error on interruption,
  failed status reads or timeout, including when an older level reference exists.
  Keep the existing settings keys for older clients.
- [x] Cancel a pending touch gesture after I²C failures. A stale press must
  never become a tap, swipe, trip reset or calibration. Muting during a chirp must
  turn off the buzzer on the next control tick.
- [x] Clarify the calibration gesture and default CAN behavior in the quick start.
- [x] Validate the configured forward axis and stationary sample window before
  replacing a mount: Set Level is refused (previous mount kept, reason on the display
  and in the app) when the samples spread, the gravity direction drifts, the car has
  speed, or `remote_forward` points up or down.
- [ ] Tune the Set Level motion limits (`TILT_LEVEL_*`) against recorded stationary
  and moving data; they are first values. Needs the IMU recording of section 3.

## 2. Constrain device changes and protect stored data

- [x] Parse complete, finite values. Keep listen-only enabled for malformed CAN
  settings. Test blank, mistyped, non-finite and boundary values. Restrict BLE writes
  to documented app settings and validate odometer corrections separately.
- [x] Add physical enrollment for the phone and the sensors (hold the air screen:
  a one-minute pairing window). The phone proves a key on every connection, the IMU
  and air boards are pinned by address, each kind only to its own characteristic.
  The pairing lives on the SD card, so nothing is written to flash; serial `W` or
  deleting the files resets it. Host tests cover the window, proofs, replays, the
  stored form and both ends' proof for one key. Bench check below.
- [x] Keep intrusive CAN diagnostics in the bench build (`pio run -e bench`): the
  loopback self-test and `obd_probe`. Listen-only stays the default; the raw
  `can.txt` log is its own setting (`can_log`, off by default, only while listening).
  `obdproto::canPlan` decides and is host-tested for every combination.
- [x] Create drive logs exclusively. A host test corrupts the latest state, recovers
  log 7 and creates log 10 while preserving the contents of logs 8 and 9.
- [x] Save trip and peak resets, odometer corrections and log numbers on the next
  SD cycle. Retry failed state writes after two seconds. Test a second reset
  during a save, an unavailable directory and timer wraparound.
- [x] Stage and sync settings before replacing config.txt. Test interrupted writes,
  both sides of the rename, failed staging and deliberate deletion for defaults.
- [x] Retry failed SD config and level saves after two seconds. Preserve the
  slider debounce and let newer changes supersede pending values.
- [x] Check log writes, flushes, syncs and closes. Stop a failed drive log,
  warn on screen and report SD errors since boot through serial `v`. Test a
  file size limit, missing directory and startup without a mounted card.
- [x] Show SD errors since boot when iPhone device settings refresh. Treat a
  missing `sd_error` key on older firmware as no reported error.

## 3. Make runtime state and measurements consistent

- [x] Move the serial console out of the 250 Hz loop into its own low-priority
  task. Its resets, Set Level and screen changes are queued for the sensor task.
  Watch the sensor and render tasks with the task watchdog.
- [x] Give the sensor task ownership of vehicle state (`vehicle.h`). It publishes a
  whole copy after every tick; rendering, storage and the console read copies, the
  phone gets its status from the sensor task as before. A toast's text and time
  change together. One tick counts for at most `NAV_STALE_MS` of distance and fuel.
  Host tests read from three threads while one publishes, and replay a stalled tick.
- [x] Rebuild affected normal and danger backgrounds after live threshold changes.
  Flush the new pixels and invalidate both frame buffers' strip hashes. Host tests
  compare live roll, pitch and redline changes against a fresh boot.
- [x] Skip presentation on DMA failure. Invalidate the affected buffer and redraw
  every strip on retry, even if the requested image reverts. Exercise both caches
  with simulated failures on the host.
- [x] Extract trip, fuel and speed comparison calculations into host-testable C++
  (`trip.cpp`). Require both speeds above the threshold. Replay stops, source
  changes, GPS lag, long trips, fuel switches and resets.
- [x] Treat an EcoFlow advertisement ending at the serial number as having no
  charge reading. Test the lengths immediately before and after the charge byte.
- [x] Track EcoFlow charge measurements by source and age. Test EMS loss with
  continuing PD packets, invalid fields, rapid reconnect, switching units and
  clock wraparound. Keep the same unit's advertised charge for up to two minutes.
- [x] Check sensor initialization (the remote reads its settings back), recover from
  repeated read failures and from a sensor asleep after a brown-out (set up again
  within 100 ms, missed samples show as a gap in the numbering), and count timing
  gaps on both ends (remote status, serial `i`). Opt-in binary IMU recording
  (`imu_log`, `/incl/imu.bin`) and `tools/replay`, which runs the firmware's filter
  over it. The host tests replay a recorded session to identical angles.
- [x] Validate OBD response lengths and deadlines, reset stale values on rediscovery
  and isolate Toyota decoding (`obd_proto.cpp`). Host tests feed it frames: the
  4Runner's PID list and the recorded lever values, short, foreign and lost frames,
  endless "response pending". Count requests and receive-queue losses (serial `n`,
  `obd.txt`). The log buffers are rings read outside the critical section.
- [x] Replay a raw `probe.txt` / `can.txt` capture from the car through the OBD
  tests. `tools/replay/can_replay.cpp` runs the firmware's decoding over a
  `can.txt`. A listen-only log of five drives (1.68 million frames) went through
  it: no malformed line, no speed or rpm frame left undecoded, every lever
  position seen except L, each gear with its own rpm-per-km/h ratio. 5 s around
  the first appearance of each lever position and gear are in
  `tools/test/data/can_drive.txt` with the values they give; the whole log is
  not in the repository (`TRAILDASH_CAN_CAPTURE=<file> tools/test/run.sh`
  replays one). The replay starts fresh at each power-up line. Not replayed:
  a `probe.txt` (mode-21 replies), and the distance was not compared with the
  trip counters.
- [x] Handle failed task, display and buffer initialization (`health.h`): the rest
  starts anyway; without a display the render task is not started and the buzzer
  chirps three times; a missing part stays on the screen; without the sensor task
  the device restarts. Failures go to serial and `obd.txt`. DMA headroom, stack
  margins, the longest sensor tick, frame and SD pass, and lost samples, frames
  and log lines are sampled every 2 s: serial `m`, and a line in `obd.txt` when one
  got worse. Reading them under simultaneous load is a device check (below).

## 4. Make the iPhone log dependable

- [x] Test consumption and costs over a known set of fills, typed numbers, the CSV
  export and service due dates on the host (`tools/test/carlog_test.swift`).
- [x] Keep forms open on save failure and offer retry (the failed change is rolled
  back, what was typed stays). Show a notice on the Fuel tab when the log is kept
  on the phone only (no iCloud store, or nobody signed in). Accept an odometer of
  zero as a baseline, refuse text that is no number (also in optional fields,
  where it was saved as "empty"), and flag odometers that go down between
  fill-ups in the form, the history and the long-term figures. Host tests cover
  the numbers, the sequences and the storage notice; a failing save needs the phone.
- [x] Refresh odometer independently of GPS: the display notifies a subscribed,
  authorized phone when its odometer moved (`odo_notify.h`, at most every 10 s),
  which wakes the app whatever location permission it has; for older firmware the
  app re-reads the settings by timer as well as on GPS fixes. Skip startup
  placeholders: the display leaves `odo` out until it has read its card, and the
  app keeps its km when a device that was further says 0. The cached reading
  belongs to one device and is not shown for another, or after Forget Device.
  Host tests cover the notifier, reconnects, a second device and the poll rule.
- [x] Preserve reminders after fetch errors (a failed fetch changes nothing;
  requests are replaced in place, only those nothing asks for are removed) and
  record a km reminder as sent only after the system took it, never while
  notifications are denied. Host tests cover the plan, what is removed, denied
  permission, and an item done or already notified on another device.
- [x] Exercise disabled Bluetooth restoration, failed discovery and missing callbacks.
  Ensure old connections cannot complete actions on a new device. A peripheral
  iOS hands back while the link is switched off is let go; a failed or empty
  discovery and a set-up that doesn't finish in 10 s connect again after a pause
  instead of showing a connected device that does nothing. Every connection has
  a number: writes, reads, pairing and Set Level stop when it changed, and
  callbacks about a forgotten device are ignored. Host tests cover the rules
  (`LinkPolicy.swift`); the CoreBluetooth calls themselves need a real phone.

## 5. Automate checks and improve usability

- [x] Render all 30 previews using the firmware's 16-row strips, including the
  unreadable power unit. Run `tools/preview/check.sh` to verify the set and,
  on macOS, compare its pixels against the checked-in PNGs.
- [x] Run host tests, all three PlatformIO builds, unsigned iOS build, previews
  and Swift tests in CI. Fail CAD checks on interference or invalid solids.
  `.github/workflows/ci.yml` runs the commands of README "Checks" (the bench
  firmware too); `enclosure/check.py` fails on an invalid or split solid, an
  overlap, a broken fit rule or an open STL. Each command passes locally; the
  workflow itself has not run yet (it does on the first push). A stale
  `preview/splash.png` that no screen renders was removed, the preview check
  failed on it.
- [x] Update documentation for actual screen layouts, filter behavior, supported
  CAN modes and troubleshooting. Separate GPS source from CAN status on screen.
  The speed screen has two status lines, the car's bus and the phone's GPS,
  each with its own state; a missing phone is grey while the car's speed is
  shown. README describes the speed screen as it is and the filter with the
  forward-acceleration correction, and has a troubleshooting table;
  `docs/obd-wiring.md` lists the CAN modes. Previews re-rendered; the new look
  has not been seen on the panel.
- [ ] After the reliability work, prioritize first-run guidance, configurable screens,
  brightness profiles, trip summaries and comparison of measured LPG fills with
  estimated consumption. Keep historical reference data out of the user's log.

## Verification

The first batch passed the display firmware build, unsigned iOS simulator build,
EcoFlow tests, settings tests, simulated sensor and control tests, and Swift level
status tests. All 29 generated previews matched the checked-in pixels. The sensor
tests substitute a clock, I²C, memory allocation and preferences on the host.
The Swift tests cover status interpretation, including legacy flags. Physical BLE
callbacks and persistence across power loss still need bench testing.

- Run `tools/test/run.sh` for host regressions and `~/.platformio/penv/bin/pio run`
  from each affected firmware project. Build TrailDashLink for a generic simulator
  without signing. Use a temporary output directory for preview comparisons.
- [ ] On the bench, interrupt calibration with a saved mount and again without one.
  Confirm the display and phone agree, reconnect at an angle, retry on level ground
  and power-cycle. Repeat with and without microSD.
- [ ] Repeat drive log recovery on FAT32 with existing CSVs and a stale counter.
  Check that the new header and file number survive a power cycle. Interrupt a
  config change and verify that one complete settings file is recovered.
- [ ] On the bench, run with no card, a full card and a card removed during
  logging. Check the warnings on the display, serial `v` and a fresh iPhone
  settings read. Retry by toggling logging after recovery.
- [ ] On the device, check touch recovery, alarm mute, frame redraw, and serial
  `m` after a cold boot and with all links streaming. Keep large buffers in PSRAM.
- [ ] Inject a transfer timeout on the display bench and check that the previous
  frame remains visible until a complete new frame arrives.
- [ ] Disconnect and wake the Delta 2 while the phone and IMU are active.
  Confirm stale power, charge limits and time estimates clear on disconnect.
- [ ] Pair on the bench with the phone, IMU and air board connected and the Delta 2
  active. Power-cycle and confirm all three reconnect, in the background too. Check
  that a second phone and a second sensor board are refused, that `W` reopens the
  link, and what happens without a card.
- [ ] Confirm the watchdog never fires in normal use (level save without a card,
  background rebuilds, printing a 256 KB log over serial) and that the firmware
  revision shows at boot, in `obd.txt` and in the app.
- [ ] In the car with `can_listen = 0`: speed, rpm, gear and selector as before;
  ignition off and on again shows "--" until fresh values arrive; serial `n` after
  a drive shows few timeouts and no receive-queue losses; `obd.txt`, `probe.txt`
  and (listen mode) `can.txt` are complete.
- [ ] Verify phone background reconnect, offline saves and notifications on a real
  phone. Test CAN changes on an isolated bench before vehicle validation.
