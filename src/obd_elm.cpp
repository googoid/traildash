#include "obd_elm.h"
#include "config.h"
#include "obd_proto.h"
#include "settings.h"
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <ctype.h>
#include <string.h>

namespace obdelm {

static Log olog = nullptr;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// Buffers in PSRAM (internal RAM is short), allocated in begin(): only with obd_elm.
static constexpr size_t RX_BUF = 1024;
static char* rx = nullptr;      // adapter answer, filled by the notify callback; guarded by mux
static char* answer = nullptr;  // request()'s copy of it (only the OBD task asks)

void begin(Log log) {
  olog = log;
  rx = (char*)heap_caps_malloc(RX_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  answer = (char*)heap_caps_malloc(RX_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!rx || !answer) olog("[obd] ELM: PSRAM alloc FAILED\n");
}

// ------------------------------------------------------------------ scan
// NimBLE has one scan: ecoflow.cpp owns its callback and hands every advertisement here too.
static volatile bool searching = false, found = false;
static NimBLEAddress foundAddr;

static bool nameMatches(const std::string& n) {
  std::string l = n;
  for (auto& c : l) c = (char)tolower((unsigned char)c);
  const Settings s = settings::snapshot();   // a text setting: never read from cfg itself
  if (s.obdName[0] && l.find(s.obdName) != std::string::npos) return true;
  for (const char* key : OBD_ELM_NAME_KEYS)
    if (l.find(key) != std::string::npos) return true;
  return false;
}

void onAdvert(const NimBLEAdvertisedDevice* d) {
  if (!searching || found || !d->haveName() || !nameMatches(d->getName())) return;
  olog("[obd] found \"%s\" %s rssi %d\n", d->getName().c_str(), d->getAddress().toString().c_str(), d->getRSSI());
  foundAddr = d->getAddress();
  found = true;
}

bool find() {
  NimBLEScan* scan = NimBLEDevice::getScan();
  found = false;
  searching = true;
  // a scan reports each device once: start a fresh one (the EcoFlow task may have one running)
  if (scan->isScanning()) scan->stop();
  scan->start(5000, false, true);
  for (int i = 0; i < 55 && !found; i++) vTaskDelay(pdMS_TO_TICKS(100));
  searching = false;
  return found;
}

// ------------------------------------------------------------------ connection
static NimBLEClient* client = nullptr;
static const NimBLERemoteCharacteristic* chrTx = nullptr;   // commands go here

// rx: the adapter's answer until the '>' prompt. Closed once cmd() takes it, so the copy out of
// PSRAM runs without the lock (late bytes are dropped).
static size_t rxLen = 0;
static volatile bool prompt = false;
static bool rxClosed = true;

static void onNotify(NimBLERemoteCharacteristic*, uint8_t* p, size_t n, bool) {
  if (!rx) return;
  portENTER_CRITICAL(&mux);
  for (size_t i = 0; i < n && !rxClosed; i++) {
    const char c = (char)p[i];
    if (c == '>') { prompt = true; continue; }
    if (rxLen < RX_BUF - 1) rx[rxLen++] = c;
  }
  portEXIT_CRITICAL(&mux);
}

// The UART-like characteristics: one that notifies, one that takes writes, in the same
// non-standard service. Vgate adapters use either one characteristic for both or an FFF0-style pair.
static bool findChars() {
  chrTx = nullptr;
  const NimBLERemoteCharacteristic* chrRx = nullptr;
  for (auto* svc : client->getServices(true)) {
    olog("[obd]  service %s\n", svc->getUUID().toString().c_str());
    for (auto* c : svc->getCharacteristics(true))
      olog("[obd]    char %s%s%s%s%s\n", c->getUUID().toString().c_str(), c->canNotify() ? " notify" : "",
           c->canIndicate() ? " indicate" : "", c->canWrite() ? " write" : "", c->canWriteNoResponse() ? " write-nr" : "");
    // skip GAP / GATT / device information
    const NimBLEUUID u = svc->getUUID();
    if (u == NimBLEUUID((uint16_t)0x1800) || u == NimBLEUUID((uint16_t)0x1801) || u == NimBLEUUID((uint16_t)0x180A)) continue;
    const NimBLERemoteCharacteristic *r = nullptr, *t = nullptr;
    for (auto* c : svc->getCharacteristics()) {
      if (!r && (c->canNotify() || c->canIndicate())) r = c;
      if (!t && (c->canWrite() || c->canWriteNoResponse())) t = c;
    }
    if (r && t && !chrRx) { chrRx = r; chrTx = t; }   // keep listing the rest for the log
  }
  if (!chrRx || !chrTx) { olog("[obd] no UART characteristics found\n"); return false; }
  olog("[obd] rx %s  tx %s\n", chrRx->getUUID().toString().c_str(), chrTx->getUUID().toString().c_str());
  return chrRx->subscribe(chrRx->canNotify(), onNotify);
}

bool connected() { return client && client->isConnected(); }

void disconnect() {
  if (connected()) client->disconnect();
}

// Send a command, wait for the '>' prompt. The answer (without prompt, CRs as '\n', no empty
// lines) goes to out. False: no prompt in time, or the adapter is gone.
static bool cmd(const char* c, char* out, size_t outSz, uint32_t timeoutMs = OBD_ELM_CMD_TIMEOUT_MS) {
  if (!connected() || !rx) return false;
  portENTER_CRITICAL(&mux);
  rxLen = 0; prompt = false; rxClosed = false;
  portEXIT_CRITICAL(&mux);

  char line[40];
  const int n = snprintf(line, sizeof line, "%s\r", c);
  const bool withResponse = chrTx->canWrite();
  for (int i = 0; i < n; i += 20)   // default ATT MTU payload
    if (!chrTx->writeValue((const uint8_t*)line + i, min(20, n - i), withResponse)) return false;

  const uint32_t t0 = millis();
  while (!prompt && millis() - t0 < timeoutMs) {
    if (!connected()) return false;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  portENTER_CRITICAL(&mux);
  rxClosed = true;
  const size_t len = rxLen;
  const bool ok = prompt;
  portEXIT_CRITICAL(&mux);
  size_t j = 0;
  for (size_t i = 0; i < len && j < outSz - 1; i++) {
    char ch = rx[i] == '\r' ? '\n' : rx[i];
    if (ch == '\n' && (j == 0 || out[j - 1] == '\n')) continue;
    out[j++] = ch;
  }
  while (j && (out[j - 1] == '\n' || out[j - 1] == ' ')) j--;
  out[j] = 0;
  return ok;
}

static uint8_t proto = 0;      // ATDPN, 0 = not known yet
static bool countOk = true;    // takes a response count ("010D1": stop after one answer)
static bool headerSet = false; // ATSH to one ECU (7E0) in effect

uint8_t protocol() {
  if (proto) return proto;
  char r[16];
  if (!cmd("ATDPN", r, sizeof r)) return 0;
  const char c = (char)toupper((unsigned char)(r[0] == 'A' ? r[1] : r[0]));   // "A6" = found by the automatic search
  proto = isdigit((unsigned char)c) ? c - '0' : c >= 'A' && c <= 'C' ? c - 'A' + 10 : 0;
  return proto;
}

static bool isCan() { const uint8_t p = protocol(); return p >= 6 && p <= 9; }

bool connect() {
  if (!client) {
    client = NimBLEDevice::createClient();
    client->setConnectTimeout(5000);
  }
  if (!client->connect(foundAddr)) {
    olog("[obd] connect failed\n");
    return false;
  }
  olog("[obd] connected, MTU %u\n", client->getMTU());
  proto = 0;
  countOk = true;
  headerSet = false;
  if (!findChars()) { disconnect(); return false; }
  char r[128];
  // ATZ resets the adapter; it answers with its version string
  if (!cmd("ATZ", r, sizeof r, 3000)) { olog("[obd] ATZ: no prompt\n"); disconnect(); return false; }
  olog("[obd] ATZ -> \"%s\"\n", r);
  vTaskDelay(pdMS_TO_TICKS(200));
  // echo, line feeds, spaces, headers off; adaptive timing; automatic protocol search
  for (const char* c : {"ATE0", "ATL0", "ATS0", "ATH0", "ATAT1", "ATSP0"})
    if (!cmd(c, r, sizeof r)) { olog("[obd] %s: no prompt\n", c); disconnect(); return false; }
  return true;
}

int request(const uint8_t* req, int n, uint8_t* out, int cap, bool single, uint32_t timeoutMs) {
  if (n < 1 || n > 7) return 0;
  // On CAN the adapter waits for more answers until its timeout, unless told how many to expect.
  // A count cuts a long reply short, so only for one-frame replies.
  const bool count = single && countOk && proto >= 6 && proto <= 9;
  char c[20];
  int k = 0;
  for (int i = 0; i < n; i++) k += snprintf(c + k, sizeof c - k, "%02X", req[i]);
  if (count) c[k++] = '1', c[k] = 0;
  char* r = answer;
  if (!r || !cmd(c, r, RX_BUF, timeoutMs ? timeoutMs : OBD_ELM_CMD_TIMEOUT_MS)) return 0;
  if (count && strchr(r, '?')) {
    countOk = false;
    olog("[obd] adapter doesn't take response counts\n");
    return request(req, n, out, cap, single, timeoutMs);
  }
  return obdproto::elmReply(r, req, n, out, cap);
}

bool setHeader(uint16_t id) {
  if (!isCan()) return false;
  char c[12], r[32];
  snprintf(c, sizeof c, "ATSH%03X", id);
  if (!cmd(c, r, sizeof r) || !strstr(r, "OK")) return false;
  headerSet = id != 0x7DF;
  return true;
}

void newSearch() {
  char r[32];
  if (headerSet && cmd("ATSH7DF", r, sizeof r)) headerSet = false;
  proto = 0;
}

bool volts(float& v) {
  char r[32];
  if (!cmd("ATRV", r, sizeof r)) return false;
  v = (float)atof(r);
  return v > 5 && v < 20;
}

void describe() {
  char r[64];
  if (cmd("ATDP", r, sizeof r)) olog("[obd] protocol %u: %s\n", protocol(), r);
  if (cmd("ATRV", r, sizeof r)) olog("[obd] adapter voltage %s\n", r);
}

}  // namespace obdelm
