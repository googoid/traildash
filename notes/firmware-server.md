---
name: firmware-server
description: Where display firmware for the phone-app update is published - host in ios/Local.xcconfig (FIRMWARE_HOST), nginx location /traildash/, tools/publish_firmware.sh
metadata:
  type: reference
---

Display firmware for the app's update (README "Firmware update from the phone") is served from the user's own
server. Its host name is `FIRMWARE_HOST` in `ios/Local.xcconfig` (gitignored: the user decided on 2026-12-20 to keep
the host out of this public repo, so don't write it into committed files). ssh as root with the user's key works.

On the server: nginx serves `https://<host>/traildash/` from `/var/www/traildash/` (a `location /traildash/` block in
`/etc/nginx/conf.d/cloud.conf`; the file before that change is `/root/cloud.conf.before-traildash`). Images and
`manifest.json` are in `/var/www/traildash/display/`.

Publish with `tools/publish_firmware.sh ["notes"]` after committing (it refuses a dirty tree). The user chose:
update check only on tap (no automatic check), paired phone + SHA-256 (no signing), image staged on the SD card and
flashed at start-up.

Related: [[ios-signing-team]] [[internal-ram-tight]] [[boot-time]]
