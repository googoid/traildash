// TrailDash car dash display for the Waveshare ESP32-S3-Touch-LCD-2.8C
//
//  Tap            right half = next screen, left half = previous
//                 (speed -> engine -> inclinometer -> peaks -> speed check -> power -> air -> fault codes)
//  Hold           opens the action menu (menu.h): the screen's own actions (reset trip A / trip B /
//                 the speed-check average, set level, reset peaks, refresh / clear fault codes), then pairing and
//                 restart on every screen. Hold a button until it has filled to do it; tap beside the buttons to close.
//
// Core 1: sensor task (remote IMU samples, tilt filter, touch, gestures, buzzer), and at low
//         priority the SD card and the serial console
// Core 0: render task (UI into PSRAM double buffer), NimBLE host (GPS from the iPhone,
//         samples from the remote IMU, air bag pressures)
//
// Tilt comes only from the remote IMU (remote/, over BLE). Without it the gauge shows
// "NO SENSOR"; angles, peaks and the alarm wait until it is back.
#include <Arduino.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <esp_task_wdt.h>
#include "config.h"
#include "board.h"
#include "sensors.h"
#include "tilt.h"
#include "ui.h"
#include "gfx.h"
#include "ble.h"
#include "obd.h"
#include "obd_proto.h"
#include "pairing.h"
#include "ecoflow.h"
#include "air.h"
#include "menu.h"
#include "ota.h"
#include "remote.h"
#include "settings.h"
#include "storage.h"
#include "trip.h"
#include "version.h"

// ------------------------------------------------------------------ shared state
struct Shared {
  volatile float pitch = 0, roll = 0, adapt = 0;
  volatile float peakRollL = 0, peakRollR = 0, peakPitchUp = 0, peakPitchDn = 0;
  volatile uint8_t screen = SCREEN_SPEED;
  volatile float holdProgress = 0;
  volatile bool menuOpen = false;
  volatile int8_t menuPressed = -1;
  volatile bool leveling = false;
  volatile bool levelSet = false;
  const char* volatile toast = nullptr;
  volatile uint32_t toastAt = 0;
  volatile bool debug = false;
  volatile float fps = 0;
  volatile bool testPattern = false;
  volatile bool fbCheck = false;
  volatile bool sensorOk = false;    // remote IMU live and the filter seeded
  // GPS (from the phone)
  volatile uint8_t nav = NAV_NO_PHONE;
  const char* volatile obdNote = nullptr;
  volatile float speedKmh = -1;   // <0 = no fresh data
  volatile float courseDeg = -1;  // <0 = unknown
  volatile float maxKmh = 0;   // OBD speed only, like the trips
  // Trips A and B: distance from the car's (OBD, corrected) speed only. Doubles: added every
  // 4 ms, a float would stop counting properly past ~1000 km.
  volatile double tripKm = 0, tripBKm = 0;
  volatile double odoKm = 0;   // TrailDash's own odometer, never reset; the app can correct it
  // engine (OBD); < -900 = not available
  volatile uint8_t obdState = 0;
  volatile float rpm = -999, coolantC = -999, volts = -999, intakeC = -999, loadPct = -999;
  volatile uint8_t gear = 0;      // 0 = unknown
  volatile char selector = 0;     // 'N' (P or N), 'R', 'D', hold '4' '3' '2' 'L'; 0 = unknown
  volatile float fuelLph = -999, fuelL100 = -999;
  volatile double fuelL = 0, fuelKm = 0;  // since trip B reset (average consumption)
  // speed comparison: both sources separately, distances while both were live and moving
  volatile float obdKmh = -1, gpsKmh = -1;
  volatile double cmpObdKm = 0, cmpGpsKm = 0;
};
static Shared sh;
static storage::StateSaver stateSaver;
static storage::SettingsSaver settingsSaver;

// Boot timing: when each stage finished, in ms since the app started (serial 'y')
static struct { const char* stage; uint32_t ms; } bootMarks[16];
static volatile int bootMarkCount = 0;
static void bootMark(const char* stage) {
  if (bootMarkCount < 16) { bootMarks[bootMarkCount] = {stage, (uint32_t)millis()}; bootMarkCount = bootMarkCount + 1; }
}
static void printBootMarks() {
  Serial.print("[boot] ms:");
  for (int i = 0; i < bootMarkCount; i++) Serial.printf(" %s %lu", bootMarks[i].stage, (unsigned long)bootMarks[i].ms);
  Serial.println();
}

static void showToast(const char* msg) {
  sh.toast = msg;
  sh.toastAt = millis();
}

static void resetPeaks() {
  sh.peakRollL = 0; sh.peakRollR = 0; sh.peakPitchUp = 0; sh.peakPitchDn = 0;
  stateSaver.request();
}

static void resetTrip() { sh.maxKmh = 0; sh.tripKm = 0; stateSaver.request(); }
static void resetTripB() { sh.tripBKm = 0; sh.fuelL = 0; sh.fuelKm = 0; stateSaver.request(); }

// Fault code screen, menu: read the codes again.
static void refreshCodes() {
  if (obd::latest().state != obd::OBD_LIVE) { showToast("NO OBD CONNECTION"); return; }
  obd::requestDtcs();
  showToast("READING CODES");
}

// Fault code screen, menu: clear the codes. Not while driving, and not when there is nothing to
// clear - it would still reset the car's readiness monitors and what the engine has learned.
static void clearCodes() {
  const obd::Data od = obd::latest();
  const obd::Dtcs d = obd::dtcs();
  if (od.state != obd::OBD_LIVE) showToast("NO OBD CONNECTION");
  else if (!obd::fresh(od.speedMs) || od.speedKmh > 0) showToast("STOP THE CAR FIRST");
  else if (d.ok && !d.stored && !d.pending && d.mil <= 0) showToast("NO CODES TO CLEAR");
  else { obd::requestClearDtcs(); showToast("CLEARING CODES"); }
}

// dir +1 next, -1 previous
static void changeScreen(int dir) {
  sh.screen = (sh.screen + SCREEN_COUNT + dir) % SCREEN_COUNT;
}

