// Trips, fuel use and the speed comparison (src/trip.cpp), replayed tick by tick.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include "config.h"
#include "settings.h"
#include "odo_notify.h"
#include "trip.h"

static const float DT = 0.02f;   // the control tick
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

static trip::Input car(float kmh) {
  trip::Input in;
  in.dt = DT;
  in.obdSpeed = true;
  in.obdKmh = kmh;
  return in;
}
static trip::Input withGps(trip::Input in, float kmh, float accMs = 0.3f) {
  in.phone = true;
  in.gpsSpeed = true;
  in.gpsMs = kmh / 3.6f;
  in.gpsAccMs = accMs;
  return in;
}
static trip::Output run(trip::Computer& c, trip::Totals& t, const trip::Input& in, float seconds) {
  trip::Output o;
  for (int i = 0, n = (int)lroundf(seconds / DT); i < n; i++) o = c.step(in, t);
  return o;
}

// An hour at 60 km/h is 60 km on both trips and the odometer; a stop adds nothing.
static void distances() {
  trip::Computer c;
  trip::Totals t;
  trip::Output o = run(c, t, car(60), 3600);
  assert(o.nav == NAV_OBD && near(o.speedKmh, 60, 1e-3));
  assert(near(t.tripKm, 60, 0.01) && near(t.tripBKm, 60, 0.01) && near(t.odoKm, 60, 0.01));
  assert(near(t.maxKmh, 60, 1e-3));
  run(c, t, car(0), 600);
  assert(near(t.tripKm, 60, 0.01) && near(t.maxKmh, 60, 1e-3));

  // a long trip keeps counting (a float would stall): 5000 km, then one more hour at 30 km/h
  t.tripKm = t.odoKm = 5000;
  run(c, t, car(30), 3600);
  assert(near(t.tripKm, 5030, 0.01) && near(t.odoKm, 5030, 0.01));

  // one long tick (the task stalled) still counts the distance at the held speed
  trip::Totals s;
  trip::Input in = car(90);
  in.dt = 2;
  c.step(in, s);
  assert(near(s.tripKm, 0.05, 1e-6));
  in.dt = -1;   // never backwards
  c.step(in, s);
  assert(near(s.tripKm, 0.05, 1e-6));
}

// The correction scales the car's speed everywhere except in the comparison's own sums.
static void correction() {
  trip::Computer c;
  trip::Totals t;
  trip::Input in = withGps(car(100), 105);
  in.speedCorrPct = 5;
  trip::Output o = run(c, t, in, 360);
  assert(near(o.carKmh, 105, 1e-3) && near(o.speedKmh, 105, 1e-3) && near(o.obdKmh, 105, 1e-3));
  assert(near(t.tripKm, 10.5, 0.01) && near(t.maxKmh, 105, 1e-3));
  assert(near(t.cmpObdKm, 10, 0.01) && near(t.cmpGpsKm, 10.5, 0.01));
  float off, suggest;
  assert(trip::comparison(t, 5, off, suggest));
  assert(near(off, 0, 0.01) && near(suggest, 5, 0.01));   // already right, and 5 % is what makes it so
  assert(trip::comparison(t, 0, off, suggest));
  assert(near(off, -4.76, 0.01) && near(suggest, 5, 0.01));
}

