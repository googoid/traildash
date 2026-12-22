#include "ecoflow.h"
#include "ecoflow_keydata.h"
#include "config.h"
#include "settings.h"
#include "obd_elm.h"
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <esp_random.h>
#include <mbedtls/aes.h>
#include <mbedtls/md5.h>
#include <ef_uecc.h>
#include <esp_timer.h>
#include <stdarg.h>
#include <string.h>

namespace ecoflow {

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static Data data;

// ------------------------------------------------------------------ diagnostics log (-> /incl/ecoflow.txt)
static constexpr size_t LOG_BUF = 4096;
static char* logBuf = nullptr;   // PSRAM
static size_t logLen = 0;        // guarded by mux

static void elog(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void elog(const char* fmt, ...) {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  if (n > (int)sizeof line - 1) n = sizeof line - 1;
  Serial.print(line);
  char ts[16];
  int t = snprintf(ts, sizeof ts, "%8.1f ", millis() * 1e-3f);
  portENTER_CRITICAL(&mux);
  if (logBuf && logLen + t + n < LOG_BUF) {
    memcpy(logBuf + logLen, ts, t);
    memcpy(logBuf + logLen + t, line, n);
    logLen += t + n;
  }
  portEXIT_CRITICAL(&mux);
}

// hex, 48 bytes per line
static void elogHex(const char* tag, const uint8_t* p, size_t n) {
  char h[48 * 3 + 1];
  for (size_t off = 0; off < n; off += 48) {
    size_t k = n - off < 48 ? n - off : 48, j = 0;
    for (size_t i = 0; i < k; i++) j += snprintf(h + j, sizeof h - j, "%02x ", p[off + i]);
    elog("[ef] %s +%u: %s\n", tag, (unsigned)off, h);
  }
}

size_t takeLog(char* out, size_t size) {
  portENTER_CRITICAL(&mux);
  size_t n = logLen < size ? logLen : size;
  memcpy(out, logBuf, n);
  memmove(logBuf, logBuf + n, logLen - n);
  logLen -= n;
  portEXIT_CRITICAL(&mux);
  return n;
}

static void setState(State s, const char* note = nullptr) {
  portENTER_CRITICAL(&mux);
  data.state = s;
  data.note = note;
  portEXIT_CRITICAL(&mux);
}

Data latest() {
  portENTER_CRITICAL(&mux);
  Data d = data;
  portEXIT_CRITICAL(&mux);
  return d;
}

bool toggle(efproto::Output o) {
  portENTER_CRITICAL(&mux);
  const bool ok = data.toggle(o, millis());
  portEXIT_CRITICAL(&mux);
  return ok;
}

// ------------------------------------------------------------------ scan
static volatile bool found = false;
static volatile bool connectWanted = false;   // set by the task: look for a unit to connect to
static NimBLEAddress foundAddr;
static char lastLogged[17] = "";              // serial of the last advertisement logged (log once)

// Can we read this unit once connected? Plain firmware always; encrypted with the account's user ID.
static bool canConnect(int encType) { return encType == 0 || encType == -1 || (encType == 7 && cfg.ecoflowUser[0]); }

static void onAdvert(const NimBLEAdvertisedDevice* d) {
  if (!d->haveManufacturerData()) return;
  std::string m = d->getManufacturerData();
  efproto::Advert a = efproto::parseAdvert((const uint8_t*)m.data(), m.size());
  if (!a.ok) return;
  const bool delta2 = efproto::isDelta2(a.sn);
  if (strcmp(lastLogged, a.sn)) {
    strcpy(lastLogged, a.sn);
    if (!delta2) elog("[ef] EcoFlow %s seen - not a Delta 2, ignored\n", a.sn);
    else {
      elog("[ef] Delta 2 %s \"%s\" %s rssi %d, level %d %%, encryption type %d\n", a.sn,
           d->haveName() ? d->getName().c_str() : "", d->getAddress().toString().c_str(), d->getRSSI(), a.soc,
           a.encType);
      elogHex("advert", (const uint8_t*)m.data(), m.size());
    }
  }
  if (!delta2) return;
  const uint32_t now = millis();
  const auto addr = d->getAddress();
  portENTER_CRITICAL(&mux);
  if (data.observe(a, now)) {
    foundAddr = addr;
    if (connectWanted && canConnect(a.encType)) found = true;
  }
  portEXIT_CRITICAL(&mux);
}

// NimBLE has one scan and one callback: the ELM OBD adapter search (obd_elm.cpp) gets every
// advertisement too.
class ScanCb : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* d) override {
    onAdvert(d);
    if (cfg.obdElm) obdelm::onAdvert(d);
  }
};

