// Distances, fuel use and the car-vs-GPS speed comparison, from the car's (OBD) speed, the
// phone's GPS speed and the mass airflow. Pure C++ (no Arduino): tools/test/trip_test.cpp
// replays drives through it on the PC.
#pragma once
#include <stdint.h>
#include "config.h"
#include "ui.h"   // NavState

namespace trip {

// A tick never counts for more than this. A short stall (the display paused for a flash write)
// still counts in full at the speed held; but a speed reading is trusted for NAV_STALE_MS only,
// so a longer gap between ticks says nothing about how far the car went, and the rest is dropped.
constexpr float MAX_STEP_S = NAV_STALE_MS * 1e-3f;

// One control tick (~50 Hz). "Live" means a fresh value, not just a connection.
struct Input {
  float dt = 0;            // seconds since the previous tick (counted up to MAX_STEP_S)
  // car (OBD)
  bool obdSpeed = false;   // the car's speed is live
  float obdKmh = 0;        // as the car reports it (uncorrected)
  float speedCorrPct = 0;  // cfg.speedCorrPct
  bool maf = false;        // the mass airflow is live
  float mafGs = 0;         // g/s
  float rpm = 0;           // 0 = engine stopped (no fuel then, whatever the airflow says)
  uint8_t fuel = 0;        // FuelType
  // phone (GPS)
  bool phone = false;      // connected
  bool gpsSpeed = false;   // a fresh fix with a valid speed
  float gpsMs = 0;         // m/s
  float gpsAccMs = -1;     // speed accuracy, m/s; < 0 = unknown
};

// What accumulates; kept on the SD card (except the comparison) and reset by the user.
struct Totals {
  double tripKm = 0, tripBKm = 0, odoKm = 0;   // the car's corrected speed only
  float maxKmh = 0;
  double fuelL = 0, fuelKm = 0;                // fuel used, and distance while it was measured
  double cmpObdKm = 0, cmpGpsKm = 0;           // while both speeds were live and fast enough
};

struct Output {
  uint8_t nav = NAV_NO_PHONE;   // NavState: where the shown speed comes from
  uint8_t gps = NAV_NO_PHONE;   // the phone's GPS whatever the car does: NAV_NO_PHONE, NAV_NO_FIX, NAV_LIVE
  float speedKmh = -1;          // shown speed; < 0 = none
  float carKmh = 0;             // corrected car speed (valid with in.obdSpeed)
  float obdKmh = -1, gpsKmh = -1;          // both sources for the comparison screen; < 0 = none
  float fuelLph = -999, fuelL100 = -999;   // -999 = not available
};

class Computer {
 public:
  Output step(const Input& in, Totals& totals);
 private:
  float lph = -1;    // smoothed fuel flow, < 0 = none
  float kmhS = 0;    // speed smoothed like the fuel flow, so their ratio is steady
};

// Comparison screen: how far the (corrected) car speed is off, and the correction that
// would fix it, in %. False until enough distance is collected.
bool comparison(const Totals& totals, float speedCorrPct, float& offPct, float& suggestPct);

}  // namespace trip
