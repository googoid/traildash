// The published vehicle state (src/vehicle.h): readers on other threads only ever see whole
// copies of what the owner published.
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
#include "vehicle.h"

// Every field that changes while driving carries the same number in one published state.
static Vehicle state(int i) {
  Vehicle v;
  v.pitch = v.roll = v.speedKmh = v.rpm = v.fuelLph = (float)i;
  v.tripKm = v.tripBKm = v.odoKm = v.fuelL = v.fuelKm = v.cmpObdKm = v.cmpGpsKm = i;
  v.maxKmh = (float)i;
  v.screen = (uint8_t)(i % SCREEN_COUNT);
  return v;
}
static bool whole(const Vehicle& v) {
  const double i = v.tripKm;
  return v.pitch == i && v.roll == i && v.speedKmh == i && v.rpm == i && v.fuelLph == i && v.tripBKm == i &&
         v.odoKm == i && v.fuelL == i && v.fuelKm == i && v.cmpObdKm == i && v.cmpGpsKm == i && v.maxKmh == i &&
         v.screen == (int)i % SCREEN_COUNT;
}

int main() {
  // a fresh one is what the screens expect before the first tick
  Published<Vehicle> shared;
  Vehicle v = shared.read();
  assert(v.speedKmh < 0 && v.rpm < -900 && v.menuPressed == -1 && !v.sensorOk && v.screen == SCREEN_SPEED);

  // the totals go through trip.cpp and back without loss
  v = state(7);
  trip::Totals t = v.totals();
  t.tripKm += 0.25;
  v.setTotals(t);
  assert(v.tripKm == 7.25 && v.odoKm == 7 && v.maxKmh == 7 && v.cmpGpsKm == 7);

  // one owner publishing 250 times as often as on the device, three readers
  std::atomic<bool> done{false};
  std::atomic<long> reads{0}, torn{0};
  auto reader = [&] {
    double last = 0;
    while (!done) {
      const Vehicle r = shared.read();
      if (!whole(r) || r.tripKm < last) torn++;   // whole, and never an older one
      last = r.tripKm;
      reads++;
    }
  };
  shared.publish(state(0));
  std::thread a(reader), b(reader), c(reader);
  for (int i = 1; i <= 200000; i++) shared.publish(state(i));
  while (reads < 1000) std::this_thread::yield();
  done = true;
  a.join(); b.join(); c.join();
  assert(!torn);
  assert(whole(shared.read()) && shared.read().tripKm == 200000);
  puts("vehicle state tests passed");
}
