#include "ble.h"
#include "air.h"
#include "config.h"
#include "files.h"
#include "obd.h"
#include "odo_notify.h"
#include "ota.h"
#include "pairing.h"
#include "remote.h"
#include "settings.h"
#include "storage.h"
#include "version.h"
#include "imu_link.h"
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#ifdef USING_NIMBLE_ARDUINO_HEADERS   // os_msys_num_free, as NimBLEStream includes it
#include "nimble/porting/nimble/include/os/os_mbuf.h"
#else
#include "os/os_mbuf.h"
#endif

// the remote IMU finds TrailDash by the advertised NAV service
static constexpr bool streq(const char* a, const char* b) { return *a == *b && (!*a || streq(a + 1, b + 1)); }
static_assert(streq(NAV_SERVICE_UUID, IMU_LINK_ADV_UUID), "shared/imu_link.h must advertise-match NAV_SERVICE_UUID");
static_assert(streq(NAV_SERVICE_UUID, AIR_LINK_ADV_UUID), "shared/air_link.h must advertise-match NAV_SERVICE_UUID");

namespace blelink {

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static NavFix fix;
static volatile int nConnected = 0;   // phone + remote IMU + air pressure
static constexpr int MAX_PERIPHERAL_LINKS = 3;   // see CONFIG_BT_NIMBLE_MAX_CONNECTIONS (+ EcoFlow, ELM OBD adapter)

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

// Characteristics whose last value NimBLE keeps (a read past offset 0 is answered from that
// copy without a callback): emptied for every new connection, so a stranger can't fetch
// what a paired phone read before.
static NimBLECharacteristic* cfgChar = nullptr;
static constexpr uint16_t NO_CONN = 0xFFFF;
static volatile uint16_t odoConn = NO_CONN;   // who subscribed to the odometer (see odoTick)
static NimBLECharacteristic* airCalChar = nullptr;

// Sensor data (remote IMU, air pressure) from this peer? A stranger is disconnected: it
// would otherwise keep one of the few connections busy.
static bool sensorAllowed(pairing::Sensor kind, NimBLEConnInfo& info, bool otherConnected) {
  if (!pairing::ready()) return false;   // start-up: dropped, the next packet is checked again
  if (pairing::sensorAllowed(kind, info.getAddress().getVal(), otherConnected, millis())) return true;
  Serial.printf("[ble] refused %s data from %s (not the paired sensor)\n", kind == pairing::SENSOR_IMU ? "IMU" : "air",
                info.getAddress().toString().c_str());
  NimBLEDevice::getServer()->disconnect(info.getConnHandle());
  return false;
}

class ServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s, NimBLEConnInfo& info) override {
    nConnected = s->getConnectedCount();
    uint8_t nonce[pairing::NONCE_LEN];
    esp_fill_random(nonce, sizeof nonce);   // true random: the radio is on
    pairing::onConnect(info.getConnHandle(), nonce);
    if (cfgChar) cfgChar->setValue((const uint8_t*)"", 0);
    if (airCalChar) airCalChar->setValue((const uint8_t*)"", 0);
    // ~30-50 ms interval is plenty for 1 Hz data and keeps the radio quiet
    // (the remote IMU asks for a shorter one once it identifies itself, see ImuCb)
    s->updateConnParams(info.getConnHandle(), 24, 40, 0, 400);
    Serial.printf("[ble] connected (%d)\n", nConnected);
    // keep advertising so the others (phone / remote IMU / air pressure) can still connect
    if (nConnected < MAX_PERIPHERAL_LINKS) NimBLEDevice::startAdvertising();
  }
  void onDisconnect(NimBLEServer* s, NimBLEConnInfo& info, int reason) override {
    remote::onDisconnect(info.getConnHandle());
    air::onDisconnect(info.getConnHandle());
    ota::onDisconnect(info.getConnHandle());
    files::onDisconnect(info.getConnHandle());
    pairing::onDisconnect(info.getConnHandle());
    if (odoConn == info.getConnHandle()) odoConn = NO_CONN;
    nConnected = s->getConnectedCount();
    Serial.printf("[ble] disconnected, reason %d (%d left)\n", reason, nConnected);
  }
};

class NavCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    if (!pairing::phoneAllowed(info.getConnHandle())) return;
    NimBLEAttValue v = c->getValue();
    if (v.size() < 10 || v[0] != 1) return;
    const uint8_t* p = v.data();
    NavFix f;
    f.speedValid = p[1] & NAV_FLAG_SPEED;
    f.courseValid = p[1] & NAV_FLAG_COURSE;
    f.speedMs = rd16(p + 2) * 0.01f;
    uint16_t sa = rd16(p + 4);
    f.speedAccMs = sa == 0xFFFF ? -1.f : sa * 0.01f;
    f.courseDeg = fmodf(rd16(p + 6) * 0.01f, 360.f);
    uint16_t ca = rd16(p + 8);
    f.courseAccDeg = ca == 0xFFFF ? -1.f : ca * 0.01f;
    f.rxMs = millis();
    portENTER_CRITICAL(&mux);
    f.seq = fix.seq + 1;
    fix = f;
    portEXIT_CRITICAL(&mux);
  }
};

// Settings for the phone app (see ble.h). Runs in the NimBLE host task.
static volatile uint8_t command = CMD_NONE;
static uint8_t status = 0;   // bit0 card, bit1 sensor, bit2 level set, bits 3+ LevelState
static char* cfgBuf = nullptr;        // PSRAM (internal RAM is short); only the host task uses it
static double odoKm = 0;              // reported (guarded by mux: a double isn't written atomically)
static bool odoValid = false;         // setOdo() was called: before that 0 is not the odometer
static double odoSet = 0;             // written by the app ...
static bool odoPending = false;       // ... and not taken yet

static bool cfgBuffer() {
  if (!cfgBuf) cfgBuf = (char*)heap_caps_malloc(CFG_MAX_LEN + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return cfgBuf;
}

class CfgCb : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    if (!cfgBuffer()) return;
    char* buf = cfgBuf;
    const size_t size = CFG_MAX_LEN;
    if (!pairing::phoneAllowed(info.getConnHandle())) {
      c->setValue((const uint8_t*)buf, snprintf(buf, size, "v=%d\nlocked=1\nfw=%s\n", CFG_PROTO_VER, FW_VERSION_STR));
      return;
    }
    const uint8_t st = __atomic_load_n(&status, __ATOMIC_RELAXED);
    const auto level = static_cast<tilt::LevelState>(st >> 3);
    const char* result = levelResultName(level);
    portENTER_CRITICAL(&mux);
    const double odo = odoKm;
    const bool odoKnown = odoValid;
    portEXIT_CRITICAL(&mux);
    int n = snprintf(buf, size, "v=%d\ncard=%d\nsensor=%d\nlevel=%d\nleveling=%d\nlevel_result=%s\nsd_error=%d\nfw=%s\nbench=%d\n",
                     CFG_PROTO_VER, st & 1, (st >> 1) & 1, (st >> 2) & 1, level == tilt::LevelState::Running,
                     result, storage::hadError(), FW_VERSION_STR, obd::benchBuild());
    if (n < 0 || (size_t)n >= size) return;
    // not before the card was read: a phone connecting at power-up would take 0 for the odometer
    if (odoKnown) n += snprintf(buf + n, size - n, "odo=%.1f\n", odo);
    if ((size_t)n >= size) return;
    n += settings::formatCompact(buf + n, size - n);
    c->setValue((const uint8_t*)buf, n);   // long reads: called once, the rest is read from this copy
  }
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    if (!cfgBuffer() || !pairing::phoneAllowed(info.getConnHandle())) return;
    NimBLEAttValue v = c->getValue();
    const size_t n = v.size();
    if (!n || n > CFG_MAX_LEN || memchr(v.data(), 0, n)) return;
    memcpy(cfgBuf, v.data(), n);
    cfgBuf[n] = 0;
    double odo;
    if (!settings::updateFromPhone(cfgBuf, odo)) {
      Serial.println("[ble] rejected settings update");
      return;
    }
    if (odo >= 0) {
      portENTER_CRITICAL(&mux);
      odoSet = odo;
      odoPending = true;
      portEXIT_CRITICAL(&mux);
      Serial.printf("[ble] odometer from the app: %.1f km\n", odo);
    }
  }
};