// Source changes: the car wins, GPS is shown without counting, nothing without both.
static void sources() {
  trip::Computer c;
  trip::Totals t;
  trip::Input gpsOnly = withGps(trip::Input(), 50);
  gpsOnly.dt = DT;
  trip::Output o = run(c, t, gpsOnly, 60);
  assert(o.nav == NAV_LIVE && near(o.speedKmh, 50, 1e-3) && o.obdKmh < 0 && near(o.gpsKmh, 50, 1e-3));
  assert(t.tripKm == 0 && t.odoKm == 0 && t.maxKmh == 0 && t.cmpGpsKm == 0);

  gpsOnly.gpsMs = 1.5f / 3.6f;   // parked: GPS jitter reads as standing still
  o = c.step(gpsOnly, t);
  assert(o.speedKmh == 0 && o.gpsKmh == 0);

  trip::Input noFix;
  noFix.dt = DT;
  noFix.phone = true;
  o = c.step(noFix, t);
  assert(o.nav == NAV_NO_FIX && o.gps == NAV_NO_FIX && o.speedKmh < 0 && o.gpsKmh < 0);
  noFix.phone = false;
  noFix.gpsSpeed = true;   // a fix that outlived the connection is not used
  noFix.gpsMs = 20;
  o = c.step(noFix, t);
  assert(o.nav == NAV_NO_PHONE && o.gps == NAV_NO_PHONE && o.speedKmh < 0 && o.gpsKmh < 0);

  o = run(c, t, withGps(car(40), 41), 90);   // the car takes over
  assert(o.nav == NAV_OBD && near(o.speedKmh, 40, 1e-3) && near(t.tripKm, 1, 0.001));
  // ... and the phone's state is still reported by itself, whatever supplies the speed
  assert(o.gps == NAV_LIVE);
  assert(c.step(car(40), t).gps == NAV_NO_PHONE && c.step(car(40), t).nav == NAV_OBD);
}

// The comparison only collects while both speeds are fast and the fix is accurate.
static void comparing() {
  trip::Computer c;
  trip::Totals t;
  float off, suggest;
  run(c, t, withGps(car(60), 60), 20);
  assert(!trip::comparison(t, 0, off, suggest));   // 0.33 km: not enough yet

  const double obd = t.cmpObdKm, gps = t.cmpGpsKm;
  run(c, t, withGps(car(60), 10), 60);            // GPS lagging far behind after a stop
  run(c, t, withGps(car(10), 60), 60);            // and the other way round
  run(c, t, withGps(car(60), 60, 2.0f), 60);      // poor speed accuracy
  run(c, t, withGps(car(60), 60, -1), 60);        // unknown accuracy
  run(c, t, car(60), 60);                         // no phone
  assert(t.cmpObdKm == obd && t.cmpGpsKm == gps);

  run(c, t, withGps(car(60), 63), 600);
  assert(trip::comparison(t, 0, off, suggest));
  assert(near(suggest, 5, 0.2) && near(off, -4.76, 0.2));
  t.cmpObdKm = t.cmpGpsKm = 0;   // the user's reset
  assert(!trip::comparison(t, 0, off, suggest));
}

// Fuel: litres from the airflow, average over the distance driven while it was measured.
static void fuel() {
  trip::Computer c;
  trip::Totals t;
  trip::Input in = car(90);
  in.maf = true;
  in.rpm = 2000;
  in.fuel = FUEL_LPG;
  in.mafGs = 15.5f * 530.f * 20.f / 3600.f;   // exactly 20 L/h of LPG
  trip::Output o = run(c, t, in, 3600);
  assert(near(t.fuelL, 20, 0.01) && near(t.fuelKm, 90, 0.01));
  assert(near(o.fuelLph, 20, 0.01) && near(o.fuelL100, 22.22, 0.02));

  in.fuel = FUEL_PETROL;   // the same air burns less petrol by volume
  trip::Totals p;
  trip::Computer cp;
  o = run(cp, p, in, 3600);
  assert(near(p.fuelL, 20 * (15.5 * 530) / (14.7 * 745), 0.01));

  // idling: fuel is used, no distance, no L/100 km
  in = car(0);
  in.maf = true;
  in.rpm = 700;
  in.mafGs = 15.5f * 530.f * 2.f / 3600.f;
  in.fuel = FUEL_LPG;
  o = run(c, t, in, 1800);
  assert(near(t.fuelL, 21, 0.01) && near(t.fuelKm, 90, 0.01));
  assert(near(o.fuelLph, 2, 0.01) && o.fuelL100 < -900);

  // engine stopped with the ignition on: the sensor's idle reading is not fuel
  in.rpm = 0;
  o = run(c, t, in, 600);
  assert(near(t.fuelL, 21, 0.01) && near(o.fuelLph, 0, 0.01));

  // airflow lost: no reading, and no ramp from the old one when it returns
  in.maf = false;
  o = c.step(in, t);
  assert(o.fuelLph < -900 && o.fuelL100 < -900);
  in = car(90);
  in.maf = true;
  in.rpm = 2000;
  in.fuel = FUEL_LPG;
  in.mafGs = 15.5f * 530.f * 10.f / 3600.f;
  o = c.step(in, t);
  assert(near(o.fuelLph, 10, 0.01));

  // fuel measured without a speed (GPS only): litres count, kilometres don't
  trip::Totals g;
  trip::Computer cg;
  in.obdSpeed = false;
  run(cg, g, in, 360);
  assert(near(g.fuelL, 1, 0.001) && g.fuelKm == 0 && g.tripKm == 0);
}

