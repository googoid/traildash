// UI rendering — pure C++ (no Arduino), so it can also be built on a PC
// to produce preview screenshots (see tools/preview).
#pragma once
#include <stdint.h>
#include <stddef.h>

enum Screen : uint8_t { SCREEN_SPEED = 0, SCREEN_ENGINE, SCREEN_DUAL, SCREEN_PEAKS, SCREEN_COMPARE, SCREEN_POWER, SCREEN_AIR, SCREEN_DTC, SCREEN_COUNT };   // saved by number: append only
enum NavState : uint8_t { NAV_NO_PHONE = 0, NAV_NO_FIX, NAV_LIVE, NAV_OBD };   // NAV_OBD: speed from the car

enum DtcState : uint8_t { DTC_NO_CAR = 0, DTC_READING, DTC_READ, DTC_NO_ANSWER };   // NO_CAR: obdState says why
constexpr int DTC_SHOWN = 6;   // fault codes listed of each kind

enum AirCell : uint8_t { AIRCELL_NO_SENSOR = 0, AIRCELL_OK, AIRCELL_WIRE, AIRCELL_NO_SUPPLY, AIRCELL_OVER };

struct UiState {
  float pitch = 0, roll = 0;            // deg, smoothed (+pitch nose up, +roll right side down)
  float peakRollL = 0, peakRollR = 0;   // positive magnitudes
  float peakPitchUp = 0, peakPitchDn = 0;
  Screen screen = SCREEN_SPEED;
  bool  menuOpen = false;               // action menu over the screen (menu.h)
  int8_t menuPressed = -1;              // menu button being held, -1 = none
  float holdProgress = 0;               // 0..1 how far the held button has filled
  bool  leveling = false;               // level calibration in progress
  bool  levelSet = true;                // a level reference is stored
  bool  sensorOk = true;                // tilt sensor (remote IMU) delivering; false = "NO SENSOR"
  int8_t updatePct = -1;                // firmware update coming in from the phone: 0..100, -1 = none
  const char* toast = nullptr;          // transient message
  float toastAge = 0;                   // seconds since toast appeared
  float t = 0;                          // seconds since boot (animations)
  float adapt = 0;                      // tilt filter response 0 (steady) .. 1 (tracking)
  float fps = 0;
  bool  debug = false;
  bool  testPattern = false;            // display diagnostics (serial 'p')
  // GPS speed screen
  uint8_t nav = NAV_NO_PHONE;           // NavState: where the shown speed comes from
  uint8_t gps = NAV_NO_PHONE;           // the phone's GPS by itself: NAV_NO_PHONE, NAV_NO_FIX or NAV_LIVE
  const char* obdNote = nullptr;        // why the car's bus isn't supplying the speed (null = it is)
  float speedKmh = -1;                  // <0 = no fresh data
  float courseDeg = -1;                 // 0..360, <0 = unknown
  float maxKmh = 0, tripKm = 0;         // trip A + max speed (car's speed only)
  float tripBKm = 0;                    // trip B (car's speed only, reset on the engine screen)
  // engine screen (OBD); values < -900 = not available
  uint8_t obdState = 0;                 // obd::State: 0 CAN failed, 1 bus error, 2 init, 3 no answer, 4 live, 5 listen-only,
                                        // 6 finding the ELM adapter, 7 connecting to it
  uint8_t gear = 0;                     // current gear (Toyota 21DA), 0 = unknown
  char selector = 0;                    // 'N' (P or N), 'R', 'D', hold '4' '3' '2' 'L'; 0 = unknown
  float rpm = -999, coolantC = -999, volts = -999, intakeC = -999, loadPct = -999;
  float fuelLph = -999;                 // instant fuel flow, L/h
  float fuelL100 = -999;                // instant consumption, L/100 km (only while moving)
  float avgL100 = -999;                 // since trip B reset
  // speed comparison screen; < 0 = no fresh data
  float obdKmh = -1, gpsKmh = -1;
  float cmpKm = 0;                      // distance compared so far (both sources live, moving)
  float cmpPct = -999;                  // corrected car vs GPS over that distance, % (+ = car reads high)
  float cmpSuggestPct = -999;           // speed_correction that would make it 0
  float speedCorrPct = 0;               // speed_correction now
  // power screen (EcoFlow Delta 2); < 0 = not available
  uint8_t efState = 0;                  // ecoflow::State: 0 not connected, 1 connecting, 2 connected (login / waiting), 3 live, 4 failed
  const char* efNote = nullptr;         // why it isn't live, lower case, < 27 chars (null = nothing to say)
  float efSoc = -1;                     // charge level, % (live, or from the advertisement)
  int efInW = -1, efOutW = -1;          // total input (charging) / output, W
  int efAcInW = -1, efDcInW = -1;       // input split: AC charger / XT60 (car, solar)
  int efMinutes = -1;                   // to full while charging, to empty while discharging
  int efLimit = -1;                     // charge limit, %
  int8_t efOut[3] = {-1, -1, -1};       // outputs AC, USB, 12 V: 1 on, 0 off, -1 unknown
  bool efOutBusy[3] = {};               // being switched to that, not confirmed yet
  // air bag screen: left, right
  uint8_t airCell[2] = {AIRCELL_NO_SENSOR, AIRCELL_NO_SENSOR};   // AirCell
  float airPsi[2] = {0, 0};             // whole psi, valid while AIRCELL_OK
  // fault code screen (OBD)
  uint8_t dtcState = DTC_NO_CAR;        // DtcState
  int8_t dtcMil = -1;                   // warning lamp ("check engine"): 1 on, 0 off, -1 unknown
  uint8_t dtcCount[2] = {0, 0};         // stored, pending: how many the car has
  char dtc[2][DTC_SHOWN][6] = {};       // ... and the first DTC_SHOWN of each, "P0171"
};

namespace ui {
// alloc: returns a buffer for 480*480 RGB565 pixels (e.g. PSRAM).
// flush: writes CPU cache back to memory for a buffer (so DMA can read it); may be null.
// Draws only the base gradient (needs no settings); prepare() draws what its screen needs.
bool begin(void* (*alloc)(size_t), void (*flush)(void*, size_t));

// Draw one static background that isn't ready yet, so a later swipe or alarm doesn't have
// to wait for it. Call between frames; false = all done.
bool buildNext();

// Build the frame's display list and refresh gauge backgrounds before reading either.
void prepare(const UiState& s);
// Static background for the prepared screen (full frame, or nullptr if the screen
// draws every pixel itself). The strip buffer must be pre-filled from it.
const uint16_t* background(const UiState& s);
// Identity of a strip's content (after prepare); equal hash => identical pixels.
uint32_t stripHash(int y0, int rows, const UiState& s);
// Draw rows [y0, y0+rows) of the frame into buf (480*rows pixels).
void renderStrip(uint16_t* buf, int y0, int rows, const UiState& s);
// Convenience: background + full frame (used by the PC preview).
void renderFull(uint16_t* fb, const UiState& s);
bool inDanger(const UiState& s);
}