// Air bag calibration for the phone app (see ble.h). Runs in the NimBLE host task, like CfgCb.
class AirCalCb : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    if (!cfgBuffer()) return;
    if (!pairing::phoneAllowed(info.getConnHandle())) { c->setValue((const uint8_t*)"", 0); return; }
    c->setValue((const uint8_t*)cfgBuf, air::formatStatus(cfgBuf, CFG_MAX_LEN));
  }
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    if (!pairing::phoneAllowed(info.getConnHandle())) return;
    NimBLEAttValue v = c->getValue();
    char text[32];
    if (!v.size() || v.size() >= sizeof text || memchr(v.data(), 0, v.size())) return;
    memcpy(text, v.data(), v.size());
    text[v.size()] = 0;
    air::phoneCommand(text);
  }
};

class CtrlCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    if (!pairing::phoneAllowed(info.getConnHandle())) return;
    NimBLEAttValue v = c->getValue();
    if (v.size() == 1 && v[0] >= CMD_SET_LEVEL && v[0] <= CMD_RESET_TRIP_B) command = v[0];
  }
};

// Pairing (pairing.h): the status and nonce of this connection; enroll or prove the key.
class PairCb : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    uint8_t st[pairing::STATUS_LEN];
    c->setValue(st, pairing::status(info.getConnHandle(), millis(), st));
  }
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    NimBLEAttValue v = c->getValue();
    const bool ok = pairing::write(info.getConnHandle(), v.data(), v.size(), millis());
    c->setValue((const uint8_t*)"", 0);   // never leave a key or a proof readable
    Serial.printf("[ble] pairing write %s\n", ok ? "accepted" : "refused");
  }
};

void setOdo(double km) {
  portENTER_CRITICAL(&mux);
  odoKm = km;
  odoValid = true;
  portEXIT_CRITICAL(&mux);
}

// Odometer notifications (odo_notify.h): one subscriber, the phone.
static NimBLECharacteristic* odoChar = nullptr;

static size_t odoText(char* out, size_t size, bool& known) {
  portENTER_CRITICAL(&mux);
  const double km = odoKm;
  known = odoValid;
  portEXIT_CRITICAL(&mux);
  return known ? (size_t)snprintf(out, size, "odo=%.1f\n", km) : 0;
}

class OdoCb : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    char text[24];
    bool known = false;
    const size_t n = pairing::phoneAllowed(info.getConnHandle()) ? odoText(text, sizeof text, known) : 0;
    c->setValue((const uint8_t*)text, n);
  }
  void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo& info, uint16_t subValue) override {
    if (subValue & 1) odoConn = info.getConnHandle();
    else if (odoConn == info.getConnHandle()) odoConn = NO_CONN;
  }
};

void odoTick(uint32_t now) {
  static OdoNotifier notifier;
  const uint16_t conn = odoConn;
  portENTER_CRITICAL(&mux);
  const double km = odoKm;
  const bool valid = odoValid;
  portEXIT_CRITICAL(&mux);
  if (!odoChar || !notifier.due(km, valid, conn != NO_CONN && pairing::phoneAllowed(conn), now)) return;
  char text[24];
  const int n = snprintf(text, sizeof text, "odo=%.1f\n", km);
  odoChar->notify((const uint8_t*)text, (size_t)n, conn);
}

bool takeOdo(double& km) {
  portENTER_CRITICAL(&mux);
  const bool p = odoPending;
  if (p) km = odoSet;
  odoPending = false;
  portEXIT_CRITICAL(&mux);
  return p;
}

uint8_t takeCommand() { return __atomic_exchange_n(&command, (uint8_t)CMD_NONE, __ATOMIC_ACQ_REL); }

void setStatus(bool card, bool sensor, bool levelSet, tilt::LevelState level) {
  const uint8_t st = (card ? 1 : 0) | (sensor ? 2 : 0) | (levelSet ? 4 : 0) | (static_cast<uint8_t>(level) << 3);
  __atomic_store_n(&status, st, __ATOMIC_RELAXED);
}

// Firmware update (ota.h). The status goes out as a notification, also from the SD task.
static NimBLECharacteristic* otaChar = nullptr;

void otaNotify(bool resend) {
  if (!otaChar) return;
  uint8_t s[ota::STATUS_LEN];
  otaChar->notify(s, ota::status(s, resend));
}

