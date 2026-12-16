#!/bin/sh
# Render into an empty directory so stale files cannot hide a missing case.
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d "${TMPDIR:-/tmp}/traildash-preview.XXXXXX")
trap 'rm -rf "$out"' EXIT
tools/preview/build.sh "$out"

for image in "$out"/*.bmp; do
  name=$(basename "$image" .bmp)
  test -f "preview/$name.png" || { echo "Missing reference for $name" >&2; exit 1; }
done

count=0
for reference in preview/*.png; do
  name=$(basename "$reference" .png)
  test -s "$out/$name.bmp" || { echo "Missing render for $name" >&2; exit 1; }
  if command -v sips >/dev/null; then
    # Compare decoded pixels, ignoring PNG compression and metadata.
    sips -s format bmp "$reference" --out "$out/reference.bmp" >/dev/null
    sips -s format bmp "$out/$name.png" --out "$out/render.bmp" >/dev/null
    cmp -s "$out/reference.bmp" "$out/render.bmp" || { echo "Pixels changed in $name" >&2; exit 1; }
  fi
  count=$((count + 1))
done
echo "$count previews rendered"
if ! command -v sips >/dev/null; then echo "Skipping pixel comparison (sips unavailable)"; fi