// The trip and fuel sums live in `sh` (the render and SD tasks read them); only the sensor
// task changes them.
static trip::Totals totals() {
  trip::Totals t;
  t.tripKm = sh.tripKm; t.tripBKm = sh.tripBKm; t.odoKm = sh.odoKm; t.maxKmh = sh.maxKmh;
  t.fuelL = sh.fuelL; t.fuelKm = sh.fuelKm;
  t.cmpObdKm = sh.cmpObdKm; t.cmpGpsKm = sh.cmpGpsKm;
  return t;
}
static void setTotals(const trip::Totals& t) {
  sh.tripKm = t.tripKm; sh.tripBKm = t.tripBKm; sh.odoKm = t.odoKm; sh.maxKmh = t.maxKmh;
  sh.fuelL = t.fuelL; sh.fuelKm = t.fuelKm;
  sh.cmpObdKm = t.cmpObdKm; sh.cmpGpsKm = t.cmpGpsKm;
}

// Serial console (its own task): what changes the sensor task's state is handed over here
// and done on its next control tick, like the phone app's actions.
enum : uint32_t { CON_LEVEL = 1, CON_PEAKS = 2, CON_TRIP = 4, CON_TRIP_B = 8 };
static std::atomic<uint32_t> consoleCmds{0};
static std::atomic<int> consoleScreen{-1};   // screen to show, -1 = none asked for

// Let the phone app enroll and the sensors be remembered, for the next minute.
static void openPairing() {
  pairing::openWindow(millis());
  showToast("PAIRING OPEN 60 S");
}

static void startLevel() {
  if (sh.leveling) return;
  if (!sh.sensorOk) { showToast("NO SENSOR"); return; }
  tilt::startLevelCalibration();
  sh.leveling = true;
}

// ------------------------------------------------------------------ menu actions
static std::atomic<bool> updateStaged{false};   // SD task: a firmware update is on the card, restart to install it
static uint32_t restartAt = 0;   // sensor task: restart then (0 = not asked for)

static void runAction(menu::Action a, uint32_t now) {
  switch (a) {
    case menu::ACT_RESET_TRIP:    resetTrip(); showToast("TRIP RESET"); break;
    case menu::ACT_RESET_TRIP_B:  resetTripB(); showToast("TRIP B RESET"); break;
    case menu::ACT_RESET_AVERAGE: sh.cmpObdKm = 0; sh.cmpGpsKm = 0; showToast("AVERAGE RESET"); break;
    case menu::ACT_SET_LEVEL:     startLevel(); break;
    case menu::ACT_RESET_PEAKS:   resetPeaks(); showToast("PEAKS RESET"); break;
    case menu::ACT_REFRESH_CODES: refreshCodes(); break;
    case menu::ACT_CLEAR_CODES:   clearCodes(); break;
    case menu::ACT_PAIRING:       openPairing(); break;
    case menu::ACT_RESTART:       // the SD task gets a moment to write the trips first
      stateSaver.request(); showToast("RESTARTING"); restartAt = (now + 1500) | 1; break;
    default: break;
  }
}

// ------------------------------------------------------------------ sensor task
// Each tick takes whatever the remote IMU sent since the last one (batches of ~10
// every 40 ms); each sample is filtered with its own sample period.
static constexpr int MAX_BATCH = 16;

