#include "drive_log.h"
#include <stdio.h>
#include "ui.h"

namespace drivelog {

static bool live(const Row& r) { return r.obd.state == obd::OBD_LIVE || r.obd.state == obd::OBD_LISTEN; }
// An OBD value read at `ms` (0 = never) still counts.
static bool fresh(const Row& r, uint32_t ms, uint32_t maxAgeMs = 3000) {
  return live(r) && ms && r.nowMs - ms < maxAgeMs;
}
static int opt(char* b, size_t n, bool ok, const char* fmt, double v) {
  if (ok) return snprintf(b, n, fmt, v);
  if (n) b[0] = 0;
  return 0;
}

struct Column {
  const char* name;
  int (*cell)(const Row& r, char* b, size_t n);   // like snprintf
};

#define CELL [](const Row& r, char* b, size_t n) -> int
static const Column columns[] = {
  {"t_s",           CELL { return snprintf(b, n, "%.1f", r.nowMs * 1e-3f); }},
  {"pitch",         CELL { return opt(b, n, r.v.sensorOk, "%.1f", r.v.pitch); }},   // empty while there is no sensor
  {"roll",          CELL { return opt(b, n, r.v.sensorOk, "%.1f", r.v.roll); }},
  {"speed_kmh",     CELL { return opt(b, n, r.v.speedKmh >= 0, "%.0f", r.v.speedKmh); }},
  {"speed_src",     CELL { return snprintf(b, n, "%s", r.v.nav == NAV_OBD ? "obd" : r.v.nav == NAV_LIVE ? "gps" : ""); }},
  {"course",        CELL { return opt(b, n, r.v.courseDeg >= 0, "%.0f", r.v.courseDeg); }},
  {"rpm",           CELL { return opt(b, n, fresh(r, r.obd.rpmMs), "%.0f", r.obd.rpm); }},
  {"coolant_c",     CELL { return opt(b, n, fresh(r, r.obd.coolantMs, 10000), "%.0f", r.obd.coolantC); }},
  {"intake_c",      CELL { return opt(b, n, fresh(r, r.obd.intakeMs, 10000), "%.0f", r.obd.intakeC); }},
  {"load_pct",      CELL { return opt(b, n, fresh(r, r.obd.loadMs, 10000), "%.0f", r.obd.loadPct); }},
  {"throttle_pct",  CELL { return opt(b, n, fresh(r, r.obd.throttleMs, 10000), "%.0f", r.obd.throttlePct); }},
  {"obd_volts",     CELL { return opt(b, n, fresh(r, r.obd.voltsMs, 20000), "%.1f", r.obd.volts); }},
  {"maf_gs",        CELL { return opt(b, n, fresh(r, r.obd.mafMs), "%.2f", r.obd.mafGs); }},
  {"fuel_lph",      CELL { return opt(b, n, r.v.fuelLph > -900, "%.2f", r.v.fuelLph); }},
  {"gear",          CELL { return opt(b, n, r.v.gear > 0, "%.0f", r.v.gear); }},
  {"selector",      CELL { const char s[2] = {r.v.selector, 0}; return snprintf(b, n, "%s", s); }},
  {"trip_a_km",     CELL { return snprintf(b, n, "%.3f", r.v.tripKm); }},
  {"trip_b_km",     CELL { return snprintf(b, n, "%.3f", r.v.tripBKm); }},
  {"air_left_psi",  CELL { return opt(b, n, r.air.ok(0), "%.1f", r.air.psi[0]); }},   // empty without a valid reading
  {"air_right_psi", CELL { return opt(b, n, r.air.ok(1), "%.1f", r.air.psi[1]); }},
};
#undef CELL

// One line: every column's text (its name, or its cell for `r`), comma-separated.
static size_t line(char* out, size_t size, const Row* r) {
  if (!size) return 0;
  size_t k = 0;
  out[0] = 0;
  const size_t count = sizeof columns / sizeof columns[0];
  for (size_t i = 0; i < count; i++) {
    const size_t room = k < size ? size - k : 0;
    char* at = room ? out + k : nullptr;
    const int n = r ? columns[i].cell(*r, at, room) : snprintf(at, room, "%s", columns[i].name);
    if (n > 0) k += (size_t)n;
    if (k < size - 1) { out[k] = i + 1 < count ? ',' : '\n'; out[k + 1] = 0; }
    k++;
  }
  return k < size ? k : size - 1;
}

size_t header(char* out, size_t size) { return line(out, size, nullptr); }
size_t row(char* out, size_t size, const Row& r) { return line(out, size, &r); }

}  // namespace drivelog
