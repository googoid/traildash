// Serial console (USB): one-letter commands, and the status the sensor task leaves for it.
#include <Arduino.h>
#include <esp_heap_caps.h>
#include "air.h"
#include "app.h"
#include "ble.h"
#include "ecoflow.h"
#include "obd.h"
#include "pairing.h"
#include "remote.h"
#include "settings.h"
#include "storage.h"
#include "ui.h"

namespace console {

// The rest of the line after a command letter, appended to `line` from `n` on: until the line
// ends, the buffer is full or nothing more comes for half a second.
static void readLine(char* line, size_t size, size_t n) {
  const uint32_t t0 = millis();
  while (n < size - 1 && millis() - t0 < 500) {
    const int d = Serial.read();
    if (d < 0) { delay(2); continue; }
    if (d == '\n' || d == '\r') break;
    line[n++] = (char)d;
  }
  line[n] = 0;
}

// What the sensor task has to say (app.h): the remote IMU coming and going, menu actions, and
// the tilt status line twice a second.
static void sensorNotes() {
  static uint32_t streams = 0, lastPrint = 0;
  const app::TiltStatus ts = app::tiltStatus.read();
  if (ts.streams != streams) {
    streams = ts.streams;
    Serial.printf("[imu] remote sensor %s\n", ts.live ? "live" : "LOST");
  }
  int action;
  uint32_t heldMs;
  if (app::takeMenuAction(action, heldMs))
    Serial.printf("[menu] action %d after %lu ms on the button\n", action, (unsigned long)heldMs);
  if (millis() - lastPrint <= 500) return;
  lastPrint = millis();
  const Vehicle v = app::vehicle.read();
  const float fps = app::sw.fps.load();
  if (v.sensorOk)
    Serial.printf("pitch %6.1f  roll %6.1f  adapt %.2f  bump %d  acc[sensor] %+.2f %+.2f %+.2f  fps %.0f\n",
                  v.pitch, v.roll, v.adapt, ts.bump, ts.acc[0], ts.acc[1], ts.acc[2], fps);
  else
    Serial.printf("no sensor (remote IMU %s)  fps %.0f\n", remote::connected() ? "connected, no data" : "not connected", fps);
}

void task(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20));
    blelink::odoTick(millis());   // the phone hears of a new odometer value (here: may wait for the BLE host)
    sensorNotes();
    while (Serial.available()) {
      int c = Serial.read();
      if (c == 'd') app::sw.debug = !app::sw.debug;
      else if (c == 'p') app::sw.testPattern = !app::sw.testPattern;
      else if (c == 'f') app::sw.fbCheck = true;
      else if (c == 'l') app::ask(app::DO_LEVEL);
      else if (c == 'r') app::ask(app::DO_RESET_PEAKS);
      else if (c >= '0' && c < '0' + SCREEN_COUNT) app::showScreen(c - '0');
      else if (c == 't') app::ask(app::DO_RESET_TRIP);
      else if (c == 'y') app::printBootMarks();
      else if (c == 'T') app::ask(app::DO_RESET_TRIP_B);
      else if (c == 'i') {
        const Vehicle v = app::vehicle.read();
        remote::Stats rs = remote::stats();
        Serial.printf("[remote] %s%s, %lu packets, %lu samples, %lu lost, %lu overflow, %lu late packets, longest wait %lu ms\n",
                      remote::connected() ? "connected" : "not connected", v.sensorOk ? " (live)" : "",
                      (unsigned long)rs.packets, (unsigned long)rs.samples, (unsigned long)rs.lost,
                      (unsigned long)rs.overflow, (unsigned long)rs.gaps, (unsigned long)rs.maxGapMs);
        if (uint32_t dropped; app::imuRecording(dropped)) {
          Serial.printf("[remote] recording to imu.bin, %lu records dropped\n", (unsigned long)dropped);
        }
      }
      else if (c == 'v') {
        const Vehicle v = app::vehicle.read();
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
        readLine(line, sizeof line, strlen(line));
        if (settings::update(line))
          Serial.printf("[ef] ecoflow_user %s\n", cfg.ecoflowUser[0] ? "set" : "cleared");
        else Serial.println("[ef] invalid user ID");
      }
      else if (c == 'C') {   // "C<key> = <value>": any config.txt setting, saved like a phone app change
        char line[128];
        readLine(line, sizeof line, 0);
        const bool set = settings::update(line);
        Serial.printf("[config] %s: %s%s\n", line, set ? "set" : "rejected",
                      set && settings::needsRestart(line) ? " (counts from the next restart)" : "");
      }
      else if (c == 'w') app::openPairing();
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
        uint32_t no = app::driveLogNo();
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
        app::sampleMargins().format(line, sizeof line);
        Serial.print(line);
        if (app::startUp().any()) {
          app::startUp().describe(line, sizeof line);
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

}  // namespace console
