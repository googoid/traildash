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

// Only settings intentionally exposed in the phone app belong here.
static bool applyCommon(Settings& s, const char* k, const char* v) {
  if (!strcmp(k, "buzzer")) return boolean(v, s.buzzer);
  if (!strcmp(k, "log")) return boolean(v, s.log);
  if (!strcmp(k, "obd_probe")) return boolean(v, s.obdProbe);
  if (!strcmp(k, "obd_elm")) return boolean(v, s.obdElm);
  if (!strcmp(k, "obd_name")) {   // part of the adapter's Bluetooth name, stored lower case
    const size_t len = strlen(v);
    if (len >= sizeof s.obdName) return false;
    for (size_t i = 0; i <= len; i++) s.obdName[i] = (char)tolower((unsigned char)v[i]);
    return true;
  }
  if (!strcmp(k, "remote_forward")) {
    const char* axis = (*v == '-' || *v == '+') ? v + 1 : v;
    char ax = (char)tolower((unsigned char)*axis);
    if ((ax != 'x' && ax != 'y' && ax != 'z') || axis[1]) return false;
    s.remoteForward[0] = *v == '-' ? '-' : '+';
    s.remoteForward[1] = ax;
    return true;
  }
  if (!strcmp(k, "fuel")) {
    if (!strcasecmp(v, "lpg") || !strcasecmp(v, "gas")) s.fuel = FUEL_LPG;
    else if (!strcasecmp(v, "petrol") || !strcasecmp(v, "gasoline")) s.fuel = FUEL_PETROL;
    else return false;
    return true;
  }
  double d;
  if (!number(v, d) || fabs(d) > FLT_MAX) return false;
  float f = (float)d;
  // Leave at least one degree for the danger threshold.
  if (!strcmp(k, "roll_warn")) s.rollWarnDeg = clampf(f, 1, 59);
  else if (!strcmp(k, "roll_danger")) s.rollDangerDeg = clampf(f, 1, 60);
  else if (!strcmp(k, "pitch_warn")) s.pitchWarnDeg = clampf(f, 1, 59);
  else if (!strcmp(k, "pitch_danger")) s.pitchDangerDeg = clampf(f, 1, 60);
  else if (!strcmp(k, "backlight")) s.backlight = (uint8_t)clampf(f, 5, 100);
  else if (!strcmp(k, "log_interval")) s.logIntervalS = clampf(f, 0.2f, 60);
  else if (!strcmp(k, "redline")) s.redlineRpm = clampf(f, 2000, ENGINE_GAUGE_RPM);
  else if (!strcmp(k, "speed_correction")) s.speedCorrPct = roundf(clampf(f, -20, 20) * 10) / 10;
  else return false;
  return true;
}

