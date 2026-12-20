#!/bin/sh
# Host-side unit tests (macOS / Linux).
set -e
cd "$(dirname "$0")/../.."
mkdir -p .pio/test
c++ -std=c++17 -O2 -Wall -Isrc tools/test/ecoflow_test.cpp -o .pio/test/ecoflow_test
.pio/test/ecoflow_test
c++ -std=c++17 -O2 -Wall -Isrc src/settings.cpp tools/test/settings_test.cpp -o .pio/test/settings_test
.pio/test/settings_test
c++ -std=c++17 -O2 -Wall -Wno-unused-function -Isrc \
  src/gfx.cpp src/ui.cpp src/menu.cpp src/settings.cpp src/fonts.cpp tools/test/ui_test.cpp -o .pio/test/ui_test
.pio/test/ui_test
c++ -std=c++17 -O2 -Wall -Itools/test/host -Isrc -DTRAILDASH_SD_MOUNT='"."' \
  src/settings.cpp src/storage.cpp tools/test/storage_test.cpp -o .pio/test/storage_test
.pio/test/storage_test
c++ -std=c++17 -O2 -Wall -Itools/test/host -Isrc -Ishared \
  src/settings.cpp src/sensors.cpp src/remote.cpp src/tilt.cpp tools/test/sensors_test.cpp -o .pio/test/sensors_test
.pio/test/sensors_test
# IMU recording: what the filter gave while recording = what the replay tool gives from the file
c++ -std=c++17 -O2 -Wall -Itools/test/host -Itools/replay -Isrc -Ishared \
  src/settings.cpp src/tilt.cpp tools/test/replay_test.cpp -o .pio/test/replay_test
.pio/test/replay_test .pio/test/imu_test.bin .pio/test/imu_live.csv
tools/replay/build.sh >/dev/null
.pio/test/imu_replay .pio/test/imu_test.bin > .pio/test/imu_replay.csv 2>/dev/null
cmp .pio/test/imu_live.csv .pio/test/imu_replay.csv
c++ -std=c++17 -O2 -Wall -Itools/test/host -Isrc -Ishared \
  src/settings.cpp src/air.cpp tools/test/air_test.cpp -o .pio/test/air_test
.pio/test/air_test
c++ -std=c++17 -O2 -Wall -Isrc src/menu.cpp tools/test/menu_test.cpp -o .pio/test/menu_test
.pio/test/menu_test
c++ -std=c++17 -O2 -Wall -Isrc src/trip.cpp tools/test/trip_test.cpp -o .pio/test/trip_test
.pio/test/trip_test
c++ -std=c++17 -O2 -Wall -Isrc tools/test/vehicle_test.cpp -o .pio/test/vehicle_test
.pio/test/vehicle_test
c++ -std=c++17 -O2 -Wall -Isrc src/obd_proto.cpp tools/test/obd_test.cpp -o .pio/test/obd_test
.pio/test/obd_test
c++ -std=c++17 -O2 -Wall -Isrc src/pairing.cpp tools/test/pairing_test.cpp -o .pio/test/pairing_test
.pio/test/pairing_test
c++ -std=c++17 -O2 -Wall -Itools/test/host -Isrc -DTRAILDASH_SD_MOUNT='"."' \
  src/settings.cpp src/storage.cpp src/ota.cpp tools/test/ota_test.cpp -o .pio/test/ota_test
.pio/test/ota_test
if command -v swiftc >/dev/null; then
  swiftc -module-cache-path .pio/test/ModuleCache ios/TrailDashLink/DeviceConfig.swift \
    ios/TrailDashLink/AirStatus.swift tools/test/level_test.swift -o .pio/test/level_test
  .pio/test/level_test
  if [ "$(uname)" = Darwin ]; then   # CryptoKit; the car log models need SwiftData
    swiftc -module-cache-path .pio/test/ModuleCache ios/TrailDashLink/Pairing.swift tools/test/pairing_test.swift \
      -o .pio/test/pairing_swift_test
    .pio/test/pairing_swift_test
    swiftc -module-cache-path .pio/test/ModuleCache -target "$(uname -m)-apple-macos14" \
      ios/TrailDashLink/FuelStats.swift ios/TrailDashLink/CarLog.swift ios/TrailDashLink/CarLogCSV.swift \
      ios/TrailDashLink/ServiceReminders.swift tools/test/carlog_test.swift -o .pio/test/carlog_test
    .pio/test/carlog_test
  else
    echo "Skipping iOS pairing and car log tests (CryptoKit / SwiftData unavailable)"
  fi
else
  echo "Skipping iOS level tests (swiftc unavailable)"
fi