// ------------------------------------------------------------------ receive path
// The notify callback only queues bytes; the task parses them (handshake, decryption).
static constexpr size_t BUF = 4096;
static uint8_t* inbox = nullptr;   // PSRAM, guarded by mux
static size_t inLen = 0;
static volatile uint32_t rawBytes = 0, dropped = 0;
static uint8_t* wb = nullptr;      // task's work buffer (PSRAM)
static size_t wLen = 0;
static uint8_t* plain = nullptr;   // decrypted frame (PSRAM)
static uint8_t* lastPd = nullptr;  // raw heartbeats for 'e' (PSRAM)
static uint8_t* lastEms = nullptr;
static uint8_t* dump = nullptr;    // printStatus copy (PSRAM)
static uint16_t lastPdLen = 0, lastEmsLen = 0;   // guarded by mux
static uint32_t lastHeartMs = 0;   // task only
static uint32_t seenKinds[24];
static int nSeen = 0;
static int rawLogged = 0;

static void onNotify(NimBLERemoteCharacteristic*, uint8_t* p, size_t n, bool) {
  rawBytes += n;
  portENTER_CRITICAL(&mux);
  if (inLen + n <= BUF) { memcpy(inbox + inLen, p, n); inLen += n; }
  else dropped += n;
  portEXIT_CRITICAL(&mux);
}

// Move queued bytes into the work buffer.
static void pump() {
  portENTER_CRITICAL(&mux);
  size_t k = inLen < BUF - wLen ? inLen : BUF - wLen;
  memcpy(wb + wLen, inbox, k);
  memmove(inbox, inbox + k, inLen - k);
  inLen -= k;
  portEXIT_CRITICAL(&mux);
  if (k && rawLogged < 3) { rawLogged++; elogHex("rx raw", wb + wLen, k < 48 ? k : 48); }
  wLen += k;
  if (wLen == BUF) wLen = 0;   // nothing that long is a frame: lost sync
}

static void drop(size_t n) {
  memmove(wb, wb + n, wLen - n);
  wLen -= n;
}

// One decoded v2 frame (plain, or decrypted): log new kinds, apply heartbeats.
// Returns true for the auth replies (src 0x35, cmd set 0x35), with the frame in *auth.
static bool handleFrame(const efproto::Frame& f, efproto::Frame* auth) {
  const uint32_t kind = (uint32_t)f.src << 16 | f.cmdSet << 8 | f.cmdId;
  bool known = false;
  for (int i = 0; i < nSeen; i++) known |= seenKinds[i] == kind;
  if (!known && nSeen < 24) {
    seenKinds[nSeen++] = kind;
    elog("[ef] frame src %02x dst %02x cmd %02x/%02x, %u bytes\n", f.src, f.dst, f.cmdSet, f.cmdId, f.len);
  }
  if (f.src == 0x35 && f.cmdSet == 0x35) {
    if (auth) *auth = f;
    return true;
  }
  const uint32_t now = millis();
  portENTER_CRITICAL(&mux);
  const efproto::Kind k = efproto::apply(f, data.live, now);
  if (k == efproto::PD || k == efproto::EMS) {
    lastHeartMs = now;
    if (k == efproto::PD) { lastPdLen = f.len; memcpy(lastPd, f.payload, f.len); }
    else { lastEmsLen = f.len; memcpy(lastEms, f.payload, f.len); }
    data.state = EF_LIVE;
    data.note = nullptr;
  }
  portEXIT_CRITICAL(&mux);
  return false;
}

// Every complete v2 frame in buf[0..n) (one decrypted EncPacket may hold several).
static bool handleV2(uint8_t* buf, size_t n, efproto::Frame* auth) {
  bool gotAuth = false;
  size_t pos = 0;
  while (pos < n) {
    efproto::Frame f;
    bool ok;
    size_t used = efproto::take(buf + pos, n - pos, f, ok);
    if (!used) break;
    if (ok) gotAuth |= handleFrame(f, auth);
    pos += used;
  }
  return gotAuth;
}