static PersistState saved;   // what is on the card now
static void sensorTask(void*) {
  touch::begin();   // ~170 ms of waits: here it doesn't hold up the first frame
  menu::Gestures gestures;
  uint32_t pressedAt = 0;   // when the menu button now held was first seen held
  uint32_t lastUs = micros();
  uint32_t n = 0;
  float pkPitch = 0, pkRoll = 0;           // low-passed for peak capture
  uint32_t lastNavMs = millis();
  uint32_t lastPrint = 0;
  TickType_t wake = xTaskGetTickCount();
  const uint32_t bootMs = millis();
  bool live = false;
  ImuSample batch[MAX_BATCH];
  Attitude a = tilt::attitude();
  trip::Computer tripComputer;
  esp_task_wdt_add(nullptr);   // a hang here (tilt, alarm, touch) restarts the device

  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(4));   // 250 Hz
    esp_task_wdt_reset();
    uint32_t nowUs = micros();
    float dt = (nowUs - lastUs) * 1e-6f;
    lastUs = nowUs;
    if (dt > 0.05f) dt = 0.05f;

    // ---- remote IMU: back after a gap -> re-seed (it may have been moved or restarted)
    const remote::Batch samples = remote::take(batch, MAX_BATCH);
    if (samples.live != live || samples.restarted) {
      live = samples.live;
      tilt::reseed();
      sh.sensorOk = false;
      Serial.printf("[imu] remote sensor %s\n", live ? "live" : "LOST");
    }
    for (int i = 0; i < samples.count; i++) {
      tilt::update(batch[i], samples.dt);
      if (tilt::seeding()) continue;   // attitude holds until the filter is seeded
      a = tilt::attitude();

      // peaks (filtered ~0.3 s so pot-holes don't register)
      float k = samples.dt / 0.3f;
      pkPitch += (a.pitch - pkPitch) * k;
      pkRoll += (a.roll - pkRoll) * k;
      if (millis() - bootMs > 4000 && !sh.leveling) {
        if (pkRoll < 0 && -pkRoll > sh.peakRollL) sh.peakRollL = -pkRoll;
        if (pkRoll > 0 && pkRoll > sh.peakRollR) sh.peakRollR = pkRoll;
        if (pkPitch > 0 && pkPitch > sh.peakPitchUp) sh.peakPitchUp = pkPitch;
        if (pkPitch < 0 && -pkPitch > sh.peakPitchDn) sh.peakPitchDn = -pkPitch;
      }
    }
    const auto level = tilt::levelState();
    if (sh.leveling && level != tilt::LevelState::Running) {
      sh.leveling = false;
      if (level == tilt::LevelState::Applied) {
        sh.levelSet = true;
        pkPitch = a.pitch;
        pkRoll = a.roll;
        resetPeaks();
        showToast("LEVEL SET");
      } else {
        showToast(level == tilt::LevelState::TimedOut ? "LEVEL TIMEOUT"
                  : level == tilt::LevelState::Moving ? "LEVEL: KEEP STILL"
                  : level == tilt::LevelState::BadAxis ? "CHECK FORWARD AXIS" : "LEVEL CANCELED");
      }
    }
    bool ok = live && !tilt::seeding();
    if (ok && !sh.sensorOk) { pkPitch = a.pitch; pkRoll = a.roll; }   // no ramp from stale values
    sh.sensorOk = ok;
    sh.pitch = a.pitch;
    sh.roll = a.roll;
    sh.adapt = a.adapt;

    // ~50 Hz: touch, button, buzzer
    if (++n % 5 == 0) {
      uint32_t now = millis();
      TouchPoint tp = touch::read();
      if (tp.canceled) gestures.cancel();
      const menu::Event ev = gestures.update(tp.down && !tp.canceled, tp.x, tp.y, now, (Screen)sh.screen);
      if (ev.type == menu::Event::PREV) changeScreen(-1);
      else if (ev.type == menu::Event::NEXT) changeScreen(1);
      else if (ev.type == menu::Event::ACTION) {
        Serial.printf("[menu] action %d after %lu ms on the button\n", ev.action, (unsigned long)(now - pressedAt));
        runAction(ev.action, now);
      }
      if (gestures.pressed() >= 0 && sh.menuPressed < 0) pressedAt = now;
      sh.menuOpen = gestures.open();
      sh.menuPressed = gestures.pressed();
      sh.holdProgress = gestures.progress();
      if (updateStaged.exchange(false)) restartAt = (now + 1500) | 1;   // long enough for the phone to hear of it
      if (restartAt && (int32_t)(now - restartAt) >= 0) esp_restart();
      if (const char* note = air::takeNotice()) showToast(note);   // calibrated in the app
      if (const char* note = pairing::takeNotice()) showToast(note);
      if (const obd::ClearResult cr = obd::takeClearResult()) showToast(cr == obd::CLEAR_DONE ? "CODES CLEARED" : "CODES NOT CLEARED");
      {   // fault codes: read on coming to their screen (and once the car is found there), then only on REFRESH
        static bool onDtc = false;
        const bool was = onDtc;
        onDtc = sh.screen == SCREEN_DTC;
        if (onDtc && obd::latest().state == obd::OBD_LIVE && (!was || !obd::dtcs().ms)) obd::requestDtcs();
      }

      // phone app (settings screen): actions, and the status it shows
      switch (blelink::takeCommand()) {
        case CMD_SET_LEVEL: startLevel(); break;
        case CMD_RESET_PEAKS: resetPeaks(); showToast("PEAKS RESET"); break;
        case CMD_RESET_TRIP: resetTrip(); showToast("TRIP RESET"); break;
        case CMD_RESET_TRIP_B: resetTripB(); showToast("TRIP B RESET"); break;
        default: break;
      }
      if (const uint32_t cc = consoleCmds.exchange(0)) {
        if (cc & CON_LEVEL) startLevel();
        if (cc & CON_PEAKS) resetPeaks();
        if (cc & CON_TRIP) resetTrip();
        if (cc & CON_TRIP_B) resetTripB();
      }
      if (const int scr = consoleScreen.exchange(-1); scr >= 0 && scr < SCREEN_COUNT) sh.screen = scr;
      blelink::setStatus(storage::mounted(), sh.sensorOk, sh.levelSet, tilt::levelState());
      double odo;
      if (blelink::takeOdo(odo)) { sh.odoKm = odo; stateSaver.request(); showToast("ODOMETER SET"); }
      blelink::setOdo(sh.odoKm);

      // GPS speed / heading / trip
      NavFix f = blelink::latest();
      bool fresh = f.seq && now - f.rxMs < NAV_STALE_MS;
      float navDt = (now - lastNavMs) * 1e-3f;
      lastNavMs = now;
      obd::Data od = obd::latest();
      // listen-only: speed and rpm come from the car's own frames, nothing else (the rest stays stale)
      const bool obdLive = od.state == obd::OBD_LIVE || od.state == obd::OBD_LISTEN;
      bool obdSpeed = obdLive && obd::fresh(od.speedMs, NAV_STALE_MS);
      sh.obdNote = od.state == obd::OBD_CAN_FAILED ? "CAN FAILED"
                 : od.state == obd::OBD_BUS_ERROR  ? "CAN BUS ERROR"
                 : od.state == obd::OBD_INIT       ? "OBD STARTING"
                 : od.state == obd::OBD_NO_ECU     ? "OBD NO ANSWER"
                 : od.state == obd::OBD_LISTEN     ? (obdSpeed ? nullptr : "CAN LISTEN")
                 : od.state == obd::OBD_SCANNING   ? "OBD FINDING ADAPTER"
                 : od.state == obd::OBD_CONNECTING ? "OBD CONNECTING"
                 : obdLive && !obdSpeed ? "OBD NO SPEED" : nullptr;

      // shown speed, trips, fuel use and the car-vs-GPS comparison (trip.cpp)
      {
        trip::Input in;
        in.dt = navDt;
        in.obdSpeed = obdSpeed;
        in.obdKmh = od.speedKmh;
        in.speedCorrPct = cfg.speedCorrPct;
        in.maf = obdLive && obd::fresh(od.mafMs, 3000);
        in.mafGs = od.mafGs;
        in.rpm = od.rpm;
        in.fuel = cfg.fuel;
        in.phone = blelink::connected();
        in.gpsSpeed = fresh && f.speedValid;
        in.gpsMs = f.speedMs;
        in.gpsAccMs = f.speedAccMs;
        trip::Totals t = totals();
        const trip::Output out = tripComputer.step(in, t);
        setTotals(t);
        sh.nav = out.nav;
        sh.speedKmh = out.speedKmh;
        sh.obdKmh = out.obdKmh;
        sh.gpsKmh = out.gpsKmh;
        sh.fuelLph = out.fuelLph;
        sh.fuelL100 = out.fuelL100;
        // the tilt filter takes accelerating / braking out of the pitch (OBD: faster and steadier than GPS)
        if (obdSpeed) tilt::setSpeed(out.carKmh / 3.6f, od.speedMs, 0);
        else if (in.gpsSpeed) tilt::setSpeed(f.speedMs, f.rxMs, 1);
      }

      // engine screen: OBD values
      {
        auto val = [&](float v, uint32_t ms, uint32_t maxAge) { return obdLive && obd::fresh(ms, maxAge) ? v : -999.f; };
        sh.obdState = od.state;
        sh.rpm = val(od.rpm, od.rpmMs, 3000);
        sh.gear = obdLive && obd::fresh(od.gearMs, 3000) && od.gear >= 1 && od.gear <= 9 ? od.gear : 0;
        sh.selector = obdLive && obd::fresh(od.selectorMs, 3000) ? od.selector : 0;
        sh.coolantC = val(od.coolantC, od.coolantMs, 10000);
        sh.intakeC = val(od.intakeC, od.intakeMs, 10000);
        sh.loadPct = val(od.loadPct, od.loadMs, 10000);
        sh.volts = val(od.volts, od.voltsMs, 20000);
      }

      if (fresh && f.courseValid) sh.courseDeg = f.courseDeg;
      else if (!fresh) sh.courseDeg = -1;   // keep last heading while stopped, drop it when data stops

      updateTiltAlarm(pkRoll, pkPitch, sh.sensorOk, sh.leveling, now);
    }

    // serial debug: 2 Hz
    if (millis() - lastPrint > 500) {
      lastPrint = millis();
      float gx, gy, gz;
      tilt::rawGravity(gx, gy, gz);
      if (sh.sensorOk)
        Serial.printf("pitch %6.1f  roll %6.1f  adapt %.2f  bump %d  acc[sensor] %+.2f %+.2f %+.2f  fps %.0f\n",
                      a.pitch, a.roll, a.adapt, a.bump, gx, gy, gz, sh.fps);
      else
        Serial.printf("no sensor (remote IMU %s)  fps %.0f\n", remote::connected() ? "connected, no data" : "not connected", sh.fps);
    }
  }
}

