// Remote IMU: when to set the sensor up again. Pure C++ (tools/test/sensors_test.cpp).
//
// A read can fail (loose wire, bus stuck) or "succeed" with nothing in it: after a brown-out
// the MPU is back in sleep mode with its registers reset, and every value reads zero. Either
// one, for IMU_HEALTH_LIMIT reads in a row, means the sensor needs its set-up again.
#pragma once
#include <stdint.h>

#define IMU_HEALTH_LIMIT 25   // 100 ms at 250 Hz: well before TrailDash calls the sensor lost

// An awake sensor always measures gravity: all three accelerometer words zero = asleep.
inline bool imuAsleep(int16_t ax, int16_t ay, int16_t az) { return !ax && !ay && !az; }

struct ImuHealth {
  uint32_t failed = 0;    // reads that failed or came back empty
  uint32_t reinits = 0;   // times the sensor was set up again
  // After every read: true = set the sensor up again now (and again after another
  // IMU_HEALTH_LIMIT bad reads if that didn't help).
  bool onRead(bool good) {
    if (good) { run = 0; return false; }
    failed++;
    if (++run < IMU_HEALTH_LIMIT) return false;
    run = 0;
    reinits++;
    return true;
  }

 private:
  int run = 0;
};
