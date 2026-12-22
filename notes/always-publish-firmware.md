---
name: always-publish-firmware
description: After every display firmware change, commit and publish it with tools/publish_firmware.sh without being asked
metadata:
  type: feedback
---

Whenever the display firmware (`src/`) changes, publish it for the phone app's update: commit the change, then run
`tools/publish_firmware.sh "<what changed>"`. The user asked on 2026-12-22 to always do this from now on.

**Why:** the display is updated from the phone (README "Firmware update from the phone"), so a change that isn't
published never reaches the device in the car.

**How to apply:** at the end of a finished firmware change, once the checks pass (`tools/test/run.sh`,
`tools/preview/check.sh`, `pio run`): commit (the script refuses a dirty tree, and that request to publish covers the
commit), publish, and report the published version. Not for half-done or experimental work; ask if unsure it's
finished. See [[firmware-server]].