// ------------------------------------------------------------------ serial console
// Low priority, away from the sensor task: printing a log file from the card takes seconds,
// and reading a number waits for the rest of the line.
static void consoleTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20));
    while (Serial.available()) {
      int c = Serial.read();
      if (c == 'd') sh.debug = !sh.debug;
      else if (c == 'p') sh.testPattern = !sh.testPattern;
      else if (c == 'f') sh.fbCheck = true;
      else if (c == 'l') consoleCmds.fetch_or(CON_LEVEL);
      else if (c == 'r') consoleCmds.fetch_or(CON_PEAKS);
      else if (c >= '0' && c < '0' + SCREEN_COUNT) consoleScreen = c - '0';
      else if (c == 't') consoleCmds.fetch_or(CON_TRIP);
      else if (c == 'y') printBootMarks();
      else if (c == 'T') consoleCmds.fetch_or(CON_TRIP_B);
      else if (c == 'i') {
        remote::Stats rs = remote::stats();
        Serial.printf("[remote] %s%s, %lu packets, %lu samples, %lu lost, %lu overflow\n",
                      remote::connected() ? "connected" : "not connected", sh.sensorOk ? " (live)" : "",
                      (unsigned long)rs.packets, (unsigned long)rs.samples, (unsigned long)rs.lost,
                      (unsigned long)rs.overflow);
      }
      else if (c == 'v')
        Serial.printf("[state] screen %u, trip A %.2f km, max %.0f km/h, trip B %.2f km, fuel %.2f L over %.2f km, "
                      "compared %.2f km, odometer %.1f km, SD %s\n", sh.screen, sh.tripKm, sh.maxKmh, sh.tripBKm, sh.fuelL,
                      sh.fuelKm, sh.cmpGpsKm, (double)sh.odoKm,
                      !storage::mounted() ? "absent" : storage::hadError() ? "error since boot" : "mounted");
      else if (c == 'a') {
        const air::Data d = air::latest();
        Serial.printf("[air] %s%s, %lu packets, %lu lost, supply %u mV; left %.1f psi (status %u, %.0f mV), "
                      "right %.1f psi (status %u, %.0f mV)\n", air::connected() ? "connected" : "not connected",
                      d.live ? " (live)" : "", (unsigned long)d.packets, (unsigned long)d.lost, d.supplyMv,
                      d.psi[0], d.status[0], d.mv[0], d.psi[1], d.status[1], d.mv[1]);
      }
      else if (c == 'e') ecoflow::printStatus();
      else if (c == 'u') {   // "u<digits>": EcoFlow account user ID (saved to config.txt like a phone app change)
        char line[48] = "ecoflow_user=";
        size_t n = strlen(line);
        uint32_t t0 = millis();
        while (n < sizeof line - 1 && millis() - t0 < 500) {
          int d = Serial.read();
          if (d < 0) { delay(2); continue; }
          if (d == '\n' || d == '\r') break;
          line[n++] = (char)d;
        }
        line[n] = 0;
        if (settings::update(line))
          Serial.printf("[ef] ecoflow_user %s\n", cfg.ecoflowUser[0] ? "set" : "cleared");
        else Serial.println("[ef] invalid user ID");
      }
      else if (c == 'C') {   // "C<key> = <value>": any config.txt setting, saved like a phone app change
        char line[128];
        size_t n = 0;
        uint32_t t0 = millis();
        while (n < sizeof line - 1 && millis() - t0 < 500) {
          int d = Serial.read();
          if (d < 0) { delay(2); continue; }
          if (d == '\n' || d == '\r') break;
          line[n++] = (char)d;
        }
        line[n] = 0;
        Serial.printf("[config] %s: %s (some settings need a restart)\n", line,
                      settings::update(line) ? "set" : "rejected");
      }
      else if (c == 'w') openPairing();
      else if (c == 'W') { pairing::forget(); Serial.println("[pair] pairing forgotten: the BLE link is open"); }
      else if (c == 'k') obd::requestSelfTest();
      else if (c == 'x') obd::requestSniff();
      else if (c == 'n') obd::printStatus();
      else if (c == 's') storage::listFiles();
      else if (c == 'o') storage::printFile("obd.txt", 32 * 1024);
      else if (c == 'b') {   // "b" = end of the probe log, "b<KB>" = that many KB from its end
        long kb = Serial.parseInt();
        storage::printFile("probe.txt", (kb > 0 ? kb : 32) * 1024);
      }
      else if (c == 'g') {   // newest drive log (the current one is still being written)
        char name[24];
        uint32_t no = saved.logNo;
        for (int k = 0; k < 2 && no > 0; k++, no--) {
          snprintf(name, sizeof name, "logs/%05lu.csv", (unsigned long)no);
          storage::printFile(name, 8 * 1024);
        }
      }
      else if (c == 'c') {   // "c<number>": that drive log
        char name[24];
        snprintf(name, sizeof name, "logs/%05ld.csv", Serial.parseInt());
        storage::printFile(name, 256 * 1024);
      }
      else if (c == 'm')
        Serial.printf("[mem] internal free %u KB (largest %u KB), DMA free %u KB (largest %u KB), PSRAM %u KB\n",
                      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                      (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
                      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                      (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                      (unsigned)(ESP.getFreePsram() / 1024));
    }
  }
}

