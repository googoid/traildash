// Air bag pressure sensor — Seeed XIAO ESP32-C6 + two 0-100 psi sensors (5 V supply, 0.5-4.5 V out).
//
// Wiring: left signal -> D1, right signal -> D2, sensor supply -> D0, each through a divider
// (10k in series, 10k to GND) — the sensors' 4.5 V would damage the pins. See docs/air-pressure.md.
//
// Sends the three voltages to TrailDash twice a second over BLE (../shared/air_link.h), nothing
// else: pressures, limits and the calibration live on the display.
//
// LED: fast blink = searching for TrailDash, short flash every 3 s = connected.
// Serial (115200): link and voltages every 2 s.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include "air_link.h"

static const uint8_t PIN_SENSOR[AIR_LINK_CHANNELS] = {1, 2};   // D1 left, D2 right
#define PIN_SUPPLY    0    // D0
#define PIN_LED       15   // user LED, active low
#define DIVIDER       ((10.f + 10.f) / 10.f)
#define OVERSAMPLE    64
#define SEND_MS       500

// ------------------------------------------------------------------ BLE
static NimBLEClient* client = nullptr;
static NimBLERemoteCharacteristic* volatile chr = nullptr;   // set while connected and ready
static volatile bool found = false;
static NimBLEAddress target;

class ClientCb : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient*, int reason) override {
    chr = nullptr;
    Serial.printf("[ble] disconnected, reason %d\n", reason);
  }
};

class ScanCb : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* d) override {
    if (found || !d->isAdvertisingService(NimBLEUUID(AIR_LINK_ADV_UUID))) return;
    target = d->getAddress();
    found = true;
    Serial.printf("[ble] found TrailDash %s rssi %d\n", target.toString().c_str(), d->getRSSI());
    NimBLEDevice::getScan()->stop();
  }
};

static bool connect() {
  if (!client) {
    client = NimBLEDevice::createClient();
    client->setClientCallbacks(new ClientCb(), false);
    client->setConnectTimeout(5000);
    client->setConnectionParams(24, 40, 0, 400);   // TrailDash slows it down after the first packet
  }
  if (!client->connect(target)) { Serial.println("[ble] connect failed"); return false; }
  NimBLERemoteService* svc = client->getService(AIR_SERVICE_UUID);
  NimBLERemoteCharacteristic* c = svc ? svc->getCharacteristic(AIR_CHAR_UUID) : nullptr;
  if (!c || !c->canWriteNoResponse()) {
    Serial.println("[ble] TrailDash has no air pressure characteristic (old firmware?)");
    client->disconnect();
    return false;
  }
  Serial.println("[ble] connected");
  chr = c;
  return true;
}

// ------------------------------------------------------------------ measuring task
// Sensor-side voltage. Averaged over a few milliseconds against noise, not over
// time: a wire that breaks must not show up as an in-between value.
static uint16_t readMv(uint8_t pin) {
  uint32_t sum = 0;
  for (int i = 0; i < OVERSAMPLE; i++) sum += analogReadMilliVolts(pin);
  return (uint16_t)lroundf((float)sum / OVERSAMPLE * DIVIDER);
}

static void measureTask(void*) {
  uint16_t seq = 0;
  uint32_t sent = 0, failed = 0;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(SEND_MS));
    const uint16_t supply = readMv(PIN_SUPPLY);
    uint16_t mv[AIR_LINK_CHANNELS];
    for (int i = 0; i < AIR_LINK_CHANNELS; i++) mv[i] = readMv(PIN_SENSOR[i]);
    uint8_t pkt[AIR_LINK_SIZE];
    airLinkPack(pkt, seq++, supply, mv);
    NimBLERemoteCharacteristic* c = chr;
    if (c) {
      if (c->writeValue(pkt, sizeof pkt, false)) sent++;
      else failed++;
    }
    if (seq % 4 == 0)
      Serial.printf("[status] %s, %lu sent, %lu failed, supply %u mV, left %u mV, right %u mV\n",
                    c ? "connected" : "searching", (unsigned long)sent, (unsigned long)failed, supply, mv[0], mv[1]);
  }
}

// ------------------------------------------------------------------ setup / loop
void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);
  delay(500);
  Serial.println("\n[boot] air bag pressure");

  NimBLEDevice::init("TrailDash Air");
  NimBLEDevice::setPower(9);   // dBm; the car is small but full of metal
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(new ScanCb(), false);
  scan->setActiveScan(false);  // the service UUID is in the advertisement itself
  scan->setInterval(100);
  scan->setWindow(60);

  xTaskCreate(measureTask, "air", 4096, nullptr, 3, nullptr);
}

void loop() {
  if (!chr) {
    // searching: blink while the scan runs
    found = false;
    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->start(3000, false, true);
    while (scan->isScanning() && !found) {
      digitalWrite(PIN_LED, (millis() / 150) & 1);
      delay(20);
    }
    digitalWrite(PIN_LED, HIGH);
    if (found && !connect()) delay(1000);
  } else {
    digitalWrite(PIN_LED, (millis() % 3000) < 40 ? LOW : HIGH);   // short flash: connected
    delay(20);
  }
}
