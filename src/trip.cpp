#include "trip.h"
#include <math.h>
#include "config.h"
#include "settings.h"

namespace trip {

Output Computer::step(const Input& in, Totals& t) {
  Output o;
  const float dt = in.dt > 0 ? fminf(in.dt, MAX_STEP_S) : 0;   // (a NaN counts as 0 too)
  const bool gps = in.phone && in.gpsSpeed;
  // the car's speed, corrected (speedometer / tyre size error, measured on the speed check screen)
  o.carKmh = in.obdKmh * (1.f + in.speedCorrPct * 0.01f);
  const float gpsKmh = in.gpsMs * 3.6f;
  o.gps = gps ? NAV_LIVE : in.phone ? NAV_NO_FIX : NAV_NO_PHONE;

  if (in.obdSpeed) {
    // the car's own speed: no GPS jitter, works in tunnels
    o.nav = NAV_OBD;
    o.speedKmh = o.carKmh;
    const double km = (double)o.carKmh * dt / 3600.;
    t.tripKm += km;
    t.tripBKm += km;
    t.odoKm += km;
    if (o.carKmh > t.maxKmh) t.maxKmh = o.carKmh;
  } else if (gps) {
    o.nav = NAV_LIVE;
    o.speedKmh = gpsKmh < TRIP_MIN_KMH ? 0 : gpsKmh;   // shown, but trips and max count the car's speed only
  } else {
    o.nav = in.phone ? NAV_NO_FIX : NAV_NO_PHONE;
  }

  // speed comparison (car vs GPS)
  o.obdKmh = in.obdSpeed ? o.carKmh : -1;
  o.gpsKmh = gps ? (gpsKmh < TRIP_MIN_KMH ? 0 : gpsKmh) : -1;
  const bool accurate = in.gpsAccMs >= 0 && in.gpsAccMs * 3.6f < MAX_SPEED_ACC_KMH;
  if (in.obdSpeed && gps && accurate && in.obdKmh >= CMP_MIN_KMH && gpsKmh >= CMP_MIN_KMH) {
    // distances, not instant ratios: GPS lags ~1 s, which averages out over a drive.
    // Uncorrected, so the suggested correction doesn't depend on the one set now.
    t.cmpObdKm += (double)in.obdKmh * dt / 3600.;
    t.cmpGpsKm += (double)gpsKmh * dt / 3600.;
  }

  // fuel use from the mass airflow
  if (in.maf) {
    const float x = in.rpm > 0 ? in.mafGs * 3600.f / (fuelAfr(in.fuel) * fuelGPerL(in.fuel)) : 0;
    lph = lph < 0 ? x : lph + (x - lph) * fminf(1.f, dt / FUEL_SMOOTH_S);
    t.fuelL += (double)x * dt / 3600.;
    if (in.obdSpeed) t.fuelKm += (double)o.carKmh * dt / 3600.;
  } else {
    lph = -1;
  }
  o.fuelLph = lph >= 0 ? lph : -999;
  kmhS = in.obdSpeed ? kmhS + (o.carKmh - kmhS) * fminf(1.f, dt / FUEL_SMOOTH_S) : 0;
  o.fuelL100 = lph >= 0 && in.obdSpeed && kmhS >= 5 ? lph / kmhS * 100.f : -999;
  return o;
}

bool comparison(const Totals& t, float speedCorrPct, float& offPct, float& suggestPct) {
  if (t.cmpGpsKm < 0.5 || t.cmpObdKm <= 0.1) return false;
  offPct = (float)((t.cmpObdKm * (1. + speedCorrPct * 0.01) / t.cmpGpsKm - 1.) * 100.);
  suggestPct = (float)((t.cmpGpsKm / t.cmpObdKm - 1.) * 100.);
  return true;
}

}  // namespace trip
