// When the phone is told the odometer (ODO_CHAR_UUID in ble.h), unasked.
// Pure C++ (tools/test/trip_test.cpp).
//
// The app needs the km from the end of the drive: at the pump the display is off. It used to
// re-read the settings when its GPS fixes came, which stops with location denied; a
// notification wakes the app whatever it is allowed, and costs nothing while parked.
#pragma once
#include <math.h>
#include <stdint.h>

class OdoNotifier {
 public:
  static constexpr uint32_t MIN_INTERVAL_MS = 10000;   // at 100 km/h a new 0.1 km comes every 3.6 s

  // Each call: should `km` go out now? `listening`: a phone subscribed and may use the link.
  // Yes for the first value a listener gets, then whenever the reported value (0.1 km) moved
  // and the last one is MIN_INTERVAL_MS old. Never before the odometer is known (`valid`).
  bool due(double km, bool valid, bool listening, uint32_t now) {
    if (!listening) { told = false; return false; }   // the next listener starts with the value as it is
    if (!valid) return false;
    const long tenths = lround(km * 10.);
    if (told && (tenths == lastTenths || now - lastMs < MIN_INTERVAL_MS)) return false;
    told = true;
    lastTenths = tenths;
    lastMs = now;
    return true;
  }

 private:
  bool told = false;
  long lastTenths = 0;
  uint32_t lastMs = 0;
};