class OtaCb : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    uint8_t s[ota::STATUS_LEN];
    c->setValue(s, ota::status(s));
  }
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    const uint16_t h = info.getConnHandle();
    if (!pairing::phoneAllowed(h)) return;
    // an open (unpaired) device takes settings from anyone nearby, but not firmware
    uint8_t ps[pairing::STATUS_LEN];
    pairing::status(h, millis(), ps);
    const uint8_t proved = pairing::FLAG_PAIRED | pairing::FLAG_AUTHORIZED;
    NimBLEAttValue v = c->getValue();
    if (!ota::control(h, (ps[1] & proved) == proved, storage::mounted(), v.data(), v.size(), millis())) return;
    // the shortest interval iOS takes while the image comes in, the usual one otherwise
    const bool receiving = ota::state() == ota::RECEIVING;
    NimBLEDevice::getServer()->updateConnParams(h, receiving ? 12 : 24, receiving ? 12 : 40, 0, 400);
    Serial.printf("[ota] request %u from the phone, state %u\n", v[0], ota::state());
    otaNotify();
  }
};

class OtaDataCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    NimBLEAttValue v = c->getValue();
    const ota::Reply r = ota::data(info.getConnHandle(), v.data(), v.size(), millis());
    if (r != ota::QUIET) otaNotify(r == ota::RESEND);
  }
};

// SD card files (files.h). The requests and upload data come in here; the card work and the
// download notifications are the SD task's (filesPoll).
static NimBLECharacteristic* filesChar = nullptr;
static NimBLECharacteristic* filesDataChar = nullptr;

static void filesNotify(bool resend = false) {
  const uint16_t conn = files::owner();
  if (!filesChar || conn == NO_CONN) return;
  uint8_t s[files::STATUS_LEN];
  filesChar->notify(s, files::status(s, resend), conn);
}

// The shortest interval iOS takes while files move, the usual one otherwise. SD task only.
static void filesInterval(uint16_t fast) {
  static uint16_t fastConn = NO_CONN;
  if (fast == fastConn) return;
  NimBLEServer* srv = NimBLEDevice::getServer();
  if (fastConn != NO_CONN) srv->updateConnParams(fastConn, 24, 40, 0, 400);   // (refused if it's gone)
  if (fast != NO_CONN) srv->updateConnParams(fast, 12, 12, 0, 400);
  fastConn = fast;
}

class FilesCb : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    uint8_t s[files::STATUS_LEN];
    c->setValue(s, files::status(s));
  }
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    const uint16_t h = info.getConnHandle();
    if (!pairing::phoneAllowed(h)) return;
    // an open (unpaired) device takes settings from anyone nearby, but not its card
    uint8_t ps[pairing::STATUS_LEN];
    pairing::status(h, millis(), ps);
    const uint8_t proved = pairing::FLAG_PAIRED | pairing::FLAG_AUTHORIZED;
    NimBLEAttValue v = c->getValue();
    if (files::control(h, (ps[1] & proved) == proved, storage::mounted(), v.data(), v.size(), millis())) filesNotify();
  }
};

class FilesDataCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    NimBLEAttValue v = c->getValue();
    const files::Reply r = files::data(info.getConnHandle(), v.data(), v.size(), millis());
    if (r != files::QUIET) filesNotify(r == files::RESEND);
  }
};

// What files::poll needs from here, in the SD task.
struct FilesLink : files::Link {
  size_t packet(uint16_t conn) override {
    const uint16_t mtu = NimBLEDevice::getServer()->getPeerMTU(conn);
    return mtu > 3 ? mtu - 3 : 0;
  }
  bool send(uint16_t conn, const uint8_t* p, size_t n) override {
    // leave the host's buffers to the others (sensors, the OBD adapter): a download only takes
    // what is spare, and waits for the rest
    if (!filesDataChar || os_msys_num_free() < 6) return false;
    return filesDataChar->notify(p, n, conn);
  }
  bool inUse(const char* path) override { return storage::inUse(path); }
  uint64_t freeBytes() override { return storage::freeBytes(); }
};

bool filesPoll(uint32_t now) {
  static FilesLink link;
  if (files::poll(now, link)) filesNotify();
  const bool busy = files::busy();
  filesInterval(busy ? files::owner() : NO_CONN);
  return busy;
}

// Remote IMU (shared/imu_link.h): batches of raw samples, ~25 writes/s.
class ImuCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    uint16_t h = info.getConnHandle();
    if (!sensorAllowed(pairing::SENSOR_IMU, info, remote::connected() && !remote::isRemoteConn(h))) return;
    if (!remote::isRemoteConn(h))   // first packet: 15-30 ms interval, so every packet finds an event
      NimBLEDevice::getServer()->updateConnParams(h, 12, 24, 0, 400);
    NimBLEAttValue v = c->getValue();
    remote::onPacket(v.data(), v.size(), h);
  }
};

