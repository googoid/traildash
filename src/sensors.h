#pragma once
#include <stdint.h>

// ---------------- IMU sample (from the remote IMU, see remote.h) ----------------
struct ImuSample {
  float ax, ay, az;   // g, sensor frame
  float gx, gy, gz;   // deg/s, sensor frame
};

// ---------------- GT911 touch ----------------
struct TouchPoint {
  bool down;
  int16_t x, y;
  bool canceled = false;  // discard the entire gesture, including any pending tap
};

namespace touch {
bool begin();
TouchPoint read();
}

// Called every control tick, including when the sensor is lost or sound is muted.
void updateTiltAlarm(float roll, float pitch, bool sensorOk, bool leveling, uint32_t now);