// ------------------------------------------------------------------ crypto
static uint8_t aesKey[16], aesIv[16];   // shared-secret key during the handshake, then the session key
static bool framed = false;             // EncPacket framing (type 7), from the first byte of the link
static bool encrypted = false;          // session key in place: type-1 frames decrypt

static void memLog(const char* at) {
  elog("[ef] mem %s: internal %u, DMA %u (largest %u)\n", at, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
       (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
}

static void md5(const uint8_t* p, size_t n, uint8_t out[16]) { mbedtls_md5(p, n, out); }

// AES-128-CBC with the fixed IV (every frame starts from it). Decrypts whole blocks, strips
// PKCS#7 when it is valid. Returns the plain length.
static size_t decrypt(const uint8_t* in, size_t n, uint8_t* out) {
  n -= n % 16;
  if (!n) return 0;
  mbedtls_aes_context c;
  mbedtls_aes_init(&c);
  mbedtls_aes_setkey_dec(&c, aesKey, 128);
  uint8_t iv[16];
  memcpy(iv, aesIv, 16);
  mbedtls_aes_crypt_cbc(&c, MBEDTLS_AES_DECRYPT, n, iv, in, out);
  mbedtls_aes_free(&c);
  const uint8_t pad = out[n - 1];
  if (pad >= 1 && pad <= 16) {
    bool ok = true;
    for (int i = 0; i < pad; i++) ok &= out[n - 1 - i] == pad;
    if (ok) n -= pad;
  }
  return n;
}

static size_t encrypt(const uint8_t* in, size_t n, uint8_t* out) {
  const size_t total = (n / 16 + 1) * 16;   // PKCS#7 always adds 1..16 bytes
  uint8_t buf[256];
  if (total > sizeof buf) return 0;
  memcpy(buf, in, n);
  memset(buf + n, (int)(total - n), total - n);
  mbedtls_aes_context c;
  mbedtls_aes_init(&c);
  mbedtls_aes_setkey_enc(&c, aesKey, 128);
  uint8_t iv[16];
  memcpy(iv, aesIv, 16);
  mbedtls_aes_crypt_cbc(&c, MBEDTLS_AES_ENCRYPT, total, iv, buf, out);
  mbedtls_aes_free(&c);
  return total;
}

static int rng(uint8_t* dest, unsigned size) {
  esp_fill_random(dest, size);
  return 1;
}

// ------------------------------------------------------------------ connection
static NimBLEClient* client = nullptr;
static const char* volatile stage = "start";   // where the task is (serial 'e')
static volatile uint32_t stageMs = 0;
static void at(const char* s) { stage = s; stageMs = millis(); }
// A half-awake unit can leave service discovery (or the handshake) hanging with no end:
// the watchdog drops the link when connecting takes too long, which ends the waiting call.
static volatile uint32_t connectStartMs = 0;   // 0 = not connecting
static void watchdog(void*) {
  const uint32_t t0 = connectStartMs;
  if (t0 && millis() - t0 > 20000 && client && client->isConnected()) {
    connectStartMs = 0;
    Serial.println("[ef] connecting took over 20 s - dropping the link");
    client->disconnect();
  }
}
static NimBLERemoteCharacteristic* chWrite = nullptr;

static bool send(const uint8_t* p, size_t n) {
  if (!chWrite || !client->isConnected()) return false;
  return chWrite->writeValue(p, n, chWrite->canWrite());
}

// v2 packet from us (src 0x21) to dst; encrypted and wrapped when the link is.
static bool sendPacket(uint8_t dst, uint8_t cmdSet, uint8_t cmdId, const uint8_t* payload, uint16_t len) {
  uint8_t pkt[128], enc[160], out[176];
  size_t n = efproto::buildPacket(pkt, 0x21, dst, cmdSet, cmdId, payload, len);
  if (!encrypted) return send(pkt, n);
  size_t e = encrypt(pkt, n, enc);
  if (!e) return false;
  return send(out, efproto::buildEnc(out, 1, enc, (uint16_t)e));
}

// Send the switch commands asked for since the last call (toggle()).
static void sendSwitches() {
  for (int i = 0; i < efproto::OUTPUTS; i++) {
    portENTER_CRITICAL(&mux);
    data.settle(millis());
    const int8_t want = data.sent[i] ? -1 : data.want[i];
    if (want >= 0) data.sent[i] = true;
    portEXIT_CRITICAL(&mux);
    if (want < 0) continue;
    static const char* const names[] = {"AC", "USB", "12V"};
    const efproto::SwitchCmd c = efproto::switchOutput((efproto::Output)i, want);
    const bool ok = sendPacket(c.dst, c.cmdSet, c.cmdId, c.payload, c.len);
    elog("[ef] switch %s %s%s\n", names[i], want ? "on" : "off", ok ? "" : ": write failed");
    if (ok) continue;
    portENTER_CRITICAL(&mux);
    data.want[i] = -1;
    portEXIT_CRITICAL(&mux);
  }
}

static constexpr size_t REPLY_MAX = 300;

// Parse what has arrived. Handshake replies (EncPacket type 0) whose first byte is `want`
// and at least minLen long are copied to reply (returns their length). Data frames are
// applied on the way; an auth reply (0x35/0x35) is copied to *auth and sets *gotAuth.
static size_t process(uint8_t want, size_t minLen, uint8_t* reply, efproto::Frame* auth, bool* gotAuth) {
  pump();
  size_t got = 0;
  for (;;) {
    if (!framed) {   // plain firmware: the stream is v2 frames
      efproto::Frame f;
      bool ok;
      size_t used = efproto::take(wb, wLen, f, ok);
      if (!used) break;
      if (ok && handleFrame(f, auth) && gotAuth) *gotAuth = true;
      drop(used);
      continue;
    }
    uint8_t type;
    const uint8_t* p;
    uint16_t len;
    bool ok;
    size_t used = efproto::takeEnc(wb, wLen, type, p, len, ok);
    if (!used) break;
    if (ok && type == 0) {
      if (reply && !got && len >= minLen && len <= REPLY_MAX && len && p[0] == want) { memcpy(reply, p, len); got = len; }
    } else if (ok && type == 1 && encrypted) {
      size_t n = decrypt(p, len, plain);
      if (n && handleV2(plain, n, auth) && gotAuth) *gotAuth = true;
      else if (n && plain[0] != 0xAA && rawLogged < 6) { rawLogged++; elogHex("undecodable", plain, n < 48 ? n : 48); }
    }
    drop(used);
    // auth->payload points into `plain`: the next packet (often the first heartbeat, right behind
    // the login reply) would overwrite it before the caller reads it. Leave that for the next call.
    if (gotAuth && *gotAuth) break;
  }
  return got;
}

static size_t waitReply(uint8_t want, size_t minLen, uint8_t* reply, uint32_t timeoutMs) {
  const uint32_t t0 = millis();
  while (client->isConnected() && millis() - t0 < timeoutMs) {
    size_t n = process(want, minLen, reply, nullptr, nullptr);
    if (n) return n;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  return 0;
}

// Wait for the auth reply with this cmd id (or, for the login, the first heartbeat).
static bool waitAuth(uint8_t cmdId, efproto::Frame& f, uint32_t timeoutMs, bool heartbeatCounts) {
  const uint32_t t0 = millis(), hb0 = lastHeartMs;
  while (client->isConnected() && millis() - t0 < timeoutMs) {
    bool got = false;
    process(0, 0, nullptr, &f, &got);
    if (got && f.cmdId == cmdId) return true;
    if (heartbeatCounts && lastHeartMs != hb0) { f.len = 0; return true; }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  return false;
}

// A refusal that won't go away by itself (wrong ID, other account...) waits long before the
// next try; codes 1, 2 and 5 are transient ("try again" in ha-ef-ble).
static bool loginRefused = false;

static const char* authError(uint8_t code) {
  loginRefused = !(code == 1 || code == 2 || code == 5);
  switch (code) {
    case 1: return "login: token refresh, retry";
    case 2: return "login: unit internal error";
    case 3: return "login: bound to other user";
    case 4: return "login: bind it in the app";
    case 6: return "login: wrong ecoflow_user";
    case 7: return "login: too many devices";
    default: return "login refused";
  }
}

// Type 7: key exchange, session key, auth status, login. Returns null or what failed.
static const char* handshake(const char* sn) {
  const uECC_Curve curve = uECC_secp160r1();
  uint8_t priv[21], pub[40], reply[REPLY_MAX];
  if (!uECC_make_key(pub, priv, curve)) return "handshake failed (key)";

  // 1. public keys
  uint8_t req[48], out[64];
  req[0] = 0x01; req[1] = 0x00;
  memcpy(req + 2, pub, 40);
  if (!send(out, efproto::buildEnc(out, 0, req, 42))) return "handshake failed (write)";
  size_t n = waitReply(0x01, 43, reply, 5000);
  if (!n) return "handshake: no key reply";
  // key type 1..4 would be longer keys on other curves; the Delta 2 family uses 40 bytes (secp160r1)
  if (reply[2] >= 1 && reply[2] <= 4) { elog("[ef] unsupported key type %u\n", reply[2]); return "handshake: key type"; }
  if (!uECC_valid_public_key(reply + 3, curve)) { elogHex("bad key", reply, n < 48 ? n : 48); return "handshake: bad unit key"; }
  uint8_t shared[20];
  if (!uECC_shared_secret(reply + 3, priv, shared, curve)) return "handshake failed (ecdh)";
  memcpy(aesKey, shared, 16);
  md5(shared, 20, aesIv);
  elog("[ef] keys exchanged\n");
  memLog("after ecdh");

  // 2. session key: srand + seed, encrypted with the shared key
  req[0] = 0x02;
  if (!send(out, efproto::buildEnc(out, 0, req, 1))) return "handshake failed (write)";
  n = waitReply(0x02, 33, reply, 5000);
  if (!n) return "handshake: no session reply";
  uint8_t d[64];
  size_t dn = decrypt(reply + 1, n - 1 < 64 ? n - 1 : 64, d);
  if (dn < 18) { elogHex("session reply", reply, n < 48 ? n : 48); return "handshake: short session"; }
  const long pos = efproto::keyPos(d + 16, EF_KEYDATA_LEN);
  if (pos < 0) { elog("[ef] seed %02x %02x outside the key table\n", d[16], d[17]); return "handshake: unknown seed"; }
  uint8_t km[32];
  memcpy(km, EF_KEYDATA + pos, 16);
  memcpy(km + 16, d, 16);
  md5(km, 32, aesKey);   // the IV stays md5(shared)
  encrypted = true;
  elog("[ef] session key set (seed %02x %02x)\n", d[16], d[17]);
  memLog("after first aes");

  // 3. auth status (wakes the unit up)
  efproto::Frame f;
  if (!sendPacket(0x35, 0x35, 0x89, nullptr, 0)) return "handshake failed (write)";
  if (waitAuth(0x89, f, 5000, false)) elogHex("auth status", f.payload, f.len);
  else elog("[ef] no auth status reply, logging in anyway\n");

  // 4. login: MD5(user id + serial) as 32 upper-case hex digits
  char idsn[48];
  snprintf(idsn, sizeof idsn, "%s%s", settings::snapshot().ecoflowUser, sn);
  uint8_t h[16];
  md5((const uint8_t*)idsn, strlen(idsn), h);
  char token[33];
  for (int i = 0; i < 16; i++) snprintf(token + 2 * i, 3, "%02X", h[i]);
  if (!sendPacket(0x35, 0x35, 0x86, (const uint8_t*)token, 32)) return "handshake failed (write)";
  if (!waitAuth(0x86, f, 8000, true)) return "login: no answer";
  if (f.len) {
    elog("[ef] login reply %02x (%u bytes)\n", f.payload[0], f.len);
    if (f.payload[0] != 0) return authError(f.payload[0]);
  }
  elog("[ef] logged in\n");
  memLog("logged in");
  return nullptr;
}

static NimBLERemoteCharacteristic* findChars() {
  // the pair the Delta 2 uses, then the other ones ha-ef-ble knows
  static const char* known[][2] = {
    {"00000003-0000-1000-8000-00805f9b34fb", "00000002-0000-1000-8000-00805f9b34fb"},
    {"6e400003-b5a3-f393-e0a9-e50e24dcca9e", "6e400002-b5a3-f393-e0a9-e50e24dcca9e"},
    {"70d51002-2c7f-4e75-ae8a-d758951ce4e0", "70d51001-2c7f-4e75-ae8a-d758951ce4e0"},
    {"0000ff02-0000-1000-8000-00805f9b34fb", "0000ff01-0000-1000-8000-00805f9b34fb"},
  };
  for (auto* svc : client->getServices(true)) {
    elog("[ef]  service %s\n", svc->getUUID().toString().c_str());
    for (auto* c : svc->getCharacteristics(true))
      elog("[ef]    char %s%s%s%s\n", c->getUUID().toString().c_str(), c->canNotify() ? " notify" : "",
           c->canWrite() ? " write" : "", c->canWriteNoResponse() ? " write-nr" : "");
  }
  for (auto& k : known) {
    NimBLERemoteCharacteristic *rx = nullptr, *tx = nullptr;
    for (auto* svc : client->getServices()) {
      for (auto* c : svc->getCharacteristics()) {
        if (c->getUUID() == NimBLEUUID(k[0]) && (c->canNotify() || c->canIndicate())) rx = c;
        if (c->getUUID() == NimBLEUUID(k[1]) && (c->canWrite() || c->canWriteNoResponse())) tx = c;
      }
    }
    if (rx && tx) { chWrite = tx; return rx; }
  }
  return nullptr;
}

// Returns null when the link just dropped, else why it was given up.
static const char* session(int encType, const char* sn) {
  at("discovery");
  NimBLERemoteCharacteristic* rx = findChars();
  if (!rx) {
    elog("[ef] %u services found%s\n", (unsigned)client->getServices().size(), client->isConnected() ? "" : ", link dropped");
    return client->isConnected() ? "unknown Bluetooth layout" : nullptr;
  }
  portENTER_CRITICAL(&mux);
  inLen = 0;
  portEXIT_CRITICAL(&mux);
  wLen = 0; rawLogged = 0; encrypted = false; nSeen = 0;
  framed = encType == 7;
  memset(aesKey, 0, sizeof aesKey);
  at("subscribe");
  if (!rx->subscribe(rx->canNotify(), onNotify)) return "subscribe failed";
  at("handshake");
  setState(EF_WAITING, encType == 7 ? "logging in" : "waiting for data");
  if (encType == 7) {
    if (const char* err = handshake(sn)) return client->isConnected() ? err : nullptr;
    setState(EF_WAITING, "waiting for data");
  }
  connectStartMs = 0;   // logged in (or plain): the no-heartbeat check takes over
  at("streaming");
  lastHeartMs = millis();
  const uint32_t streamStart = millis();
  bool memLogged = false;
  while (client->isConnected()) {
    if (!memLogged && millis() - streamStart > 10000) { memLogged = true; memLog("streaming"); }
    process(0, 0, nullptr, nullptr, nullptr);
    sendSwitches();
    if (millis() - lastHeartMs > EF_NO_DATA_MS) {
      elog("[ef] no heartbeat for %u s (%lu bytes received)\n", EF_NO_DATA_MS / 1000, (unsigned long)rawBytes);
      return "no data from the unit";
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  return nullptr;
}

void printStatus() {
  Data d = latest();
  static const char* names[] = {"searching", "connecting", "waiting", "live", "failed"};
  Serial.printf("[ef] task: %s for %lu s\n", stage, (unsigned long)((millis() - stageMs) / 1000));
  Serial.printf("[ef] %s%s%s  %s  enc %d  user id %s  adv level %d %% (%lus ago)  soc %.1f %%  in %d W (AC %d, DC %d)"
                "  out %d W  full in %d min  empty in %d min  limit %d %%  rx %lu bytes, %lu dropped\n",
                names[d.state], d.note ? ": " : "", d.note ? d.note : "", d.sn, d.encType,
                cfg.ecoflowUser[0] ? "set" : "not set", (int)d.advertised.percent,
                d.advertised.percent >= 0 ? (unsigned long)((millis() - d.advertised.ms) / 1000) : 0,
                d.charge(millis()), d.live.inW, d.live.acInW, d.live.dcInW, d.live.outW, d.live.minToFull,
                d.live.minToEmpty, d.live.chargeLimit,
                (unsigned long)rawBytes, (unsigned long)dropped);
  const uint32_t now = millis();
  Serial.printf("[ef] outputs (1 on, 0 off, -1 unknown): AC %d (inverter %d, PD %d), USB %d, 12V %d\n",
                d.output(efproto::OUT_AC, now), d.live.invAc, d.live.on[efproto::OUT_AC],
                d.output(efproto::OUT_USB, now), d.output(efproto::OUT_12V, now));
  uint8_t* buf = dump;
  if (!buf) return;
  for (int w = 0; w < 2; w++) {
    portENTER_CRITICAL(&mux);
    uint16_t n = w ? lastEmsLen : lastPdLen;
    memcpy(buf, w ? lastEms : lastPd, n);
    portEXIT_CRITICAL(&mux);
    if (!n) continue;
    Serial.printf("[ef] %s payload (%u bytes):", w ? "EMS" : "PD", n);
    for (int i = 0; i < n; i++) Serial.printf("%s%02x", i % 32 ? " " : "\n  ", buf[i]);
    Serial.println();
  }
}

static void task(void*) {
  uECC_set_rng(rng);
  esp_timer_create_args_t ta = {};
  ta.callback = watchdog;
  ta.name = "ef_wd";
  esp_timer_handle_t timer;
  if (esp_timer_create(&ta, &timer) == ESP_OK) esp_timer_start_periodic(timer, 2000000);
  NimBLEScan* scan = NimBLEDevice::getScan();
  uint32_t retryAt = 0;   // no connection attempts before this (millis)
  for (;;) {
    found = false;
    connectWanted = (int32_t)(millis() - retryAt) >= 0;
    at("scanning");
    for (int i = 0; i < 40 && !found; i++) {
      if (!scan->isScanning()) scan->start(4000, false, false);
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    connectWanted = false;
    // Freeze the address, serial and encryption type together before connecting.
    const uint32_t now = millis();
    portENTER_CRITICAL(&mux);
    const Data d = data;
    const NimBLEAddress addr = foundAddr;
    // NimBLE reports a device once per scan: an advertisement from the last few seconds is just as good
    const bool ready = (int32_t)(now - retryAt) >= 0;
    const bool connect = ready && d.sn[0] && now - d.advMs < 15000 && canConnect(d.encType);
    if (connect) {
      data.state = EF_CONNECTING;
      data.note = nullptr;
    } else if (d.state != EF_FAILED || ready) {
      const bool seen = d.sn[0] && now - d.advMs < 60000;
      data.state = EF_SEARCHING;
      data.note = !seen ? nullptr
                : d.encType == 7 && !cfg.ecoflowUser[0] ? "ecoflow_user not set"
                : !canConnect(d.encType) ? "encryption not supported" : nullptr;
    }
    portEXIT_CRITICAL(&mux);
    if (!connect) { vTaskDelay(pdMS_TO_TICKS(6000)); continue; }   // advertisement only: look again in ~10 s

    memLog("before connect");
    connectStartMs = millis();
    if (!client) {
      client = NimBLEDevice::createClient();
      client->setConnectTimeout(5000);
    }
    at("connect");
    if (!client->connect(addr)) {
      connectStartMs = 0;
      setState(EF_SEARCHING);
      elog("[ef] connect failed\n");
      retryAt = millis() + 5000;
      continue;
    }
    elog("[ef] connected, MTU %u\n", client->getMTU());
    memLog("connected");
    at("session");
    const char* why = session(d.encType, d.sn);
    connectStartMs = 0;
    portENTER_CRITICAL(&mux);
    data.endSession(why);
    lastPdLen = lastEmsLen = 0;
    portEXIT_CRITICAL(&mux);
    lastHeartMs = 0;
    at("disconnect");
    if (client->isConnected()) client->disconnect();
    elog("[ef] disconnected%s%s\n", why ? ": " : "", why ? why : "");
    // a refused login won't change by itself: leave the unit to the EcoFlow app for a while
    const bool login = why && loginRefused;
    loginRefused = false;
    retryAt = millis() + (why ? (login ? 600000 : 15000) : 2000);
  }
}

void begin() {
  // the scan is set up here, before obd::begin(): the ELM adapter search shares it
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(new ScanCb(), false);
  scan->setActiveScan(true);    // the name is often only in the scan response
  scan->setInterval(100);
  scan->setWindow(50);          // leave radio time for the phone link
  logBuf = (char*)heap_caps_malloc(LOG_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  inbox = (uint8_t*)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  wb = (uint8_t*)heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  plain = (uint8_t*)heap_caps_malloc(1040, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  lastPd = (uint8_t*)heap_caps_malloc(efproto::MAX_PAYLOAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  lastEms = (uint8_t*)heap_caps_malloc(efproto::MAX_PAYLOAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  dump = (uint8_t*)heap_caps_malloc(efproto::MAX_PAYLOAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!logBuf || !inbox || !wb || !plain || !lastPd || !lastEms || !dump) { Serial.println("[ef] PSRAM alloc FAILED"); return; }
  xTaskCreatePinnedToCoreWithCaps(task, "ecoflow", 8192, nullptr, 2, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

}  // namespace ecoflow
