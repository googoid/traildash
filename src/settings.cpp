#include "settings.h"
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <mutex>
#include <stdarg.h>

Settings cfg;

namespace settings {

static std::mutex configMutex;

Settings snapshot() {
  std::lock_guard<std::mutex> lock(configMutex);
  return cfg;
}

bool parseKv(const char* text, void (*fn)(const char*, const char*, void*), void* ctx) {
  bool valid = true;
  char line[128];
  const char* p = text;
  while (*p) {
    size_t n = strcspn(p, "\r\n");
    const char* start = p;
    p += n;
    while (*p == '\r' || *p == '\n') p++;

    if (const char* h = (const char*)memchr(start, '#', n)) n = h - start;
    if (n >= sizeof line) { valid = false; continue; }  // never parse a truncated value
    memcpy(line, start, n);
    line[n] = 0;
    char* eq = strchr(line, '=');
    if (!eq) {
      if (strspn(line, " \t") != n) valid = false;
      continue;
    }
    *eq = 0;
    char *k = line, *v = eq + 1;
    while (isspace((unsigned char)*k)) k++;
    while (isspace((unsigned char)*v)) v++;
    for (char* e = k + strlen(k); e > k && isspace((unsigned char)e[-1]);) *--e = 0;
    for (char* e = v + strlen(v); e > v && isspace((unsigned char)e[-1]);) *--e = 0;
    if (*k) fn(k, v, ctx);
    else valid = false;
  }
  return valid;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static bool number(const char* v, double& value) {
  char* end;
  errno = 0;
  value = strtod(v, &end);
  return end != v && !*end && errno != ERANGE && isfinite(value);
}

static bool boolean(const char* v, bool& value) {
  if (!strcmp(v, "1") || !strcasecmp(v, "true")) value = true;
  else if (!strcmp(v, "0") || !strcasecmp(v, "false")) value = false;
  else return false;
  return true;
}

static bool floatValue(const char* v, float& f) {
  double d;
  if (!number(v, d) || fabs(d) > FLT_MAX) return false;
  f = (float)d;
  return true;
}

// ------------------------------------------------------------------ the settings
// Every setting is one row here: its config.txt key, who may change it, how its text is read
// and written, and the comment config.txt gets above it. Reading config.txt, the phone's
// writes, config.txt itself and what the phone is shown are all made from this table, in this
// order. A new setting needs its member in Settings (settings.h) and one row; one the phone
// app shows also needs its key in ios/TrailDashLink/DeviceConfig.swift (settings_test.cpp
// compares the two lists).
enum : uint8_t {
  PHONE = 1,     // shown to the phone app, and changed from it (ble.h); the others stay local
  RESTART = 2,   // read once at power-up: a change counts from the next start
};

struct Field {
  const char* key;
  uint8_t flags;
  bool (*parse)(Settings& s, const char* v);                  // false: not a value for it (s unchanged, but see can_listen)
  int (*print)(const Settings& s, char* out, size_t size);    // the value as text, like snprintf
  const char* comment;                                        // config.txt: the lines before it
};

#define READ [](Settings& s, const char* v) -> bool
#define WRITE [](const Settings& s, char* o, size_t n) -> int
#define ON_OFF(member) READ { return boolean(v, s.member); }, WRITE { return snprintf(o, n, "%d", s.member ? 1 : 0); }
// a number, brought into lo..hi
#define CLAMPED(member, lo, hi) \
  READ { float f; if (!floatValue(v, f)) return false; s.member = clampf(f, lo, hi); return true; }, \
  WRITE { return snprintf(o, n, "%g", s.member); }
#define AIR_LIMIT(member) \
  READ { double d; if (!number(v, d) || d < 0 || d > 100) return false; s.member = (float)d; return true; }, \
  WRITE { return snprintf(o, n, "%g", s.member); }
#define AIR_ZERO(side) \
  READ { double d; if (!number(v, d) || !pressure::validZero(d)) return false; s.airZeroMv[side] = (float)d; return true; }, \
  WRITE { return snprintf(o, n, "%.1f", s.airZeroMv[side]); }
#define AIR_GAIN(side) \
  READ { double d; if (!number(v, d) || !pressure::validGain(d)) return false; s.airGain[side] = (float)d; return true; }, \
  WRITE { return snprintf(o, n, "%.4f", s.airGain[side]); }

static const Field fields[] = {
  // Leave at least one degree for the danger threshold.
  {"roll_warn", PHONE, CLAMPED(rollWarnDeg, 1, 59),
   "\n# Warning (amber) and danger (red + alarm) angles, degrees\n"},
  {"roll_danger", PHONE, CLAMPED(rollDangerDeg, 1, 60), ""},
  {"pitch_warn", PHONE, CLAMPED(pitchWarnDeg, 1, 59), ""},
  {"pitch_danger", PHONE, CLAMPED(pitchDangerDeg, 1, 60), ""},
  {"buzzer", PHONE, ON_OFF(buzzer),
   "\n# 1 = chirp while any angle is in the red zone\n"},
  {"backlight", PHONE,
   READ { float f; if (!floatValue(v, f)) return false; s.backlight = (uint8_t)clampf(f, 5, 100); return true; },
   WRITE { return snprintf(o, n, "%u", (unsigned)s.backlight); },
   "\n# Screen brightness, 5..100 %\n"},
  {"log", PHONE, ON_OFF(log),
   "\n# Drive log: one CSV file per power-up in /incl/logs (1 = on)\n"},
  {"log_interval", PHONE, CLAMPED(logIntervalS, 0.2f, 60),
   "# Seconds between log rows\n"},
  {"remote_forward", PHONE,
   READ {
     const char* axis = (*v == '-' || *v == '+') ? v + 1 : v;
     const char ax = (char)tolower((unsigned char)*axis);
     if ((ax != 'x' && ax != 'y' && ax != 'z') || axis[1]) return false;
     s.remoteForward[0] = *v == '-' ? '-' : '+';
     s.remoteForward[1] = ax;
     return true;
   },
   WRITE { return snprintf(o, n, "%s", s.remoteForward); },
   "\n# Axis of the remote IMU board that points forward in the car: +x -x +y -y +z -z\n"
   "# (set level again after changing it)\n"},
  {"imu_log", RESTART, ON_OFF(imuLog),
   "# 1 = record what the tilt filter is fed to imu.bin, to replay it on a computer\n"
   "# (tools/replay; about 12 MB an hour). Needs a restart.\n"},
  {"redline", PHONE, CLAMPED(redlineRpm, 2000, ENGINE_GAUGE_RPM),
   "\n# Engine screen: rev gauge red zone from here, rpm\n"},
  {"obd_probe", PHONE | RESTART, ON_OFF(obdProbe),
   "\n# 1 = also read the car's maker-specific data blocks and log them to probe.txt\n"
   "# (slows the normal OBD values a little). Bench firmware only: pio run -e bench\n"},
  {"can_listen", RESTART,
   READ {   // anything that is no clear "off" leaves the car's bus alone
     if (boolean(v, s.canListen)) return true;
     s.canListen = true;
     return false;
   },
   WRITE { return snprintf(o, n, "%d", s.canListen ? 1 : 0); },
   "\n# 1 = CAN listen-only: never transmit; speed, rpm and gear only if the car sends them by\n"
   "# itself (for transceivers that can't send, like the GY-230 boards). Needs a restart.\n"},
  {"can_log", RESTART, ON_OFF(canLog),
   "# 1 = while listening, log the car's bus traffic to can.txt. Needs a restart.\n"},
  {"obd_elm", PHONE | RESTART, ON_OFF(obdElm),
   "\n# 1 = read OBD through a Bluetooth ELM327 adapter in the OBD port instead of the CAN\n"
   "# transceiver (can_listen then doesn't matter). Needs a restart.\n"},
  {"obd_name", PHONE | RESTART,
   READ {   // part of the adapter's Bluetooth name, stored lower case
     const size_t len = strlen(v);
     if (len >= sizeof s.obdName) return false;
     for (size_t i = 0; i <= len; i++) s.obdName[i] = (char)tolower((unsigned char)v[i]);
     return true;
   },
   WRITE { return snprintf(o, n, "%s", s.obdName); },
   "# Part of the adapter's Bluetooth name, if it isn't found automatically\n"},
  {"speed_correction", PHONE,
   READ { float f; if (!floatValue(v, f)) return false; s.speedCorrPct = roundf(clampf(f, -20, 20) * 10) / 10; return true; },
   WRITE { return snprintf(o, n, "%g", s.speedCorrPct); },
   "\n# Car (OBD) speed correction, %: the car's speed is multiplied by 1 + this / 100.\n"
   "# +8 = the car shows 8 % too little. The speed check screen suggests a value.\n"},
  {"fuel", PHONE,
   READ {
     if (!strcasecmp(v, "lpg") || !strcasecmp(v, "gas")) s.fuel = FUEL_LPG;
     else if (!strcasecmp(v, "petrol") || !strcasecmp(v, "gasoline")) s.fuel = FUEL_PETROL;
     else return false;
     return true;
   },
   WRITE { return snprintf(o, n, "%s", fuelName(s.fuel)); },
   "\n# Fuel the engine runs on, for the fuel use from the airflow: lpg or petrol\n"
   "# (the minutes on petrol while an LPG car warms up read a little high)\n"},
  {"air_low", 0, AIR_LIMIT(airLowPsi),
   "\n# Air bag pressure limits, psi: outside them the AIR screen shows red\n"},
  {"air_high", 0, AIR_LIMIT(airHighPsi), ""},
  {"air_zero_left", 0, AIR_ZERO(0),
   "# Their calibration, set in the phone app: mV at 0 psi, and gain\n"},
  {"air_gain_left", 0, AIR_GAIN(0), ""},
  {"air_zero_right", 0, AIR_ZERO(1), ""},
  {"air_gain_right", 0, AIR_GAIN(1), ""},
  {"air_ratiometric", 0, ON_OFF(airRatiometric),
   "# 1 = the sensors' output follows their supply voltage, 0 = it doesn't\n"},
  {"ecoflow_user", 0,
   READ {
     const size_t len = strlen(v);
     if (len >= sizeof s.ecoflowUser || strspn(v, "0123456789") != len) return false;
     memcpy(s.ecoflowUser, v, len + 1);
     return true;
   },
   WRITE { return snprintf(o, n, "%s", s.ecoflowUser); },
   "\n# EcoFlow Delta 2 with encrypted Bluetooth: the user ID of the EcoFlow account it is\n"
   "# registered to (digits). Empty = show only its charge level, without connecting.\n"},
};

#undef READ
#undef WRITE
#undef ON_OFF
#undef CLAMPED
#undef AIR_LIMIT
#undef AIR_ZERO
#undef AIR_GAIN

static const Field* find(const char* key) {
  for (const Field& f : fields)
    if (!strcmp(f.key, key)) return &f;
  return nullptr;
}

const char* key(size_t i, bool* phone) {
  if (i >= sizeof fields / sizeof fields[0]) return nullptr;
  if (phone) *phone = fields[i].flags & PHONE;
  return fields[i].key;
}

bool needsRestart(const char* text) {
  bool restart = false;
  parseKv(text, [](const char* k, const char*, void* p) {
    const Field* f = find(k);
    if (f && (f->flags & RESTART)) *(bool*)p = true;
  }, &restart);
  return restart;
}

struct ApplyCtx {
  Settings* s;
  void (*rejected)(const char* key);
  double* phoneOdo = nullptr;
  bool accepted = false;
  bool invalid = false;
};

static void applyOne(const char* k, const char* v, void* p) {
  auto& c = *(ApplyCtx*)p;
  bool valid;
  if (c.phoneOdo && !strcmp(k, "odo")) {
    double km;
    valid = number(v, km) && km >= 0 && km < 10000000;
    if (valid) *c.phoneOdo = km;
  } else {
    const Field* f = find(k);
    valid = f && (!c.phoneOdo || (f->flags & PHONE)) && f->parse(*c.s, v);
  }
  if (valid) c.accepted = true;
  else {
    c.invalid = true;
    if (c.rejected) c.rejected(k);
  }
}

static void fixup(Settings& s) {
  // danger must lie beyond warn
  if (s.rollDangerDeg < s.rollWarnDeg + 1) s.rollDangerDeg = s.rollWarnDeg + 1;
  if (s.pitchDangerDeg < s.pitchWarnDeg + 1) s.pitchDangerDeg = s.pitchWarnDeg + 1;
  if (s.airLowPsi > 99) s.airLowPsi = 99;
  if (s.airHighPsi < s.airLowPsi + 1) s.airHighPsi = s.airLowPsi + 1;
}

void apply(const char* text, void (*rejected)(const char*)) {
  std::lock_guard<std::mutex> lock(configMutex);
  ApplyCtx c{&cfg, rejected};
  parseKv(text, applyOne, &c);
  fixup(cfg);
}

static volatile uint32_t rev = 0;
uint32_t revision() { return rev; }

static bool updateValidated(const char* text, double* phoneOdo) {
  std::lock_guard<std::mutex> lock(configMutex);
  Settings s = cfg;
  ApplyCtx c{&s, nullptr, phoneOdo};
  if (!parseKv(text, applyOne, &c) || !c.accepted || c.invalid) return false;
  fixup(s);
  if (memcmp(&s, &cfg, sizeof s) != 0) {   // padding is equal too: s started as a copy
    cfg = s;
    rev = rev + 1;
  }
  return true;
}

bool update(const char* text) { return updateValidated(text, nullptr); }

bool updateFromPhone(const char* text, double& odo) {
  double km = -1;
  bool ok = updateValidated(text, &km);
  odo = ok ? km : -1;
  return ok;
}

// Text built piece by piece: `n` counts what the whole would take, like snprintf.
struct Text {
  char* out;
  size_t size, n = 0;
  void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
    va_list ap;
    va_start(ap, fmt);
    const int k = vsnprintf(n < size ? out + n : nullptr, n < size ? size - n : 0, fmt, ap);
    va_end(ap);
    if (k > 0) n += (size_t)k;
  }
  void value(const Field& f, const Settings& s) {
    const int k = f.print(s, n < size ? out + n : nullptr, n < size ? size - n : 0);
    if (k > 0) n += (size_t)k;
  }
};

size_t formatCompact(char* out, size_t size) {
  if (!size) return 0;
  const Settings s = snapshot();
  Text t{out, size};
  out[0] = 0;
  for (const Field& f : fields) {
    if (!(f.flags & PHONE)) continue;
    t.add("%s=", f.key);
    t.value(f, s);
    t.add("\n");
  }
  return t.n < size ? t.n : size - 1;
}

size_t format(char* out, size_t size) {
  const Settings s = snapshot();
  Text t{out, size};
  if (size) out[0] = 0;
  t.add("%s", "# TrailDash settings. Edit on a computer, then restart the device.\n"
              "# Delete a line to get its default back; delete the file to rewrite it.\n");
  for (const Field& f : fields) {
    t.add("%s%s = ", f.comment, f.key);
    t.value(f, s);
    t.add("\n");
  }
  return t.n;
}

}  // namespace settings
