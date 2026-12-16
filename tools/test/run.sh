#!/bin/sh
# Host-side unit tests (macOS / Linux).
set -e
cd "$(dirname "$0")/../.."
mkdir -p .pio/test
c++ -std=c++17 -O2 -Wall -Isrc tools/test/ecoflow_test.cpp -o .pio/test/ecoflow_test
.pio/test/ecoflow_test
c++ -std=c++17 -O2 -Wall -Itools/test/host -Isrc -Ishared \
  src/settings.cpp src/remote.cpp src/tilt.cpp tools/test/sensors_test.cpp -o .pio/test/sensors_test
.pio/test/sensors_test