static bool applyLocal(Settings& s, const char* k, const char* v) {
  if (!strcmp(k, "can_listen")) {
    if (boolean(v, s.canListen)) return true;
    s.canListen = true;
    return false;
  }
  if (!strcmp(k, "can_log")) return boolean(v, s.canLog);
  if (!strcmp(k, "imu_log")) return boolean(v, s.imuLog);
  if (!strcmp(k, "air_low") || !strcmp(k, "air_high")) {
    double d;
    if (!number(v, d) || d < 0 || d > 100) return false;
    (k[4] == 'l' ? s.airLowPsi : s.airHighPsi) = (float)d;
    return true;
  }
  if (!strcmp(k, "air_ratiometric")) return boolean(v, s.airRatiometric);
  if (!strncmp(k, "air_zero_", 9) || !strncmp(k, "air_gain_", 9)) {
    const int side = !strcmp(k + 9, "left") ? 0 : !strcmp(k + 9, "right") ? 1 : -1;
    double d;
    if (side < 0 || !number(v, d)) return false;
    const bool zero = k[4] == 'z';
    if (zero ? !pressure::validZero(d) : !pressure::validGain(d)) return false;
    (zero ? s.airZeroMv : s.airGain)[side] = (float)d;
    return true;
  }
  if (!strcmp(k, "ecoflow_user")) {
    const size_t len = strlen(v);
    if (len >= sizeof s.ecoflowUser || strspn(v, "0123456789") != len) return false;
    memcpy(s.ecoflowUser, v, len + 1);
    return true;
  }
  return applyCommon(s, k, v);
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
  if (!c.phoneOdo) valid = applyLocal(*c.s, k, v);
  else if (!strcmp(k, "odo")) {
    double km;
    valid = number(v, km) && km >= 0 && km < 10000000;
    if (valid) *c.phoneOdo = km;
  } else valid = applyCommon(*c.s, k, v);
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

size_t formatCompact(char* out, size_t size) {
  int n = snprintf(out, size,
      "roll_warn=%g\nroll_danger=%g\npitch_warn=%g\npitch_danger=%g\nbuzzer=%d\nbacklight=%u\n"
      "log=%d\nlog_interval=%g\nremote_forward=%s\nredline=%g\nobd_probe=%d\nobd_elm=%d\nobd_name=%s\n"
      "speed_correction=%g\nfuel=%s\n",
      cfg.rollWarnDeg, cfg.rollDangerDeg, cfg.pitchWarnDeg, cfg.pitchDangerDeg, cfg.buzzer ? 1 : 0,
      (unsigned)cfg.backlight, cfg.log ? 1 : 0, cfg.logIntervalS, cfg.remoteForward,
      cfg.redlineRpm, cfg.obdProbe ? 1 : 0, cfg.obdElm ? 1 : 0, cfg.obdName, cfg.speedCorrPct, fuelName(cfg.fuel));
  return n < 0 ? 0 : (size_t)n < size ? (size_t)n : size - 1;
}

size_t format(char* out, size_t size) {
  int n = snprintf(out, size,
      "# TrailDash settings. Edit on a computer, then restart the device.\n"
      "# Delete a line to get its default back; delete the file to rewrite it.\n"
      "\n"
      "# Warning (amber) and danger (red + alarm) angles, degrees\n"
      "roll_warn = %g\n"
      "roll_danger = %g\n"
      "pitch_warn = %g\n"
      "pitch_danger = %g\n"
      "\n"
      "# 1 = chirp while any angle is in the red zone\n"
      "buzzer = %d\n"
      "\n"
      "# Screen brightness, 5..100 %%\n"
      "backlight = %u\n"
      "\n"
      "# Drive log: one CSV file per power-up in /incl/logs (1 = on)\n"
      "log = %d\n"
      "# Seconds between log rows\n"
      "log_interval = %g\n"
      "\n"
      "# Axis of the remote IMU board that points forward in the car: +x -x +y -y +z -z\n"
      "# (set level again after changing it)\n"
      "remote_forward = %s\n"
      "# 1 = record what the tilt filter is fed to imu.bin, to replay it on a computer\n"
      "# (tools/replay; about 12 MB an hour). Needs a restart.\n"
      "imu_log = %d\n"
      "\n"
      "# Engine screen: rev gauge red zone from here, rpm\n"
      "redline = %g\n"
      "\n"
      "# 1 = also read the car's maker-specific data blocks and log them to probe.txt\n"
      "# (slows the normal OBD values a little). Bench firmware only: pio run -e bench\n"
      "obd_probe = %d\n"
      "\n"
      "# 1 = CAN listen-only: never transmit; speed, rpm and gear only if the car sends them by\n"
      "# itself (for transceivers that can't send, like the GY-230 boards). Needs a restart.\n"
      "can_listen = %d\n"
      "# 1 = while listening, log the car's bus traffic to can.txt. Needs a restart.\n"
      "can_log = %d\n"
      "\n"
      "# 1 = read OBD through a Bluetooth ELM327 adapter in the OBD port instead of the CAN\n"
      "# transceiver (can_listen then doesn't matter). Needs a restart.\n"
      "obd_elm = %d\n"
      "# Part of the adapter's Bluetooth name, if it isn't found automatically\n"
      "obd_name = %s\n"
      "\n"
      "# Car (OBD) speed correction, %%: the car's speed is multiplied by 1 + this / 100.\n"
      "# +8 = the car shows 8 %% too little. The speed check screen suggests a value.\n"
      "speed_correction = %g\n"
      "\n"
      "# Fuel the engine runs on, for the fuel use from the airflow: lpg or petrol\n"
      "# (the minutes on petrol while an LPG car warms up read a little high)\n"
      "fuel = %s\n"
      "\n"
      "# Air bag pressure limits, psi: outside them the AIR screen shows red\n"
      "air_low = %g\n"
      "air_high = %g\n"
      "# Their calibration, set in the phone app: mV at 0 psi, and gain\n"
      "air_zero_left = %.1f\n"
      "air_gain_left = %.4f\n"
      "air_zero_right = %.1f\n"
      "air_gain_right = %.4f\n"
      "# 1 = the sensors' output follows their supply voltage, 0 = it doesn't\n"
      "air_ratiometric = %d\n"
      "\n"
      "# EcoFlow Delta 2 with encrypted Bluetooth: the user ID of the EcoFlow account it is\n"
      "# registered to (digits). Empty = show only its charge level, without connecting.\n"
      "ecoflow_user = %s\n",
      cfg.rollWarnDeg, cfg.rollDangerDeg, cfg.pitchWarnDeg, cfg.pitchDangerDeg, cfg.buzzer ? 1 : 0,
      (unsigned)cfg.backlight, cfg.log ? 1 : 0, cfg.logIntervalS, cfg.remoteForward, cfg.imuLog ? 1 : 0,
      cfg.redlineRpm, cfg.obdProbe ? 1 : 0, cfg.canListen ? 1 : 0, cfg.canLog ? 1 : 0, cfg.obdElm ? 1 : 0, cfg.obdName, cfg.speedCorrPct, fuelName(cfg.fuel),
      cfg.airLowPsi, cfg.airHighPsi, cfg.airZeroMv[0], cfg.airGain[0], cfg.airZeroMv[1], cfg.airGain[1],
      cfg.airRatiometric ? 1 : 0, cfg.ecoflowUser);
  return n < 0 ? 0 : (size_t)n;
}

}  // namespace settings
