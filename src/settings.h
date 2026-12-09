// Runtime settings: defaults from config.h, overridden by /incl/config.txt on the SD card.
// Pure C++ (no Arduino), so ui.cpp keeps building for the PC preview.
#pragma once
#include <stdint.h>
#include <stddef.h>

// Fuel the engine burns, for the MAF fuel use (config.txt: fuel = lpg | petrol)
enum FuelType : uint8_t { FUEL_PETROL = 0, FUEL_LPG = 1 };

#include "config.h"

struct Settings {
  float rollWarnDeg = ROLL_WARN_DEG;
  float rollDangerDeg = ROLL_DANGER_DEG;
  float pitchWarnDeg = PITCH_WARN_DEG;
  float pitchDangerDeg = PITCH_DANGER_DEG;
  bool buzzer = BUZZER_ALARM;
  uint8_t backlight = BACKLIGHT_PERCENT;
  bool log = LOG_ENABLED;              // drive log CSV on the SD card
  float logIntervalS = LOG_INTERVAL_S;
  char obdName[24] = "";               // extra OBD adapter name to look for ("" = built-in list only)
  char remoteForward[3] = REMOTE_FORWARD;   // its axis that points forward: "+x" .. "-z"
  float redlineRpm = ENGINE_REDLINE_RPM;    // rev gauge red zone
  bool obdProbe = OBD_PROBE;           // log Toyota mode-21 data blocks to probe.txt
  float speedCorrPct = SPEED_CORRECTION_PCT;   // car (OBD) speed x (1 + this / 100)
  uint8_t fuel = FUEL_DEFAULT;         // FuelType
  char ecoflowUser[24] = "";          // EcoFlow account user ID (encrypted Delta 2 firmware), digits
};
extern Settings cfg;

// Grams of fuel per gram of air, and grams per litre, for the selected fuel.
inline float fuelAfr(uint8_t fuel) { return fuel == FUEL_LPG ? FUEL_LPG_AFR : FUEL_AFR; }
inline float fuelGPerL(uint8_t fuel) { return fuel == FUEL_LPG ? FUEL_LPG_G_PER_L : FUEL_G_PER_L; }
inline const char* fuelName(uint8_t fuel) { return fuel == FUEL_LPG ? "lpg" : "petrol"; }

namespace settings {
// Calls fn for every "key = value" line ('#' starts a comment; spaces trimmed).
void parseKv(const char* text, void (*fn)(const char* key, const char* val, void* ctx), void* ctx);
// Apply a config file's text to cfg (unknown keys are reported through `unknown`, may be null).
void apply(const char* text, void (*unknown)(const char* key) = nullptr);
// The full config file for the current cfg, with comments.
size_t format(char* out, size_t size);

// Phone app (BLE, see ble.h): the current cfg as bare "key=value" lines ...
size_t formatCompact(char* out, size_t size);
// ... and changes from it: "key=value" lines, validated on a copy of cfg, then swapped in.
// Returns false if the text held no known setting.
bool update(const char* text);
// Counts changes made by update() (the SD task rewrites config.txt when it moves).
uint32_t revision();
}  // namespace settings