// After a stall one tick reports a long time: it counts for MAX_STEP_S at most, everywhere.
static void stalls() {
  trip::Computer c;
  trip::Totals t;
  trip::Input in = withGps(car(90), 90);
  in.maf = true;
  in.mafGs = 20;
  in.rpm = 2000;
  run(c, t, in, 10);
  const trip::Totals before = t;
  trip::Input late = in;
  late.dt = 60;   // a minute without a tick
  c.step(late, t);
  const double km = 90. * trip::MAX_STEP_S / 3600.;
  assert(near(t.tripKm - before.tripKm, km, 1e-6) && near(t.tripBKm - before.tripBKm, km, 1e-6));
  assert(near(t.odoKm - before.odoKm, km, 1e-6) && near(t.fuelKm - before.fuelKm, km, 1e-6));
  assert(near(t.cmpObdKm - before.cmpObdKm, km, 1e-6) && near(t.cmpGpsKm - before.cmpGpsKm, km, 1e-6));
  const double litresPerS = (before.fuelL) / 10.;
  assert(near(t.fuelL - before.fuelL, litresPerS * trip::MAX_STEP_S, 1e-6));
  // time running backwards or missing counts as nothing
  const trip::Totals held = t;
  for (float bad : {-5.f, 0.f, NAN}) {
    late.dt = bad;
    c.step(late, t);
    assert(t.tripKm == held.tripKm && t.odoKm == held.odoKm && t.fuelL == held.fuelL && t.cmpGpsKm == held.cmpGpsKm);
  }
}

// When the phone is told the odometer (src/odo_notify.h).
static void odometerNotifications() {
  OdoNotifier n;
  uint32_t now = 1000;
  assert(!n.due(0, false, false, now));            // nobody listening
  assert(!n.due(0, false, true, now));             // start-up: the card isn't read yet, 0 is not the odometer
  assert(n.due(248890.4, true, true, now));        // the first value at once
  assert(!n.due(248890.4, true, true, now += 60000));   // parked: nothing more, however long
  assert(!n.due(248890.44, true, true, now += 60000));  // the reported tenth didn't move
  assert(n.due(248890.5, true, true, now));
  // driving at 100 km/h: a new tenth every 3.6 s, told every 10 s at most
  int told = 0;
  double km = 248890.5;
  for (int ms = 0; ms < 600000; ms += 20) {
    km += 100. / 3600. * 0.02;
    if (n.due(km, true, true, now += 20)) told++;
  }
  assert(told >= 58 && told <= 60);
  // the phone goes and comes back (or a locked one proves its key): it gets the value as it is
  assert(!n.due(km, true, false, now += 20));
  assert(n.due(km, true, true, now += 20));
  assert(!n.due(km, true, true, now += 20));
  // the app set the odometer back: that is a change like any other
  assert(n.due(1000, true, true, now += OdoNotifier::MIN_INTERVAL_MS));
  // the clock wrapping doesn't stop it
  OdoNotifier w;
  uint32_t t = UINT32_MAX - 5000;
  assert(w.due(1, true, true, t));
  assert(!w.due(1.1, true, true, t += 9000));      // 9 s later, past the wrap
  assert(w.due(1.1, true, true, t += 1000));
}

int main() {
  odometerNotifications();
  stalls();
  distances();
  correction();
  sources();
  comparing();
  fuel();
  std::puts("trip tests passed");
}
