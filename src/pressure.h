// Air bag sensor voltage -> pressure. Pure C++ (no Arduino), tested by tools/test/air_test.cpp.
#pragma once
#include <math.h>
#include <stdint.h>

enum AirStatus : uint8_t {
  AIR_OK = 0,
  AIR_WIRE = 1,        // output outside what the sensor can produce: broken or shorted wire
  AIR_NO_SUPPLY = 2,   // the sensors have no (or too little) supply voltage
  AIR_OVER = 3,        // above the sensor's range
};

namespace pressure {

constexpr float ZERO_MV = 500, MV_PER_PSI = 40;        // nominal: 0.5 V at 0 psi .. 4.5 V at 100 psi
constexpr float WIRE_LOW_MV = 200, OVER_MV = 4550, WIRE_HIGH_MV = 4750;
constexpr float SUPPLY_MIN_MV = 4600;
constexpr float SMOOTH_S = 1.5f;
// Zero accepted from 6 psi below nominal to 4 psi above it. A sensor may read low, but air left
// in the bag only ever reads high, and bags in use stay above 5 psi.
constexpr float ZERO_MIN_MV = ZERO_MV - 6 * MV_PER_PSI, ZERO_MAX_MV = ZERO_MV + 4 * MV_PER_PSI;
constexpr float GAIN_MIN = 0.85f, GAIN_MAX = 1.15f;
constexpr float GAUGE_MIN_PSI = 10, GAUGE_MAX_PSI = 100;   // below 10 a gauge's own error is too large a share
constexpr float SETTLED_MV = 20;                       // calibrate only on a steady reading

struct Cal { float zeroMv = ZERO_MV, gain = 1; };

inline bool validZero(float mv) { return mv >= ZERO_MIN_MV && mv <= ZERO_MAX_MV; }   // false for NaN too
inline bool validGain(float g) { return g >= GAIN_MIN && g <= GAIN_MAX; }

struct Channel {
  AirStatus status = AIR_NO_SUPPLY;
  float rawMv = 0, mv = 0;                             // now / smoothed

  // ratiometric: the sensor's output is a fraction of its supply, so scale it to a 5 V supply
  void update(float nowMv, float supplyMv, float dt, bool ratiometric) {
    if (ratiometric && supplyMv >= SUPPLY_MIN_MV) nowMv *= 5000.f / supplyMv;
    rawMv = nowMv;
    // Judge the unsmoothed value: a broken wire must not look like pressure slowly dropping.
    const AirStatus now = supplyMv < SUPPLY_MIN_MV ? AIR_NO_SUPPLY
                        : nowMv < WIRE_LOW_MV || nowMv > WIRE_HIGH_MV ? AIR_WIRE
                        : nowMv > OVER_MV ? AIR_OVER : AIR_OK;
    mv = now == AIR_OK && status == AIR_OK ? mv + (nowMv - mv) * fminf(1.f, dt / SMOOTH_S) : nowMv;
    status = now;
  }

  float psi(const Cal& c) const { return status == AIR_OK ? fmaxf(0, (mv - c.zeroMv) / MV_PER_PSI * c.gain) : 0; }
  bool steady() const { return status == AIR_OK && fabsf(rawMv - mv) <= SETTLED_MV; }
};

// Gain that makes mv read gaugePsi; not validated (inf / NaN at the zero point).
inline float gainFor(float mv, float zeroMv, float gaugePsi) { return gaugePsi * MV_PER_PSI / (mv - zeroMv); }

}  // namespace pressure
