// Feeds a recording (src/imu_log.h) to the tilt filter as the device did. Host only: the
// replay tool and tools/test/sensors_test.cpp share it.
#pragma once
#include <Arduino.h>   // tools/test/host: the manual clock
#include <cstdio>
#include "imu_log.h"
#include "settings.h"
#include "tilt.h"

namespace replay {

struct Result {
  size_t records = 0, samples = 0, dropped = 0;
  size_t rest = 0;      // bytes after the last whole record (a cut-off file leaves a few)
  bool valid = true;    // false: stopped at something that is no record
};

// each: called after every sample with the time and the filter's output.
template <typename Each>
Result run(const uint8_t* p, size_t n, Each&& each) {
  Result r;
  size_t at = 0;
  static imulog::Event e;
  while (at < n) {
    const int len = imulog::parse(p + at, n - at, e);
    if (len <= 0) { r.valid = len == 0; break; }
    at += (size_t)len;
    r.records++;
    testMs = e.ms;
    switch (e.type) {
      case imulog::START:
        snprintf(cfg.remoteForward, sizeof cfg.remoteForward, "%s", e.forward);
        if (e.levelStored) tilt::setMount(e.mount);
        break;
      case imulog::SAMPLES:
        for (int i = 0; i < e.count; i++) {
          tilt::update(e.sample[i], e.dt);
          r.samples++;
          each(e.ms, tilt::attitude(), tilt::seeding());
        }
        break;
      case imulog::RESEED: tilt::reseed(); break;
      case imulog::SPEED: tilt::setSpeed(e.mps, e.readingMs, e.source); break;
      case imulog::LEVEL: tilt::startLevelCalibration(); break;
      case imulog::DROPPED: r.dropped += e.dropped; break;
    }
  }
  r.rest = n - at;
  return r;
}

}  // namespace replay