// Air bag pressure (shared/air_link.h): one small packet twice a second.
class AirCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    const uint16_t h = info.getConnHandle();
    const bool known = air::isAirConn(h);
    if (!sensorAllowed(pairing::SENSOR_AIR, info, air::connected() && !known)) return;
    NimBLEAttValue v = c->getValue();
    air::onPacket(v.data(), v.size(), h);
    if (!known && air::isAirConn(h))   // 100-200 ms interval: leave the radio to the IMU
      NimBLEDevice::getServer()->updateConnParams(h, 80, 160, 0, 400);
  }
};

bool begin() {
  remote::begin();
  if (!NimBLEDevice::init(BLE_DEVICE_NAME)) return false;
  NimBLEServer* srv = NimBLEDevice::createServer();
  srv->setCallbacks(new ServerCb());
  srv->advertiseOnDisconnect(true);

  NimBLEService* svc = srv->createService(NAV_SERVICE_UUID);
  NimBLECharacteristic* ch = svc->createCharacteristic(
      NAV_CHAR_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  ch->setCallbacks(new NavCb());
  cfgChar = svc->createCharacteristic(CFG_CHAR_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE, CFG_MAX_LEN);
  cfgChar->setCallbacks(new CfgCb());
  svc->createCharacteristic(CTRL_CHAR_UUID, NIMBLE_PROPERTY::WRITE, 1)->setCallbacks(new CtrlCb());
  odoChar = svc->createCharacteristic(ODO_CHAR_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY, 24);
  odoChar->setCallbacks(new OdoCb());

  airCalChar = svc->createCharacteristic(AIR_CAL_CHAR_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE, CFG_MAX_LEN);
  airCalChar->setCallbacks(new AirCalCb());
  svc->createCharacteristic(PAIR_CHAR_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE, 1 + pairing::PROOF_LEN)
      ->setCallbacks(new PairCb());

  otaChar = svc->createCharacteristic(OTA_CHAR_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::NOTIFY,
                                      1 + 4 + ota::SHA_LEN);
  otaChar->setCallbacks(new OtaCb());
  svc->createCharacteristic(OTA_DATA_CHAR_UUID, NIMBLE_PROPERTY::WRITE_NR)->setCallbacks(new OtaDataCb());

  filesChar = svc->createCharacteristic(
      FILES_CHAR_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::NOTIFY,
      1 + 4 + files::MAX_PATH);
  filesChar->setCallbacks(new FilesCb());
  filesDataChar = svc->createCharacteristic(FILES_DATA_CHAR_UUID, NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::NOTIFY,
                                            files::MAX_PACKET);
  filesDataChar->setCallbacks(new FilesDataCb());

  NimBLEService* imuSvc = srv->createService(IMU_SERVICE_UUID);
  NimBLECharacteristic* imuCh = imuSvc->createCharacteristic(
      IMU_CHAR_UUID, NIMBLE_PROPERTY::WRITE_NR, IMU_LINK_HDR + IMU_LINK_MAX_SAMPLES * IMU_LINK_SAMPLE);
  imuCh->setCallbacks(new ImuCb());

  srv->createService(AIR_SERVICE_UUID)
      ->createCharacteristic(AIR_CHAR_UUID, NIMBLE_PROPERTY::WRITE_NR, AIR_LINK_SIZE)
      ->setCallbacks(new AirCb());

  // 128-bit UUID in the advertisement (iOS can only scan by service UUID in the
  // background); the name doesn't fit next to it, so it goes in the scan response.
  NimBLEAdvertisementData ad, sr;
  ad.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  ad.addServiceUUID(NimBLEUUID(NAV_SERVICE_UUID));
  sr.setName(BLE_DEVICE_NAME);
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->setAdvertisementData(ad);
  adv->setScanResponseData(sr);
  adv->enableScanResponse(true);
  bool ok = adv->start();
  Serial.printf("[ble] advertising as \"%s\"%s\n", BLE_DEVICE_NAME, ok ? "" : " - FAILED");
  return ok;
}

bool connected() { return nConnected - (remote::connected() ? 1 : 0) - (air::connected() ? 1 : 0) > 0; }

NavFix latest() {
  portENTER_CRITICAL(&mux);
  NavFix f = fix;
  portEXIT_CRITICAL(&mux);
  return f;
}

}  // namespace blelink
