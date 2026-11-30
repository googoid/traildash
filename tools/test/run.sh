#!/bin/sh
# Host-side unit tests (macOS / Linux).
set -e
cd "$(dirname "$0")/../.."
mkdir -p .pio/test
c++ -std=c++17 -O2 -Wall -Isrc tools/test/ecoflow_test.cpp -o .pio/test/ecoflow_test
.pio/test/ecoflow_test
