// What the sensor task works out, and how the other tasks get it.
//
// The sensor task alone owns a Vehicle and changes it. After each tick it publishes a copy;
// the render, SD and console tasks read whole copies, so every value they use belongs to the
// same tick (and a double is never read half-written, which a 32-bit CPU would allow).
// Pure C++ apart from the lock: tools/test/vehicle_test.cpp runs it on the PC with threads.
#pragma once
#include <stdint.h>
#include "trip.h"
#include "ui.h"

#if defined(ESP_PLATFORM)
#include <freertos/FreeRTOS.h>
#else
#include <mutex>
#endif

struct Vehicle {
  // tilt (remote IMU)
  float pitch = 0, roll = 0, adapt = 0;
  float peakRollL = 0, peakRollR = 0, peakPitchUp = 0, peakPitchDn = 0;
  bool sensorOk = false;    // remote IMU live and the filter seeded
  bool leveling = false;
  bool levelSet = false;
  // screen and menu (touch)
  uint8_t screen = SCREEN_SPEED;
  float holdProgress = 0;
  bool menuOpen = false;
  int8_t menuPressed = -1;
  // speed: the car (OBD) or the phone's GPS
  uint8_t nav = NAV_NO_PHONE;
  uint8_t gps = NAV_NO_PHONE;   // the phone's GPS by itself (the speed screen shows both sources)
  const char* obdNote = nullptr;
  float speedKmh = -1;   // <0 = no fresh data
  float courseDeg = -1;  // <0 = unknown
  float maxKmh = 0;      // OBD speed only, like the trips
  // Trips A and B: distance from the car's (OBD, corrected) speed only. Doubles: added every
  // 20 ms, a float would stop counting properly past ~1000 km.
  double tripKm = 0, tripBKm = 0;
  double odoKm = 0;      // TrailDash's own odometer, never reset; the app can correct it
  // engine (OBD); < -900 = not available
  uint8_t obdState = 0;
  float rpm = -999, coolantC = -999, volts = -999, intakeC = -999, loadPct = -999;
  uint8_t gear = 0;      // 0 = unknown
  char selector = 0;     // 'N' (P or N), 'R', 'D', hold '4' '3' '2' 'L'; 0 = unknown
  float fuelLph = -999, fuelL100 = -999;
  double fuelL = 0, fuelKm = 0;   // since trip B reset (average consumption)
  // speed comparison: both sources separately, distances while both were live and moving
  float obdKmh = -1, gpsKmh = -1;
  double cmpObdKm = 0, cmpGpsKm = 0;

  trip::Totals totals() const {
    trip::Totals t;
    t.tripKm = tripKm; t.tripBKm = tripBKm; t.odoKm = odoKm; t.maxKmh = maxKmh;
    t.fuelL = fuelL; t.fuelKm = fuelKm;
    t.cmpObdKm = cmpObdKm; t.cmpGpsKm = cmpGpsKm;
    return t;
  }
  void setTotals(const trip::Totals& t) {
    tripKm = t.tripKm; tripBKm = t.tripBKm; odoKm = t.odoKm; maxKmh = t.maxKmh;
    fuelL = t.fuelL; fuelKm = t.fuelKm;
    cmpObdKm = t.cmpObdKm; cmpGpsKm = t.cmpGpsKm;
  }
};

// One writer's value, copied whole in both directions. The lock is held for the copy only
// (a spinlock with interrupts off on the device: readers of any priority, on either core).
template <typename T>
class Published {
 public:
  void publish(const T& v) { lock(); value = v; unlock(); }
  T read() { lock(); T v = value; unlock(); return v; }

 private:
  T value{};
#if defined(ESP_PLATFORM)
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  void lock() { portENTER_CRITICAL(&mux); }
  void unlock() { portEXIT_CRITICAL(&mux); }
#else
  std::mutex mux;
  void lock() { mux.lock(); }
  void unlock() { mux.unlock(); }
#endif
};
