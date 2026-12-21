#!/bin/sh
# Builds the replay tools with the firmware's own code: imu_replay (tilt filter over an IMU
# recording) and can_replay (the car's frames out of a bus capture).
#   tools/replay/build.sh [directory]     default .pio/test; CXX and CXXFLAGS are honoured
set -e
cd "$(dirname "$0")/../.."
out=${1:-.pio/test}
mkdir -p "$out"
# shellcheck disable=SC2086
${CXX:-c++} -std=c++17 -O2 -Wall ${CXXFLAGS:-} -Itools/test/host -Isrc -Ishared \
  src/settings.cpp src/tilt.cpp tools/replay/imu_replay.cpp -o "$out/imu_replay"
# shellcheck disable=SC2086
${CXX:-c++} -std=c++17 -O2 -Wall ${CXXFLAGS:-} -Isrc src/obd_proto.cpp tools/replay/can_replay.cpp -o "$out/can_replay"
echo "$out/imu_replay <imu.bin> > angles.csv"
echo "$out/can_replay <can.txt> > values.csv"
