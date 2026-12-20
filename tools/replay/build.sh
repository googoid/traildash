#!/bin/sh
# Builds the IMU replay tool (see imu_replay.cpp) with the firmware's own tilt filter.
set -e
cd "$(dirname "$0")/../.."
mkdir -p .pio/test
c++ -std=c++17 -O2 -Wall -Itools/test/host -Isrc -Ishared \
  src/settings.cpp src/tilt.cpp tools/replay/imu_replay.cpp -o .pio/test/imu_replay
echo ".pio/test/imu_replay <imu.bin> > angles.csv"
