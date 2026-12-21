// Runtime settings: defaults from config.h, overridden by /incl/config.txt on the SD card.
// Pure C++ (no Arduino), so ui.cpp keeps building for the PC preview.
#pragma once
#include <stdint.h>
#include <stddef.h>

// Fuel the engine burns, for the MAF fuel use (config.txt: fuel = lpg | petrol)
enum FuelType : uint8_t { FUEL_PETROL = 0, FUEL_LPG = 1 };

#include "config.h"
#include "pressure.h"

struct Settings {
  float rollWarnDeg = ROLL_WARN_DEG;
  float rollDangerDeg = ROLL_DANGER_DEG;
  float pitchWarnDeg = PITCH_WARN_DEG;
  float pitchDangerDeg = PITCH_DANGER_DEG;
  bool buzzer = BUZZER_ALARM;
  uint8_t backlight = BACKLIGHT_PERCENT;
  bool log = LOG_ENABLED;              // drive log CSV on the SD card
  float logIntervalS = LOG_INTERVAL_S;
  bool imuLog = IMU_LOG;               // record the tilt filter's input to imu.bin (tools/replay)
  char remoteForward[3] = REMOTE_FORWARD;   // its axis that points forward: "+x" .. "-z"
  float redlineRpm = ENGINE_REDLINE_RPM;    // rev gauge red zone
  bool obdProbe = OBD_PROBE;           // log Toyota mode-21 data blocks to probe.txt
  bool canListen = CAN_LISTEN;         // listen-only CAN: no OBD requests
  bool canLog = CAN_LOG;               // while listening: bus traffic to can.txt
  bool obdElm = OBD_ELM;               // OBD through a BLE ELM327 adapter instead of CAN
  char obdName[24] = "";               // extra ELM adapter name to look for ("" = built-in list only)
  float speedCorrPct = SPEED_CORRECTION_PCT;   // car (OBD) speed x (1 + this / 100)
  uint8_t fuel = FUEL_DEFAULT;         // FuelType
  float airLowPsi = AIR_LOW_PSI;       // AIR screen limits, air bag pressure
  float airHighPsi = AIR_HIGH_PSI;
  // air bag sensors: calibration, left and right (set in the phone app, see air.h)
  float airZeroMv[2] = {pressure::ZERO_MV, pressure::ZERO_MV};
  float airGain[2] = {1, 1};
  bool airRatiometric = AIR_RATIOMETRIC;   // their output follows the supply voltage
  char ecoflowUser[24] = "";          // EcoFlow account user ID (encrypted Delta 2 firmware), digits
};
extern Settings cfg;

// Grams of fuel per gram of air, and grams per litre, for the selected fuel.
inline float fuelAfr(uint8_t fuel) { return fuel == FUEL_LPG ? FUEL_LPG_AFR : FUEL_AFR; }
inline float fuelGPerL(uint8_t fuel) { return fuel == FUEL_LPG ? FUEL_LPG_G_PER_L : FUEL_G_PER_L; }
inline const char* fuelName(uint8_t fuel) { return fuel == FUEL_LPG ? "lpg" : "petrol"; }

namespace settings {
// Consistent copy for work that spans multiple settings or an entire frame, and for every
// text setting (remote_forward, obd_name, ecoflow_user): a change replaces cfg as a whole, so
// a string read from cfg itself while that happens can come out half old, half new. Single
// numbers and switches may be read from cfg directly.
Settings snapshot();
// Calls fn for every "key = value" line ('#' starts a comment; spaces trimmed).
// Returns false if a malformed or oversized line was skipped.
bool parseKv(const char* text, void (*fn)(const char* key, const char* val, void* ctx), void* ctx);
// Apply valid config file entries, reporting bad values and unknown keys.
void apply(const char* text, void (*rejected)(const char* key) = nullptr);
// The full config file for the current cfg, with comments.
size_t format(char* out, size_t size);

// Phone app (BLE, see ble.h): the current cfg as bare "key=value" lines ...
size_t formatCompact(char* out, size_t size);
// The settings there are, in config.txt order: the key of number i (null past the last), and
// whether the phone app sees and changes it.
const char* key(size_t i, bool* phone = nullptr);
// "key = value" lines: is one of them only read at power-up (CAN mode, logs, the ELM adapter)?
bool needsRestart(const char* text);
// Local changes, including the serial EcoFlow ID command.
bool update(const char* text);
// BLE writes can only change compact settings and the odometer. A negative
// odometer means no correction was requested or the write was rejected.
bool updateFromPhone(const char* text, double& odo);
// Counts changes made by update() (the SD task rewrites config.txt when it moves).
uint32_t revision();
}  // namespace settings
