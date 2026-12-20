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
#include "health.h"
#include "imu_log.h"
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
#include "text_ring.h"
#include "trip.h"
#include "vehicle.h"
#include "version.h"

// ------------------------------------------------------------------ shared state
// The vehicle state (vehicle.h): `vs` belongs to the sensor task, which publishes a copy after
// every tick; every other task reads `vehicle`. setup() fills `vs` before the tasks start.
static Vehicle vs;
static Published<Vehicle> vehicle;

// Start-up failures and running margins (health.h). `boot` is filled by setup() before the
// tasks read it; the three times are each written by their own task.
static health::Boot boot;
static TaskHandle_t taskHandle[health::TASK_COUNT] = {};
static std::atomic<uint32_t> sensorTickMaxUs{0}, frameMaxMs{0}, sdLoopMaxMs{0};
static void raise(std::atomic<uint32_t>& max, uint32_t v) { if (v > max.load(std::memory_order_relaxed)) max = v; }

// Switches and counters that tasks hand each other one at a time.
struct Shared {
  std::atomic<bool> debug{false};
  std::atomic<float> fps{0};
  std::atomic<bool> testPattern{false};
  std::atomic<bool> fbCheck{false};
};
static Shared sh;

// The message over the screen, from any task: text and time change together, so a new one is
// never shown with the age of the one before (and so dropped at once).
struct Toast { const char* text = nullptr; uint32_t at = 0; };
static Published<Toast> toast;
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
  toast.publish({msg, (uint32_t)millis()});
}

// IMU recording (imu_log.h, config.txt: imu_log): the sensor task appends what it feeds the tilt
// filter, the SD task writes it to imu.bin. A full buffer drops whole records and says how many.
static constexpr size_t IMU_LOG_BUF = 64 * 1024;   // ~20 s
static TextRing imuRing;                           // PSRAM; guarded by imuMux
static portMUX_TYPE imuMux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t imuDropped = 0, imuDroppedTotal = 0;   // guarded by imuMux
static void imuRecord(const imulog::Record& r) {
  if (!imuRing.ready()) return;
  portENTER_CRITICAL(&imuMux);
  bool ok = true;
  if (imuDropped) {
    const imulog::Record g = imulog::dropped(millis(), imuDropped);
    ok = imuRing.push((const char*)g.bytes, g.n);
    if (ok) imuDropped = 0;
  }
  if (!ok || !imuRing.push((const char*)r.bytes, r.n)) { imuDropped++; imuDroppedTotal++; }
  portEXIT_CRITICAL(&imuMux);
}
// What the filter starts from: at power-up, and again with every new mount.
static void imuRecordStart() {
  float m[9];
  const bool stored = tilt::getMount(m);
  imuRecord(imulog::start(millis(), m, stored, cfg.remoteForward));
}
static size_t takeImu(char* out, size_t size) {   // SD task; the copy runs without the lock (text_ring.h)
  portENTER_CRITICAL(&imuMux);
  const size_t n = imuRing.ready() ? imuRing.begin(size) : 0;
  portEXIT_CRITICAL(&imuMux);
  if (!n) return 0;
  imuRing.copy(out, n);
  portENTER_CRITICAL(&imuMux);
  imuRing.end(n);
  portEXIT_CRITICAL(&imuMux);
  return n;
}

// The margins as they are now (any task: serial 'm', and the SD task for obd.txt).
static health::Margins sampleMargins() {
  health::Margins m;
  for (int t = 0; t < health::TASK_COUNT; t++)
    if (taskHandle[t]) m.stackFree[t] = (uint32_t)uxTaskGetStackHighWaterMark(taskHandle[t]);
  m.stackFree[health::T_OBD] = obd::stackFree();
  m.dmaFreeMin = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  m.dmaLargest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  m.sensorTickMaxUs = sensorTickMaxUs;
  m.frameMaxMs = frameMaxMs;
  m.sdLoopMaxMs = sdLoopMaxMs;
  const remote::Stats rs = remote::stats();
  m.imuLost = rs.lost;
  m.imuOverflow = rs.overflow;
  m.canRxLost = obd::framesLost();
  portENTER_CRITICAL(&imuMux);
  const uint32_t imuRecords = imuDroppedTotal;
  portEXIT_CRITICAL(&imuMux);
  m.logDropped = obd::linesDropped() + imuRecords;
  return m;
}