// ------------------------------------------------------------------ render task
static void stripCb(uint16_t* buf, int y0, int rows, void* ctx) {
  ui::renderStrip(buf, y0, rows, *(const UiState*)ctx);
}
static uint32_t hashCb(int y0, int rows, void* ctx) {
  return ui::stripHash(y0, rows, *(const UiState*)ctx);
}
// Whole-degree readout with hysteresis: the shown value only moves once the
// angle is clearly past the rounding boundary, so the number never flickers.
static float holdDeg(float shown, float v) {
  return fabsf(v - shown) > 0.5f + DISPLAY_HYST_DEG ? roundf(v) : shown;
}

// Write a new level reference to flash. The RGB panel must be stopped for that
// (see board::displayPause), so the screen blanks for a moment.
static void saveLevel() {
  uint32_t t0 = millis();
  board::setBacklight(0);
  board::displayPause();
  tilt::commitSave();
  bool ok = board::displayResume();
  Serial.printf("[level] saved to flash in %u ms%s\n", (unsigned)(millis() - t0), ok ? "" : " - display restart FAILED");
  if (!ok) { delay(100); esp_restart(); }   // should not happen; a reboot recovers the display
}

// A firmware installed by the last update has shown frames for a while: tell the bootloader
// to keep it. A flash write like saveLevel(), so the screen blanks for a moment.
static void keepUpdate() {
  board::setBacklight(0);
  board::displayPause();
  ota::confirm();
  if (!board::displayResume()) { delay(100); esp_restart(); }
}

