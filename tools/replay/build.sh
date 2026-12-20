#!/bin/sh
# Builds the replay tools with the firmware's own code: imu_replay (tilt filter over an IMU
# recording) and can_replay (the car's frames out of a bus capture).
set -e
cd "$(dirname "$0")/../.."
mkdir -p .pio/test
c++ -std=c++17 -O2 -Wall -Itools/test/host -Isrc -Ishared \
  src/settings.cpp src/tilt.cpp tools/replay/imu_replay.cpp -o .pio/test/imu_replay
c++ -std=c++17 -O2 -Wall -Isrc src/obd_proto.cpp tools/replay/can_replay.cpp -o .pio/test/can_replay
echo ".pio/test/imu_replay <imu.bin> > angles.csv"
echo ".pio/test/can_replay <can.txt> > values.csv"
