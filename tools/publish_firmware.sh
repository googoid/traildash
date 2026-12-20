#!/bin/sh
# Build the display firmware and publish it for the phone app's firmware update
# (ios/TrailDashLink/FirmwareUpdate.swift): the image and manifest.json go to
#   <server>:/var/www/traildash/display/   served as https://<host>/traildash/display/
#
#   tools/publish_firmware.sh ["what changed"]      notes default to the last commit's subject
#
# The server is FIRMWARE_HOST in ios/Local.xcconfig (gitignored), or $TRAILDASH_FW_HOST;
# ssh goes to root@<host> unless $TRAILDASH_FW_SSH says otherwise. Uncommitted changes are
# refused (the version is the git revision; "-dirty" says nothing): set ALLOW_DIRTY=1 to publish anyway.
set -eu
cd "$(dirname "$0")/.."

host=${TRAILDASH_FW_HOST:-$(sed -n 's/^FIRMWARE_HOST *= *//p' ios/Local.xcconfig 2>/dev/null | tr -d ' \r' | tail -1)}
[ -n "$host" ] || { echo "No server: set FIRMWARE_HOST in ios/Local.xcconfig" >&2; exit 1; }
ssh_target=${TRAILDASH_FW_SSH:-root@$host}
dir=/var/www/traildash/display

version=$(git describe --always --dirty --abbrev=7)   # as tools/version.py builds it in
case $version in
  *-dirty) [ "${ALLOW_DIRTY:-}" = 1 ] || { echo "Uncommitted changes ($version). Commit first, or ALLOW_DIRTY=1." >&2; exit 1; } ;;
esac
notes=${1:-$(git log -1 --format=%s)}

"${PIO:-$HOME/.platformio/penv/bin/pio}" run
image=.pio/build/ws-s3-lcd-2_8c/firmware.bin
# the image must carry the version the manifest claims, or the app would offer it forever
grep -aq -- "$version" "$image" || { echo "$image wasn't built from $version" >&2; exit 1; }

size=$(wc -c < "$image" | tr -d ' ')
sha=$(shasum -a 256 "$image" | cut -d' ' -f1)
file=traildash-$version.bin
manifest=$(mktemp)
trap 'rm -f "$manifest"' EXIT
VERSION=$version SIZE=$size SHA=$sha FILE=$file NOTES=$notes python3 - > "$manifest" <<'PY'
import datetime, json, os
print(json.dumps({
    "version": os.environ["VERSION"],
    "size": int(os.environ["SIZE"]),
    "sha256": os.environ["SHA"],
    "file": os.environ["FILE"],
    "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    "notes": os.environ["NOTES"],
}, indent=2))
PY

# the image first, the manifest last and in one step: the app never sees one without the other
ssh "$ssh_target" "mkdir -p $dir"
scp -q "$image" "$ssh_target:$dir/$file"
scp -q "$manifest" "$ssh_target:$dir/manifest.json.new"
ssh "$ssh_target" "cd $dir && chmod 644 $file manifest.json.new && mv manifest.json.new manifest.json && ls -t traildash-*.bin | tail -n +6 | xargs -r rm -f"

echo "Published $version ($size bytes) to https://$host/traildash/display/"
curl -fsS "https://$host/traildash/display/manifest.json"