static void renderTask(void*) {
  bool backlightOff = true;    // setup() leaves it off
  bool firstFrame = true;
  bool backgroundsReady = false;
  uint8_t backlight = 0;       // level set now (follows cfg.backlight, changed in the phone app)
  UiState st;
  uint32_t last = micros();
  const uint32_t bootMs = millis();
  float fpsAcc = 0; int fpsN = 0;
  esp_task_wdt_add(nullptr);   // a frozen screen restarts the device

  for (;;) {
    esp_task_wdt_reset();
    // a newly installed firmware has run long enough: keep it (flash write, the display pauses)
    if (backgroundsReady && ota::onTrial() && millis() > ota::TRIAL_MS) { keepUpdate(); backlightOff = true; }
    // without an SD card the level goes to internal flash (display must pause for that)
    if (!storage::mounted() && tilt::hasUnsavedLevel()) { saveLevel(); backlightOff = true; }
    uint32_t nowUs = micros();
    float dt = (nowUs - last) * 1e-6f;
    last = nowUs;
    // smoothing is done in the tilt filter; only the readout hysteresis here
    st.pitch = holdDeg(st.pitch, sh.pitch);
    st.roll = holdDeg(st.roll, sh.roll);
    st.peakRollL = sh.peakRollL; st.peakRollR = sh.peakRollR;
    st.peakPitchUp = sh.peakPitchUp; st.peakPitchDn = sh.peakPitchDn;
    st.screen = (Screen)sh.screen;
    st.menuOpen = sh.menuOpen;
    st.menuPressed = sh.menuPressed;
    st.holdProgress = sh.holdProgress;
    st.leveling = sh.leveling;
    st.levelSet = sh.levelSet;
    st.sensorOk = sh.sensorOk;
    st.updatePct = (int8_t)ota::percent();
    st.toast = sh.toast;
    st.toastAge = (millis() - sh.toastAt) * 1e-3f;
    if (st.toast && st.toastAge > 3.f) sh.toast = nullptr;
    st.t = (millis() - bootMs) * 1e-3f;
    st.adapt = sh.adapt;
    st.fps = sh.fps;
    st.debug = sh.debug;
    st.testPattern = sh.testPattern;
    st.nav = sh.nav;
    st.obdNote = sh.obdNote;
    st.speedKmh = sh.speedKmh;
    st.maxKmh = sh.maxKmh;
    st.tripKm = sh.tripKm;
    st.tripBKm = sh.tripBKm;
    st.obdState = sh.obdState;
    // rpm arrives a few times a second: ease towards it so the rev needle sweeps
    st.gear = sh.gear;
    st.selector = sh.selector;
    if (sh.rpm < -900 || st.rpm < -900) st.rpm = sh.rpm;
    else st.rpm += (sh.rpm - st.rpm) * fminf(1.f, dt / 0.15f);
    st.coolantC = sh.coolantC; st.volts = sh.volts;
    st.intakeC = sh.intakeC; st.loadPct = sh.loadPct;
    st.fuelLph = sh.fuelLph; st.fuelL100 = sh.fuelL100;
    st.avgL100 = sh.fuelKm >= 1. ? sh.fuelL / sh.fuelKm * 100. : -999;
    st.obdKmh = sh.obdKmh; st.gpsKmh = sh.gpsKmh;
    st.cmpKm = sh.cmpGpsKm;
    st.speedCorrPct = cfg.speedCorrPct;
    if (!trip::comparison(totals(), st.speedCorrPct, st.cmpPct, st.cmpSuggestPct)) st.cmpPct = st.cmpSuggestPct = -999;
    if (st.screen == SCREEN_DTC) {   // fault codes
      static_assert(DTC_SHOWN <= obd::DTC_MAX, "the screen lists more codes than obd keeps");
      const obd::Dtcs d = obd::dtcs();
      st.dtcState = st.obdState != obd::OBD_LIVE ? DTC_NO_CAR : !d.ms ? DTC_READING : d.ok ? DTC_READ : DTC_NO_ANSWER;
      st.dtcMil = d.mil;
      st.dtcCount[0] = d.stored; st.dtcCount[1] = d.pending;
      for (int i = 0; i < DTC_SHOWN; i++) {
        obdproto::dtcText(d.storedCode[i], st.dtc[0][i]);
        obdproto::dtcText(d.pendingCode[i], st.dtc[1][i]);
      }
    }
    {   // EcoFlow Delta 2 (power screen)
      const ecoflow::Data e = ecoflow::latest();
      const uint32_t nowMs = millis();
      const auto& live = e.live;
      const bool pd = live.inW >= 0 && nowMs - live.pdMs < EF_STALE_MS;
      const bool ems = nowMs - live.emsMs < EF_STALE_MS;
      st.efState = e.state;
      st.efNote = e.note;
      st.efSoc = e.charge(nowMs);
      st.efInW = pd ? live.inW : -1;
      st.efOutW = pd ? live.outW : -1;
      st.efAcInW = pd ? live.acInW : -1;
      st.efDcInW = pd ? live.dcInW : -1;
      st.efLimit = ems ? live.chargeLimit : -1;
      const bool charging = pd && live.inW > 0 && live.inW >= live.outW;
      st.efMinutes = !ems ? -1 : charging ? live.minToFull : live.minToEmpty;
    }
    {   // air bags
      const air::Data d = air::latest();
      for (int i = 0; i < AIR_LINK_CHANNELS; i++) {
        const uint8_t cell = !d.live ? AIRCELL_NO_SENSOR
                           : d.status[i] == AIR_OK ? AIRCELL_OK
                           : d.status[i] == AIR_WIRE ? AIRCELL_WIRE
                           : d.status[i] == AIR_OVER ? AIRCELL_OVER : AIRCELL_NO_SUPPLY;
        if (cell == AIRCELL_OK)   // no hysteresis from a value that was not shown
          st.airPsi[i] = st.airCell[i] == AIRCELL_OK ? holdDeg(st.airPsi[i], d.psi[i]) : roundf(d.psi[i]);
        st.airCell[i] = cell;
      }
    }
    // heading: ease along the shortest way round, so the compass ring turns smoothly
    if (sh.courseDeg < 0) st.courseDeg = -1;
    else if (st.courseDeg < 0) st.courseDeg = sh.courseDeg;
    else {
      float d = fmodf(sh.courseDeg - st.courseDeg + 540.f, 360.f) - 180.f;
      float c = st.courseDeg + d * fminf(1.f, dt / 0.25f);
      if (fabsf(d) < 0.05f) c = sh.courseDeg;
      st.courseDeg = fmodf(c + 360.f, 360.f);
    }

    ui::prepare(st);
    if (board::drawFrame(ui::background(st), stripCb, hashCb, &st) < 0) {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (backlightOff) {   // back on once a complete frame is in the new buffers
      board::waitFrame();
      backlight = cfg.backlight;
      if (firstFrame) {          // power-up: show it at once
        firstFrame = false;
        board::setBacklight(backlight);
        bootMark("first-frame");
      } else {
        board::fadeBacklight(0, backlight, 400);
      }
      backlightOff = false;
    } else if (cfg.backlight != backlight) {
      backlight = cfg.backlight;
      board::setBacklight(backlight);
    }

    if (sh.fbCheck) {   // frame-buffer readback: is every row really drawn?
      sh.fbCheck = false;
      board::waitFrame();
      float e, o;
      board::rowParityCheck(140, 310, 200, 370, e, o);
      Serial.printf("[fb] solid area   even rows %.0f  odd rows %.0f (0..255)\n", e, o);
      board::rowParityCheck(0, 0, 480, 480, e, o);
      Serial.printf("[fb] whole frame  even rows %.0f  odd rows %.0f\n", e, o);
    }

    // static layers not drawn yet (after power-up or a settings change): one per frame
    if (!ui::buildNext() && !backgroundsReady) { backgroundsReady = true; bootMark("backgrounds"); }

    fpsAcc += dt; fpsN++;
    if (fpsAcc > 1.f) { sh.fps = fpsN / fpsAcc; fpsAcc = 0; fpsN = 0; }
  }
}

// ------------------------------------------------------------------ SD card

static PersistState currentState() {
  PersistState p = saved;
  p.peakRollL = sh.peakRollL; p.peakRollR = sh.peakRollR;
  p.peakPitchUp = sh.peakPitchUp; p.peakPitchDn = sh.peakPitchDn;
  p.maxKmh = sh.maxKmh; p.tripKm = sh.tripKm; p.tripBKm = sh.tripBKm;
  p.fuelL = sh.fuelL; p.fuelKm = sh.fuelKm;
  p.odoKm = sh.odoKm;
  p.screen = sh.screen;
  return p;
}

// The stored BLE pairing; until this ran, the link accepts nothing.
static void loadPairing() {
  pairing::Store p;
  char text[512];
  if (storage::loadLink(text, sizeof text) && !pairing::parse(text, p)) Serial.println("[pair] stored pairing unreadable");
  Serial.printf("[pair] phone %s, tilt sensor %s, air sensor %s\n", p.hasKey ? "paired" : "open",
                p.hasSensor[pairing::SENSOR_IMU] ? "paired" : "open", p.hasSensor[pairing::SENSOR_AIR] ? "paired" : "open");
  pairing::load(p);
}

static void loadFromSd() {
  if (!storage::begin()) return;
  float m[9];
  if (storage::loadLevel(m)) {
    tilt::setMount(m);
    sh.levelSet = true;
    Serial.println("[sd] level reference loaded");
  } else if (tilt::getMount(m)) {   // first run with a card: copy the one from flash
    settingsSaver.queueLevel(m);
  }
  if (storage::loadState(saved)) {
    sh.peakRollL = saved.peakRollL; sh.peakRollR = saved.peakRollR;
    sh.peakPitchUp = saved.peakPitchUp; sh.peakPitchDn = saved.peakPitchDn;
    sh.maxKmh = saved.maxKmh; sh.tripKm = saved.tripKm; sh.tripBKm = saved.tripBKm;
    if (saved.screen < SCREEN_COUNT) sh.screen = saved.screen;
    sh.fuelL = saved.fuelL; sh.fuelKm = saved.fuelKm;
    sh.odoKm = saved.odoKm;
    Serial.printf("[sd] state loaded: trip A %.1f km, trip B %.1f km, max %.0f km/h, screen %u\n", saved.tripKm,
                  saved.tripBKm, saved.maxKmh, saved.screen);
  }
}

static void fmtOpt(char* b, size_t n, bool ok, const char* fmt, float v) {
  if (ok) snprintf(b, n, fmt, v); else b[0] = 0;
}

// Low priority: level reference, peaks/trip, drive log. SD writes can take
// tens of ms, so none of this runs in the sensor or render task.
static void storageTask(void*) {
  // Drive log: opened here, and started / stopped when the phone app switches it.
  bool logOn = false, logRequested = false;
  auto stopLog = [&](bool failed) {
    logOn = false;
    if (!storage::logClose() || failed) {
      Serial.println("[sd] drive log write FAILED, toggle logging to retry");
      showToast("LOG WRITE FAILED");
    }
  };
  auto updateLog = [&] {
    if (cfg.log == logRequested) return;
    logRequested = cfg.log;
    if (!logRequested) { stopLog(false); return; }
    uint32_t next = saved.logNo + 1;
    logOn = storage::logOpen(next,
                     "t_s,pitch,roll,speed_kmh,speed_src,course,rpm,coolant_c,intake_c,load_pct,throttle_pct,obd_volts,maf_gs,fuel_lph,gear,selector,trip_a_km,trip_b_km,air_left_psi,air_right_psi\n");
    if (!logOn) { showToast("LOG OPEN FAILED"); return; }
    saved.logNo = next;
    stateSaver.request();
  };
  updateLog();
  {
    char b[80];
    int n = snprintf(b, sizeof b, "\n=== power-up, drive log %05lu, firmware %s ===\n", (unsigned long)saved.logNo,
                     FW_VERSION_STR);
    storage::appendText("obd.txt", b, n);
    if (obd::probing()) storage::appendText("probe.txt", b, n, 32u << 20);
  }
  uint32_t lastLog = 0, lastSync = millis(), lastObd = 0;
  pairing::Store link;        // BLE pairing waiting for the card
  bool linkPending = false;
  uint32_t linkAttempt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    uint32_t now = millis();

    updateLog();

    const bool linkChanged = pairing::takeChange(link);   // a newer one replaces a failed write
    if (linkChanged || (linkPending && now - linkAttempt >= 2000)) {
      char body[128];
      pairing::format(link, body, sizeof body);
      linkAttempt = now;
      linkPending = !storage::saveLink(body);
      if (linkPending && linkChanged) {
        Serial.println("[sd] pairing save FAILED");
        showToast("SD WRITE FAILED");
      }
    }

    // firmware update from the phone (ota.h): once complete, onto the card and restart
    switch (ota::poll(now, sh.speedKmh > ota::MOVING_KMH)) {
      case ota::STEP_SAVE: {
        blelink::otaNotify();
        size_t n;
        const uint8_t* sha;
        const uint8_t* image = ota::image(n, sha);
        const uint32_t t0 = millis();
        const bool ok = image && storage::stageUpdate(image, n, sha);
        Serial.printf("[ota] %u bytes %s in %u ms\n", (unsigned)n, ok ? "written to the card" : "- card write FAILED",
                      (unsigned)(millis() - t0));
        if (ok) {   // the restart loses nothing: trips and peaks first
          stateSaver.request();
          stateSaver.poll(millis(), saved, currentState);
        }
        ota::saved(ok);
        blelink::otaNotify();
        if (ok) updateStaged = true; else showToast("UPDATE FAILED");
        break;
      }
      case ota::STEP_CHANGED:
        blelink::otaNotify();
        if (ota::state() == ota::FAILED) showToast("UPDATE FAILED");
        break;
      default:
        break;
    }

    float m[9];
    if (tilt::takePendingLevel(m)) settingsSaver.queueLevel(m);
    if (!settingsSaver.poll(now)) showToast("SD WRITE FAILED");

    if (!stateSaver.poll(now, saved, currentState)) {
      Serial.println("[sd] state save FAILED");
      showToast("SD WRITE FAILED");
    }

    if (logOn && now - lastLog >= (uint32_t)(cfg.logIntervalS * 1000)) {
      lastLog = now;
      obd::Data o = obd::latest();
      bool live = o.state == obd::OBD_LIVE || o.state == obd::OBD_LISTEN;
      char spd[8], crs[8], rpm[8], cool[8], intk[8], load[8], thr[8], volt[8], maf[8], fuel[8], gear[4], airL[8], airR[8], line[256];
      fmtOpt(spd, sizeof spd, sh.speedKmh >= 0, "%.0f", sh.speedKmh);
      fmtOpt(crs, sizeof crs, sh.courseDeg >= 0, "%.0f", sh.courseDeg);
      fmtOpt(rpm, sizeof rpm, live && obd::fresh(o.rpmMs), "%.0f", o.rpm);
      fmtOpt(cool, sizeof cool, live && obd::fresh(o.coolantMs, 10000), "%.0f", o.coolantC);
      fmtOpt(intk, sizeof intk, live && obd::fresh(o.intakeMs, 10000), "%.0f", o.intakeC);
      fmtOpt(load, sizeof load, live && obd::fresh(o.loadMs, 10000), "%.0f", o.loadPct);
      fmtOpt(thr, sizeof thr, live && obd::fresh(o.throttleMs, 10000), "%.0f", o.throttlePct);
      fmtOpt(volt, sizeof volt, live && obd::fresh(o.voltsMs, 20000), "%.1f", o.volts);
      fmtOpt(maf, sizeof maf, live && obd::fresh(o.mafMs), "%.2f", o.mafGs);
      fmtOpt(fuel, sizeof fuel, sh.fuelLph > -900, "%.2f", sh.fuelLph);
      fmtOpt(gear, sizeof gear, sh.gear > 0, "%.0f", sh.gear);
      const air::Data ad = air::latest();   // empty without a valid reading
      fmtOpt(airL, sizeof airL, ad.ok(0), "%.1f", ad.psi[0]);
      fmtOpt(airR, sizeof airR, ad.ok(1), "%.1f", ad.psi[1]);
      const char sel[2] = {sh.selector, 0};
      const char* src = sh.nav == NAV_OBD ? "obd" : sh.nav == NAV_LIVE ? "gps" : "";
      char pit[8], rol[8];   // empty while there is no sensor
      fmtOpt(pit, sizeof pit, sh.sensorOk, "%.1f", sh.pitch);
      fmtOpt(rol, sizeof rol, sh.sensorOk, "%.1f", sh.roll);
      snprintf(line, sizeof line, "%.1f,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%.3f,%.3f,%s,%s\n", now * 1e-3f, pit,
               rol, spd, src, crs, rpm, cool, intk, load, thr, volt, maf, fuel, gear, sel, (double)sh.tripKm,
               (double)sh.tripBKm, airL, airR);
      if (!storage::logWrite(line)) stopLog(true);
    }
    if (logOn && now - lastSync >= LOG_SYNC_S * 1000) {
      lastSync = now;
      if (!storage::logSync()) stopLog(true);
    }
    if (now - lastObd >= 2000) {
      lastObd = now;
      static char* ob = (char*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      size_t n = ob ? obd::takeLog(ob, 4096) : 0;
      if (n) storage::appendText("obd.txt", ob, n);
      static char* cb = (char*)heap_caps_malloc(16384, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      // At most the ring's 64 KB per pass, and stop once it is empty: new frames keep arriving
      // while a chunk is written (~265 lines/s), so "until nothing is left" never ended and this
      // task stopped saving the drive log, trips and config.
      for (int k = 0; cb && k < 4 && (n = obd::takeCan(cb, 16384)) > 0; k++) {
        if (!storage::appendText("can.txt", cb, n, CAN_LOG_MAX_BYTES) || n < 16384) break;
      }
      n = ob ? obd::takeProbe(ob, 4096) : 0;
      if (n) storage::appendText("probe.txt", ob, n, 32u << 20);
      n = ob ? ecoflow::takeLog(ob, 4096) : 0;
      if (n) storage::appendText("ecoflow.txt", ob, n);
    }
  }
}

// ------------------------------------------------------------------ setup
static void* psAlloc(size_t n) { return heap_caps_aligned_alloc(64, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

void setup() {
  bootMark("setup");
  Serial.begin(115200);
  Serial.printf("\n[boot] TrailDash %s  PSRAM %u KB free\n", FW_VERSION_STR, (unsigned)(ESP.getFreePsram() / 1024));

  gfx.beginRecord();   // allocate the display list early so it lands in internal RAM
  gfx.endRecord();
  // All flash (NVS) access must happen before the RGB display starts.
  // The panel's reset and wake-up waits are filled with the other start-up work.
  board::begin();
  tilt::begin();
  sh.levelSet = tilt::isLevelCalibrated();
  ota::onTrial();   // reads flash: looked up here, asked later
  board::setBacklight(0);
  bootMark("board");
  if (!board::reserveDisplayMemory()) Serial.println("[boot] strip buffer alloc FAILED");
  // BLE also before the display: the BT stack touches NVS (PHY calibration).
  if (!blelink::begin()) Serial.println("[boot] BLE init FAILED");
  bootMark("ble");
  Serial.printf("[mem] internal DMA free %u KB, largest block %u KB\n",
                (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));
  board::displayWake();
  if (!ui::begin(psAlloc, board::flushCache)) Serial.println("[boot] UI buffer alloc FAILED (PSRAM?)");
  bootMark("ui");
  if (!board::displayBegin()) Serial.println("[boot] display init FAILED");
  bootMark("panel");
  // SD card after the display (shares the panel's init SPI pins), before the first frame (settings, screen)
  loadFromSd();
  loadPairing();
  bootMark("sd");
  // A firmware update waiting on the card: install it now, while nothing is shown yet. The
  // panel is stopped for it (flash access) and the device restarts into the new firmware.
  if (storage::updateStaged()) {
    bool failed = false;
    board::displayPause();
    if (ota::installStaged(failed)) { delay(100); esp_restart(); }
    if (!board::displayResume()) Serial.println("[boot] display restart FAILED");
    if (failed) showToast("UPDATE FAILED");
  }
  if (!storage::mounted()) showToast("NO SD CARD");
  else if (storage::hadError()) showToast("SD CONFIG FAILED");

  xTaskCreatePinnedToCore(renderTask, "render", 8192, nullptr, 3, nullptr, 0);
  xTaskCreatePinnedToCore(sensorTask, "sensors", 6144, nullptr, 5, nullptr, 1);
  // Internal RAM is nearly all taken by the display (strips, bounce buffers, display list)
  // and the BT controller. From here on, ordinary mallocs above 256 B (NimBLE client, FILE
  // buffers, std::string...) go to PSRAM; DMA buffers ask for internal memory explicitly.
  heap_caps_malloc_extmem_enable(256);
  ecoflow::begin();   // BLE central: EcoFlow Delta 2; sets up the scan the ELM adapter search shares
  obd::begin();       // CAN bus, or the BLE ELM327 adapter (obd_elm) (no flash access)
  // stack in PSRAM: this task never runs while flash is written (it only exists with a card)
  if (storage::mounted())
    xTaskCreatePinnedToCoreWithCaps(storageTask, "sd", 6144, nullptr, 1, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  // stack in PSRAM like the others: while flash is written (level saved without a card) the
  // display is paused and no other task runs
  xTaskCreatePinnedToCoreWithCaps(consoleTask, "console", 6144, nullptr, 1, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void loop() { vTaskDelay(portMAX_DELAY); }
