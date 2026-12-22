#!/bin/sh
# Host-side unit tests (macOS / Linux).
#
# The C++ tests are built with AddressSanitizer and UBSan: reading or writing out of bounds and
# undefined behaviour stop a test even where its asserts would pass. TRAILDASH_SANITIZE=0 builds
# without them (a compiler that lacks them). CXX picks the compiler.
set -e
cd "$(dirname "$0")/../.."
out=.pio/test
mkdir -p $out
CXX=${CXX:-c++}
sanitize="-g -fsanitize=address,undefined -fno-sanitize-recover=undefined"
[ "${TRAILDASH_SANITIZE:-1}" != 0 ] || sanitize=
flags="-std=c++17 -O2 -Wall -Wextra $sanitize -Itools/test/host -Itools/replay -Isrc -Ishared"

# build <test> [firmware sources from src/, without .cpp]: tools/test/<test>.cpp with those.
# $extra holds flags for this one test.
build() {
  name=$1; shift
  sources=
  for s in "$@"; do sources="$sources src/$s.cpp"; done
  # shellcheck disable=SC2086
  $CXX $flags $extra $sources tools/test/$name.cpp -o $out/$name
  extra=
}
# the same, and run it
check() { build "$@"; $out/$1; }
extra=

check ecoflow_test
check settings_test settings
extra=-Wno-unused-function check ui_test gfx ui menu settings fonts
extra='-DTRAILDASH_SD_MOUNT="."' check storage_test settings storage
check sensors_test settings sensors remote tilt
check air_test settings air
check menu_test menu
check trip_test trip
check health_test
check vehicle_test
check obd_test obd_proto
check pairing_test pairing
extra='-DTRAILDASH_SD_MOUNT="."' check ota_test settings storage ota
extra='-DTRAILDASH_SD_MOUNT="."' check files_test files
# what a frame shows and the drive log's rows, from the vehicle state
check ui_state_test ui_state drive_log obd_proto trip
# the link's UUIDs and numbers: the firmware's headers against the app's Swift sources
check protocol_test settings
# random input for everything that parses bytes from outside (see fuzz_test.cpp)
extra='-DTRAILDASH_SD_MOUNT="."' check fuzz_test settings pairing obd_proto ota files remote air

# The replay tools (tools/replay), built like the tests into a directory of their own: the
# ones a developer built with tools/replay/build.sh stay as they are.
CXX=$CXX CXXFLAGS=$sanitize tools/replay/build.sh $out/checked >/dev/null
# IMU recording: what the filter gave while recording = what the replay tool gives from the file
build replay_test settings tilt
$out/replay_test $out/imu_test.bin $out/imu_live.csv
$out/checked/imu_replay $out/imu_test.bin > $out/imu_replay.csv 2>/dev/null
cmp $out/imu_live.csv $out/imu_replay.csv
# Bus capture replay (tools/replay/can_replay.cpp): the sample gives the values written beside it,
# and lines that are no frames fail it. A real capture from the car is replayed too when given:
#   TRAILDASH_CAN_CAPTURE=/path/to/can.txt tools/test/run.sh
$out/checked/can_replay tools/test/data/can_sample.txt 2>/dev/null | cmp - tools/test/data/can_sample.csv
# the same over parts of a log recorded in the car (every lever position and gear, three power-ups)
$out/checked/can_replay tools/test/data/can_drive.txt 2>/dev/null | cmp - tools/test/data/can_drive.csv
for bad in '1.0 3D0 9 00' '1.0 3D 1 00' '1.0 3D0 2 00' '1.0 3D0 1 0G' 'x 3D0 1 00' '1.0 3D0 1 00 11'; do
  if printf '0.5 3D0 1 00\n%s\n' "$bad" | $out/checked/can_replay /dev/stdin >/dev/null 2>&1; then
    echo "can_replay accepted: $bad" >&2; exit 1
  fi
done
if [ -n "${TRAILDASH_CAN_CAPTURE:-}" ]; then
  $out/checked/can_replay "$TRAILDASH_CAN_CAPTURE" >/dev/null
fi
echo "bus capture replay tests passed"

# ---- the app's logic (Swift)
# swift_check <test> <app sources from ios/TrailDashLink, without .swift>; $target for swiftc -target
swift_check() {
  name=$1; shift
  sources=
  for s in "$@"; do sources="$sources ios/TrailDashLink/$s.swift"; done
  # shellcheck disable=SC2086
  swiftc -module-cache-path $out/ModuleCache $target $sources tools/test/$name.swift -o $out/$name
  target=
  $out/$name
}
target=
if command -v swiftc >/dev/null; then
  swift_check level_test DeviceConfig AirStatus
  swift_check odometer_test Odometer
  swift_check link_test LinkPolicy
  swift_check config_sync_test DeviceConfig ConfigSync ReadWaiters
  swift_check files_swift_test FileTransfer
  if [ "$(uname)" = Darwin ]; then   # CryptoKit; the car log models need SwiftData
    swift_check pairing_swift_test Pairing
    target="-target $(uname -m)-apple-macos14" \
      swift_check carlog_test FuelStats CarLog CarLogCSV ServiceReminders
  else
    echo "Skipping iOS pairing and car log tests (CryptoKit / SwiftData unavailable)"
  fi
else
  echo "Skipping iOS tests (swiftc unavailable)"
fi