static void resetPeaks() {
  vs.peakRollL = 0; vs.peakRollR = 0; vs.peakPitchUp = 0; vs.peakPitchDn = 0;
  stateSaver.request();
}

static void resetTrip() { vs.maxKmh = 0; vs.tripKm = 0; stateSaver.request(); }
static void resetTripB() { vs.tripBKm = 0; vs.fuelL = 0; vs.fuelKm = 0; stateSaver.request(); }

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
  vs.screen = (vs.screen + SCREEN_COUNT + dir) % SCREEN_COUNT;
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
  if (vs.leveling) return;
  if (!vs.sensorOk) { showToast("NO SENSOR"); return; }
  tilt::startLevelCalibration();
  imuRecord(imulog::event(imulog::LEVEL, millis()));
  vs.leveling = true;
}

// ------------------------------------------------------------------ menu actions
static std::atomic<bool> updateStaged{false};   // SD task: a firmware update is on the card, restart to install it
static uint32_t restartAt = 0;   // sensor task: restart then (0 = not asked for)

static void runAction(menu::Action a, uint32_t now) {
  switch (a) {
    case menu::ACT_RESET_TRIP:    resetTrip(); showToast("TRIP RESET"); break;
    case menu::ACT_RESET_TRIP_B:  resetTripB(); showToast("TRIP B RESET"); break;
    case menu::ACT_RESET_AVERAGE: vs.cmpObdKm = 0; vs.cmpGpsKm = 0; showToast("AVERAGE RESET"); break;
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
  imuRecordStart();

  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(4));   // 250 Hz
    esp_task_wdt_reset();
    uint32_t nowUs = micros();
    if (n) raise(sensorTickMaxUs, nowUs - lastUs);   // 4000 when on time
    lastUs = nowUs;

    // ---- remote IMU: back after a gap -> re-seed (it may have been moved or restarted)
    const remote::Batch samples = remote::take(batch, MAX_BATCH);
    if (samples.live != live || samples.restarted) {
      live = samples.live;
      tilt::reseed();
      imuRecord(imulog::event(imulog::RESEED, millis()));
      vs.sensorOk = false;
      Serial.printf("[imu] remote sensor %s\n", live ? "live" : "LOST");
    }
    if (samples.count) imuRecord(imulog::samples(millis(), samples.dt, batch, samples.count));
    for (int i = 0; i < samples.count; i++) {
      tilt::update(batch[i], samples.dt);
      if (tilt::seeding()) continue;   // attitude holds until the filter is seeded
      a = tilt::attitude();

      // peaks (filtered ~0.3 s so pot-holes don't register)
      float k = samples.dt / 0.3f;
      pkPitch += (a.pitch - pkPitch) * k;
      pkRoll += (a.roll - pkRoll) * k;
      if (millis() - bootMs > 4000 && !vs.leveling) {
        if (pkRoll < 0 && -pkRoll > vs.peakRollL) vs.peakRollL = -pkRoll;
        if (pkRoll > 0 && pkRoll > vs.peakRollR) vs.peakRollR = pkRoll;
        if (pkPitch > 0 && pkPitch > vs.peakPitchUp) vs.peakPitchUp = pkPitch;
        if (pkPitch < 0 && -pkPitch > vs.peakPitchDn) vs.peakPitchDn = -pkPitch;
      }
    }
    const auto level = tilt::levelState();
    if (vs.leveling && level != tilt::LevelState::Running) {
      vs.leveling = false;
      if (level == tilt::LevelState::Applied) {
        vs.levelSet = true;
        imuRecordStart();   // the new mount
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
    if (ok && !vs.sensorOk) { pkPitch = a.pitch; pkRoll = a.roll; }   // no ramp from stale values
    vs.sensorOk = ok;
    vs.pitch = a.pitch;
    vs.roll = a.roll;
    vs.adapt = a.adapt;

    // ~50 Hz: touch, button, buzzer
    if (++n % 5 == 0) {
      uint32_t now = millis();
      TouchPoint tp = touch::read();
      if (tp.canceled) gestures.cancel();
      const menu::Event ev = gestures.update(tp.down && !tp.canceled, tp.x, tp.y, now, (Screen)vs.screen);
      if (ev.type == menu::Event::PREV) changeScreen(-1);
      else if (ev.type == menu::Event::NEXT) changeScreen(1);
      else if (ev.type == menu::Event::ACTION) {
        Serial.printf("[menu] action %d after %lu ms on the button\n", ev.action, (unsigned long)(now - pressedAt));
        runAction(ev.action, now);
      }
      if (gestures.pressed() >= 0 && vs.menuPressed < 0) pressedAt = now;
      vs.menuOpen = gestures.open();
      vs.menuPressed = gestures.pressed();
      vs.holdProgress = gestures.progress();
      if (updateStaged.exchange(false)) restartAt = (now + 1500) | 1;   // long enough for the phone to hear of it
      if (restartAt && (int32_t)(now - restartAt) >= 0) esp_restart();
      if (const char* note = air::takeNotice()) showToast(note);   // calibrated in the app
      if (const char* note = pairing::takeNotice()) showToast(note);
      if (const obd::ClearResult cr = obd::takeClearResult()) showToast(cr == obd::CLEAR_DONE ? "CODES CLEARED" : "CODES NOT CLEARED");
      {   // fault codes: read on coming to their screen (and once the car is found there), then only on REFRESH
        static bool onDtc = false;
        const bool was = onDtc;
        onDtc = vs.screen == SCREEN_DTC;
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
      if (const int scr = consoleScreen.exchange(-1); scr >= 0 && scr < SCREEN_COUNT) vs.screen = scr;
      blelink::setStatus(storage::mounted(), vs.sensorOk, vs.levelSet, tilt::levelState());
      double odo;
      if (blelink::takeOdo(odo)) { vs.odoKm = odo; stateSaver.request(); showToast("ODOMETER SET"); }
      blelink::setOdo(vs.odoKm);

      // GPS speed / heading / trip
      NavFix f = blelink::latest();
      bool fresh = f.seq && now - f.rxMs < NAV_STALE_MS;
      float navDt = (now - lastNavMs) * 1e-3f;
      lastNavMs = now;
      obd::Data od = obd::latest();
      // listen-only: speed and rpm come from the car's own frames, nothing else (the rest stays stale)
      const bool obdLive = od.state == obd::OBD_LIVE || od.state == obd::OBD_LISTEN;
      bool obdSpeed = obdLive && obd::fresh(od.speedMs, NAV_STALE_MS);
      vs.obdNote = od.state == obd::OBD_CAN_FAILED ? "CAN FAILED"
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
        trip::Totals t = vs.totals();
        const trip::Output out = tripComputer.step(in, t);
        vs.setTotals(t);
        vs.nav = out.nav;
        vs.gps = out.gps;
        vs.speedKmh = out.speedKmh;
        vs.obdKmh = out.obdKmh;
        vs.gpsKmh = out.gpsKmh;
        vs.fuelLph = out.fuelLph;
        vs.fuelL100 = out.fuelL100;
        // the tilt filter takes accelerating / braking out of the pitch (OBD: faster and steadier than GPS)
        if (obdSpeed || in.gpsSpeed) {
          const float mps = obdSpeed ? out.carKmh / 3.6f : f.speedMs;
          const uint32_t readingMs = obdSpeed ? od.speedMs : f.rxMs;
          const uint8_t source = obdSpeed ? 0 : 1;
          tilt::setSpeed(mps, readingMs, source);
          imuRecord(imulog::speed(now, mps, readingMs, source));
        }
      }

      // engine screen: OBD values
      {
        auto val = [&](float v, uint32_t ms, uint32_t maxAge) { return obdLive && obd::fresh(ms, maxAge) ? v : -999.f; };
        vs.obdState = od.state;
        vs.rpm = val(od.rpm, od.rpmMs, 3000);
        vs.gear = obdLive && obd::fresh(od.gearMs, 3000) && od.gear >= 1 && od.gear <= 9 ? od.gear : 0;
        vs.selector = obdLive && obd::fresh(od.selectorMs, 3000) ? od.selector : 0;
        vs.coolantC = val(od.coolantC, od.coolantMs, 10000);
        vs.intakeC = val(od.intakeC, od.intakeMs, 10000);
        vs.loadPct = val(od.loadPct, od.loadMs, 10000);
        vs.volts = val(od.volts, od.voltsMs, 20000);
      }

      if (fresh && f.courseValid) vs.courseDeg = f.courseDeg;
      else if (!fresh) vs.courseDeg = -1;   // keep last heading while stopped, drop it when data stops

      updateTiltAlarm(pkRoll, pkPitch, vs.sensorOk, vs.leveling, now);
    }

    vehicle.publish(vs);   // this tick, whole, for the other tasks

    // serial debug: 2 Hz
    if (millis() - lastPrint > 500) {
      lastPrint = millis();
      float gx, gy, gz;
      tilt::rawGravity(gx, gy, gz);
      if (vs.sensorOk)
        Serial.printf("pitch %6.1f  roll %6.1f  adapt %.2f  bump %d  acc[sensor] %+.2f %+.2f %+.2f  fps %.0f\n",
                      a.pitch, a.roll, a.adapt, a.bump, gx, gy, gz, sh.fps.load());
      else
        Serial.printf("no sensor (remote IMU %s)  fps %.0f\n", remote::connected() ? "connected, no data" : "not connected", sh.fps.load());
    }
  }
}

// ------------------------------------------------------------------ serial console
// Low priority, away from the sensor task: printing a log file from the card takes seconds,
// and reading a number waits for the rest of the line.
static void consoleTask(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20));
    blelink::odoTick(millis());   // the phone hears of a new odometer value (here: may wait for the BLE host)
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
        const Vehicle v = vehicle.read();
        remote::Stats rs = remote::stats();
        Serial.printf("[remote] %s%s, %lu packets, %lu samples, %lu lost, %lu overflow, %lu late packets, longest wait %lu ms\n",
                      remote::connected() ? "connected" : "not connected", v.sensorOk ? " (live)" : "",
                      (unsigned long)rs.packets, (unsigned long)rs.samples, (unsigned long)rs.lost,
                      (unsigned long)rs.overflow, (unsigned long)rs.gaps, (unsigned long)rs.maxGapMs);
        if (imuRing.ready()) {
          portENTER_CRITICAL(&imuMux);
          const uint32_t dropped = imuDroppedTotal;
          portEXIT_CRITICAL(&imuMux);
          Serial.printf("[remote] recording to imu.bin, %lu records dropped\n", (unsigned long)dropped);
        }
      }
      else if (c == 'v') {
        const Vehicle v = vehicle.read();
        Serial.printf("[state] screen %u, trip A %.2f km, max %.0f km/h, trip B %.2f km, fuel %.2f L over %.2f km, "
                      "compared %.2f km, odometer %.1f km, SD %s\n", v.screen, v.tripKm, v.maxKmh, v.tripBKm, v.fuelL,
                      v.fuelKm, v.cmpGpsKm, (double)v.odoKm,
                      !storage::mounted() ? "absent" : storage::hadError() ? "error since boot" : "mounted");
      }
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
      else if (c == 'm') {
        char line[400];
        sampleMargins().format(line, sizeof line);
        Serial.print(line);
        if (boot.any()) {
          boot.describe(line, sizeof line);
          Serial.printf("[boot] FAILED at start-up: %s\n", line);
        }
        Serial.printf("[mem] internal free %u KB (largest %u KB), DMA free %u KB (largest %u KB), PSRAM %u KB\n",
                      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                      (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
                      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                      (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                      (unsigned)(ESP.getFreePsram() / 1024));
      }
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
  bool plainFrame = false;     // the last pass only drew a frame: its time counts for health.h
  esp_task_wdt_add(nullptr);   // a frozen screen restarts the device

  for (;;) {
    esp_task_wdt_reset();
    // a newly installed firmware has run long enough: keep it (flash write, the display pauses)
    if (plainFrame) raise(frameMaxMs, (micros() - last) / 1000);
    plainFrame = backgroundsReady;   // not while the backgrounds are drawn, nor with a pause or a retry below
    if (backgroundsReady && ota::onTrial() && millis() > ota::TRIAL_MS) { keepUpdate(); backlightOff = true; }
    // without an SD card the level goes to internal flash (display must pause for that)
    if (!storage::mounted() && tilt::hasUnsavedLevel()) { saveLevel(); backlightOff = true; }
    if (backlightOff) plainFrame = false;
    uint32_t nowUs = micros();
    float dt = (nowUs - last) * 1e-6f;
    last = nowUs;
    const Vehicle v = vehicle.read();   // one tick's values for the whole frame
    // smoothing is done in the tilt filter; only the readout hysteresis here
    st.pitch = holdDeg(st.pitch, v.pitch);
    st.roll = holdDeg(st.roll, v.roll);
    st.peakRollL = v.peakRollL; st.peakRollR = v.peakRollR;
    st.peakPitchUp = v.peakPitchUp; st.peakPitchDn = v.peakPitchDn;
    st.screen = (Screen)v.screen;
    st.menuOpen = v.menuOpen;
    st.menuPressed = v.menuPressed;
    st.holdProgress = v.holdProgress;
    st.leveling = v.leveling;
    st.levelSet = v.levelSet;
    st.sensorOk = v.sensorOk;
    st.updatePct = (int8_t)ota::percent();
    const Toast note = toast.read();   // ui.cpp shows it for its first 2.6 s
    st.toast = note.text;
    st.toastAge = (millis() - note.at) * 1e-3f;
    if (const char* failure = boot.note(); failure && (!st.toast || st.toastAge >= 2.6f)) {
      st.toast = failure;   // a start-up failure stays on the screen between the other messages
      st.toastAge = 1.f;
    }
    st.t = (millis() - bootMs) * 1e-3f;
    st.adapt = v.adapt;
    st.fps = sh.fps;
    st.debug = sh.debug;
    st.testPattern = sh.testPattern;
    st.nav = v.nav;
    st.gps = v.gps;
    st.obdNote = v.obdNote;
    st.speedKmh = v.speedKmh;
    st.maxKmh = v.maxKmh;
    st.tripKm = v.tripKm;
    st.tripBKm = v.tripBKm;
    st.obdState = v.obdState;
    // rpm arrives a few times a second: ease towards it so the rev needle sweeps
    st.gear = v.gear;
    st.selector = v.selector;
    if (v.rpm < -900 || st.rpm < -900) st.rpm = v.rpm;
    else st.rpm += (v.rpm - st.rpm) * fminf(1.f, dt / 0.15f);
    st.coolantC = v.coolantC; st.volts = v.volts;
    st.intakeC = v.intakeC; st.loadPct = v.loadPct;
    st.fuelLph = v.fuelLph; st.fuelL100 = v.fuelL100;
    st.avgL100 = v.fuelKm >= 1. ? v.fuelL / v.fuelKm * 100. : -999;
    st.obdKmh = v.obdKmh; st.gpsKmh = v.gpsKmh;
    st.cmpKm = v.cmpGpsKm;
    st.speedCorrPct = cfg.speedCorrPct;
    if (!trip::comparison(v.totals(), st.speedCorrPct, st.cmpPct, st.cmpSuggestPct)) st.cmpPct = st.cmpSuggestPct = -999;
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
    if (v.courseDeg < 0) st.courseDeg = -1;
    else if (st.courseDeg < 0) st.courseDeg = v.courseDeg;
    else {
      float d = fmodf(v.courseDeg - st.courseDeg + 540.f, 360.f) - 180.f;
      float c = st.courseDeg + d * fminf(1.f, dt / 0.25f);
      if (fabsf(d) < 0.05f) c = v.courseDeg;
      st.courseDeg = fmodf(c + 360.f, 360.f);
    }

    ui::prepare(st);
    if (board::drawFrame(ui::background(st), stripCb, hashCb, &st) < 0) {
      vTaskDelay(pdMS_TO_TICKS(20));
      plainFrame = false;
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

    if (sh.fbCheck.exchange(false)) {   // frame-buffer readback: is every row really drawn?
      board::waitFrame();
      float e, o;
      board::rowParityCheck(140, 310, 200, 370, e, o);
      Serial.printf("[fb] solid area   even rows %.0f  odd rows %.0f (0..255)\n", e, o);
      board::rowParityCheck(0, 0, 480, 480, e, o);
      Serial.printf("[fb] whole frame  even rows %.0f  odd rows %.0f\n", e, o);
    }

    // static layers not drawn yet (after power-up or a settings change): one per frame
    if (ui::buildNext()) plainFrame = false;   // (again after a settings change)
    else if (!backgroundsReady) { backgroundsReady = true; bootMark("backgrounds"); }

    fpsAcc += dt; fpsN++;
    if (fpsAcc > 1.f) { sh.fps = fpsN / fpsAcc; fpsAcc = 0; fpsN = 0; }
  }
}

// ------------------------------------------------------------------ SD card

static PersistState currentState() {
  const Vehicle v = vehicle.read();
  PersistState p = saved;
  p.peakRollL = v.peakRollL; p.peakRollR = v.peakRollR;
  p.peakPitchUp = v.peakPitchUp; p.peakPitchDn = v.peakPitchDn;
  p.maxKmh = v.maxKmh; p.tripKm = v.tripKm; p.tripBKm = v.tripBKm;
  p.fuelL = v.fuelL; p.fuelKm = v.fuelKm;
  p.odoKm = v.odoKm;
  p.screen = v.screen;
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
    vs.levelSet = true;
    Serial.println("[sd] level reference loaded");
  } else if (tilt::getMount(m)) {   // first run with a card: copy the one from flash
    settingsSaver.queueLevel(m);
  }
  if (storage::loadState(saved)) {
    vs.peakRollL = saved.peakRollL; vs.peakRollR = saved.peakRollR;
    vs.peakPitchUp = saved.peakPitchUp; vs.peakPitchDn = saved.peakPitchDn;
    vs.maxKmh = saved.maxKmh; vs.tripKm = saved.tripKm; vs.tripBKm = saved.tripBKm;
    if (saved.screen < SCREEN_COUNT) vs.screen = saved.screen;
    vs.fuelL = saved.fuelL; vs.fuelKm = saved.fuelKm;
    vs.odoKm = saved.odoKm;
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
    if (boot.any()) {
      char what[160], line[200];
      boot.describe(what, sizeof what);
      storage::appendText("obd.txt", line, snprintf(line, sizeof line, "[boot] FAILED at start-up: %s\n", what));
    }
    if (obd::probing()) storage::appendText("probe.txt", b, n, 32u << 20);
  }
  if (imuRing.ready()) storage::appendText("imu.bin", "", 0, 32u << 20);   // a long one becomes imu.bin.old here
  uint32_t lastLog = 0, lastSync = millis(), lastObd = 0, lastHealth = 0;
  health::Margins worst;       // the worst of every margin so far ...
  bool healthNews = false;     // ... and something in it got worse since the last line in obd.txt
  pairing::Store link;        // BLE pairing waiting for the card
  bool linkPending = false;
  uint32_t linkAttempt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    uint32_t now = millis();
    const uint32_t passStart = now;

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
    const Vehicle v = vehicle.read();   // one tick's values for everything below, the log row too
    switch (ota::poll(now, v.speedKmh > ota::MOVING_KMH)) {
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
      fmtOpt(spd, sizeof spd, v.speedKmh >= 0, "%.0f", v.speedKmh);
      fmtOpt(crs, sizeof crs, v.courseDeg >= 0, "%.0f", v.courseDeg);
      fmtOpt(rpm, sizeof rpm, live && obd::fresh(o.rpmMs), "%.0f", o.rpm);
      fmtOpt(cool, sizeof cool, live && obd::fresh(o.coolantMs, 10000), "%.0f", o.coolantC);
      fmtOpt(intk, sizeof intk, live && obd::fresh(o.intakeMs, 10000), "%.0f", o.intakeC);
      fmtOpt(load, sizeof load, live && obd::fresh(o.loadMs, 10000), "%.0f", o.loadPct);
      fmtOpt(thr, sizeof thr, live && obd::fresh(o.throttleMs, 10000), "%.0f", o.throttlePct);
      fmtOpt(volt, sizeof volt, live && obd::fresh(o.voltsMs, 20000), "%.1f", o.volts);
      fmtOpt(maf, sizeof maf, live && obd::fresh(o.mafMs), "%.2f", o.mafGs);
      fmtOpt(fuel, sizeof fuel, v.fuelLph > -900, "%.2f", v.fuelLph);
      fmtOpt(gear, sizeof gear, v.gear > 0, "%.0f", v.gear);
      const air::Data ad = air::latest();   // empty without a valid reading
      fmtOpt(airL, sizeof airL, ad.ok(0), "%.1f", ad.psi[0]);
      fmtOpt(airR, sizeof airR, ad.ok(1), "%.1f", ad.psi[1]);
      const char sel[2] = {v.selector, 0};
      const char* src = v.nav == NAV_OBD ? "obd" : v.nav == NAV_LIVE ? "gps" : "";
      char pit[8], rol[8];   // empty while there is no sensor
      fmtOpt(pit, sizeof pit, v.sensorOk, "%.1f", v.pitch);
      fmtOpt(rol, sizeof rol, v.sensorOk, "%.1f", v.roll);
      snprintf(line, sizeof line, "%.1f,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%.3f,%.3f,%s,%s\n", now * 1e-3f, pit,
               rol, spd, src, crs, rpm, cool, intk, load, thr, volt, maf, fuel, gear, sel, (double)v.tripKm,
               (double)v.tripBKm, airL, airR);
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
      // IMU recording: binary, never rotated while it runs (a record would be cut in two)
      for (int k = 0; cb && k < 4 && (n = takeImu(cb, 16384)) > 0; k++) {
        if (!storage::appendText("imu.bin", cb, n, SIZE_MAX) || n < 16384) break;
      }
      n = ob ? obd::takeProbe(ob, 4096) : 0;
      if (n) storage::appendText("probe.txt", ob, n, 32u << 20);
      n = ob ? ecoflow::takeLog(ob, 4096) : 0;
      if (n) storage::appendText("ecoflow.txt", ob, n);
      // margins (health.h): a line in obd.txt when one got worse, at most every 30 s
      if (worst.worsen(sampleMargins())) healthNews = true;
      if (healthNews && ob && (!lastHealth || now - lastHealth >= 30000)) {
        healthNews = false;
        lastHealth = now | 1;
        n = worst.format(ob, 4096);
        Serial.print(ob);
        storage::appendText("obd.txt", ob, n);
      }
    }
    raise(sdLoopMaxMs, millis() - passStart);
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
  vs.levelSet = tilt::isLevelCalibrated();
  ota::onTrial();   // reads flash: looked up here, asked later
  board::setBacklight(0);
  bootMark("board");
  // What fails from here on is collected in `boot` (health.h): the rest starts anyway.
  if (!board::reserveDisplayMemory()) boot.fail(health::P_STRIPS);
  // BLE also before the display: the BT stack touches NVS (PHY calibration).
  if (!blelink::begin()) boot.fail(health::P_BLE);
  if (!remote::ready()) boot.fail(health::P_IMU_QUEUE);
  bootMark("ble");
  Serial.printf("[mem] internal DMA free %u KB, largest block %u KB\n",
                (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));
  board::displayWake();
  if (!ui::begin(psAlloc, board::flushCache)) boot.fail(health::P_UI_BUFFERS);
  bootMark("ui");
  // without its strip buffers the panel isn't started at all
  if (boot.failed(health::P_STRIPS) || !board::displayBegin()) boot.fail(health::P_DISPLAY);
  bootMark("panel");
  // SD card after the display (shares the panel's init SPI pins), before the first frame (settings, screen)
  loadFromSd();
  loadPairing();
  bootMark("sd");
  // A firmware update waiting on the card: install it now, while nothing is shown yet. The
  // panel is stopped for it (flash access) and the device restarts into the new firmware.
  if (storage::updateStaged()) {
    bool failed = false;
    const bool panel = !boot.failed(health::P_DISPLAY);   // (no panel: nothing to stop for the flash write)
    if (panel) board::displayPause();
    if (ota::installStaged(failed)) { delay(100); esp_restart(); }
    if (panel && !board::displayResume()) boot.fail(health::P_DISPLAY);
    if (failed) showToast("UPDATE FAILED");
  }
  if (!storage::mounted()) showToast("NO SD CARD");
  else if (storage::hadError()) showToast("SD CONFIG FAILED");

  if (cfg.imuLog && storage::mounted()) {
    imuRing.init((char*)heap_caps_malloc(IMU_LOG_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), IMU_LOG_BUF);
    Serial.printf("[imu] recording to imu.bin%s\n", imuRing.ready() ? "" : " FAILED: no memory");
  }
  vehicle.publish(vs);   // what the card had: the first frame shows it
  using namespace health;
  // No render task without everything it draws with (it would go through null buffers).
  if (boot.canRender() &&
      xTaskCreatePinnedToCore(renderTask, "render", 8192, nullptr, 3, &taskHandle[T_RENDER], 0) != pdPASS)
    boot.fail(P_TASK_RENDER);
  if (xTaskCreatePinnedToCore(sensorTask, "sensors", 6144, nullptr, 5, &taskHandle[T_SENSORS], 1) != pdPASS)
    boot.fail(P_TASK_SENSORS);
  // Internal RAM is nearly all taken by the display (strips, bounce buffers, display list)
  // and the BT controller. From here on, ordinary mallocs above 256 B (NimBLE client, FILE
  // buffers, std::string...) go to PSRAM; DMA buffers ask for internal memory explicitly.
  heap_caps_malloc_extmem_enable(256);
  ecoflow::begin();   // BLE central: EcoFlow Delta 2; sets up the scan the ELM adapter search shares
  if (!obd::begin()) boot.fail(P_TASK_OBD);   // CAN bus, or the BLE ELM327 adapter (obd_elm) (no flash access)
  // stack in PSRAM: this task never runs while flash is written (it only exists with a card)
  if (storage::mounted() &&
      xTaskCreatePinnedToCoreWithCaps(storageTask, "sd", 6144, nullptr, 1, &taskHandle[T_SD], 1,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
    boot.fail(P_TASK_SD);
  // stack in PSRAM like the others: while flash is written (level saved without a card) the
  // display is paused and no other task runs
  if (xTaskCreatePinnedToCoreWithCaps(consoleTask, "console", 6144, nullptr, 1, &taskHandle[T_CONSOLE], 1,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
    boot.fail(P_TASK_CONSOLE);
  if (boot.any()) {
    char what[160];
    boot.describe(what, sizeof what);
    Serial.printf("[boot] FAILED at start-up: %s\n", what);
  }
  if (!boot.canRender()) {   // a dark screen: three chirps say the device is alive, whatever the buzzer setting
    for (int i = 0; i < 3; i++) { board::buzzer(true); delay(120); board::buzzer(false); delay(180); }
  }
  if (boot.mustRestart()) {   // the screen (if any) shows why meanwhile
    delay(5000);
    esp_restart();
  }
}

void loop() { vTaskDelay(portMAX_DELAY); }
