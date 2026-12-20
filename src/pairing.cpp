#include "pairing.h"
#include "sha256.h"
#include <mutex>
#include <stdio.h>
#include <string.h>

namespace pairing {

// ------------------------------------------------------------------ HMAC

void hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t msgLen, uint8_t out[PROOF_LEN]) {
  uint8_t k[64] = {};
  if (keyLen > 64) {
    Sha256 s;
    s.add(key, keyLen);
    s.finish(k);
  } else {
    memcpy(k, key, keyLen);
  }
  uint8_t pad[64], inner[32];
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
  Sha256 in;
  in.add(pad, 64);
  in.add(msg, msgLen);
  in.finish(inner);
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
  Sha256 outer;
  outer.add(pad, 64);
  outer.add(inner, 32);
  outer.finish(out);
}

// ------------------------------------------------------------------ stored form
static const char* const sensorKey[SENSOR_COUNT] = {"imu", "air"};

static size_t hex(char* out, size_t size, const char* name, const uint8_t* p, size_t n) {
  if (size < strlen(name) + 2 * n + 3) return 0;
  size_t k = (size_t)snprintf(out, size, "%s=", name);
  for (size_t i = 0; i < n; i++) k += (size_t)snprintf(out + k, size - k, "%02x", p[i]);
  out[k++] = '\n';
  out[k] = 0;
  return k;
}

// All of it or nothing: half a record would pair something else.
size_t format(const Store& s, char* out, size_t size) {
  size_t n = 0;
  bool ok = size > 0;
  auto add = [&](const char* name, const uint8_t* p, size_t len) {
    const size_t k = ok ? hex(out + n, size - n, name, p, len) : 0;
    ok = ok && k;
    n += k;
  };
  if (s.hasKey) add("key", s.key, KEY_LEN);
  for (int i = 0; i < SENSOR_COUNT; i++)
    if (s.hasSensor[i]) add(sensorKey[i], s.sensor[i], ADDR_LEN);
  if (size && (!ok || !n)) out[0] = 0;
  return ok ? n : 0;
}

static int nibble(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Exactly n bytes of hex up to the end of the line.
static bool unhex(const char* p, uint8_t* out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    const int a = nibble(p[2 * i]);
    const int b = a < 0 ? -1 : nibble(p[2 * i + 1]);
    if (b < 0) return false;
    out[i] = (uint8_t)(a << 4 | b);
  }
  const char end = p[2 * n];
  return end == '\n' || end == '\r' || end == 0;
}

bool parse(const char* text, Store& s) {
  Store r;
  for (const char* line = text; line && *line; ) {
    const char* next = strchr(line, '\n');
    const char* eq = strchr(line, '=');
    if (eq && (!next || eq < next)) {
      const size_t klen = (size_t)(eq - line);
      bool ok = true;
      if (klen == 3 && !memcmp(line, "key", 3)) ok = r.hasKey = unhex(eq + 1, r.key, KEY_LEN);
      for (int i = 0; i < SENSOR_COUNT; i++)
        if (klen == strlen(sensorKey[i]) && !memcmp(line, sensorKey[i], klen)) ok = r.hasSensor[i] = unhex(eq + 1, r.sensor[i], ADDR_LEN);
      if (!ok) { s = Store(); return false; }
    }
    line = next ? next + 1 : nullptr;
  }
  s = r;
  return true;
}

// ------------------------------------------------------------------ state
static std::mutex mutex;
static Store store;
static bool loaded = false, changed = false;
static bool window = false;
static uint32_t windowAt = 0;
static const char* notice = nullptr;

static constexpr int LINKS = 4;   // see CONFIG_BT_NIMBLE_MAX_CONNECTIONS
static constexpr uint16_t NO_CONN = 0xFFFF;
struct Link {
  uint16_t conn = NO_CONN;
  bool authorized = false;
  uint8_t nonce[NONCE_LEN];
};
static Link links[LINKS];

static Link* find(uint16_t conn) {
  for (Link& l : links)
    if (l.conn == conn && conn != NO_CONN) return &l;
  return nullptr;
}

static bool isOpen(uint32_t now) {
  if (window && now - windowAt >= WINDOW_MS) window = false;
  return window;
}

void load(const Store& s) {
  std::lock_guard<std::mutex> lock(mutex);
  store = s;
  loaded = true;
}

bool ready() {
  std::lock_guard<std::mutex> lock(mutex);
  return loaded;
}

void openWindow(uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  window = true;
  windowAt = now;
}

bool windowOpen(uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  return isOpen(now);
}

void forget() {
  std::lock_guard<std::mutex> lock(mutex);
  store = Store();
  for (Link& l : links) l.authorized = false;
  window = false;
  changed = true;
}

void onConnect(uint16_t conn, const uint8_t nonce[NONCE_LEN]) {
  std::lock_guard<std::mutex> lock(mutex);
  Link* l = find(conn);
  for (Link& free : links)
    if (!l && free.conn == NO_CONN) l = &free;
  if (!l) return;   // more links than the stack allows: it stays unauthorized
  l->conn = conn;
  l->authorized = false;
  memcpy(l->nonce, nonce, NONCE_LEN);
}

void onDisconnect(uint16_t conn) {
  std::lock_guard<std::mutex> lock(mutex);
  if (Link* l = find(conn)) *l = Link();
}

size_t status(uint16_t conn, uint32_t now, uint8_t out[STATUS_LEN]) {
  std::lock_guard<std::mutex> lock(mutex);
  const Link* l = find(conn);
  memset(out, 0, STATUS_LEN);
  out[0] = VERSION;
  out[1] = (store.hasKey ? FLAG_PAIRED : 0) | (isOpen(now) ? FLAG_WINDOW : 0)
         | (loaded && (!store.hasKey || (l && l->authorized)) ? FLAG_AUTHORIZED : 0)
         | (store.hasSensor[SENSOR_IMU] ? FLAG_IMU : 0) | (store.hasSensor[SENSOR_AIR] ? FLAG_AIR : 0);
  if (l) memcpy(out + 2, l->nonce, NONCE_LEN);
  return STATUS_LEN;
}

bool write(uint16_t conn, const uint8_t* p, size_t n, uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  Link* l = find(conn);
  if (!loaded || !l || !n) return false;
  if (p[0] == OP_ENROLL && n == 1 + KEY_LEN) {
    if (!isOpen(now)) return false;
    memcpy(store.key, p + 1, KEY_LEN);
    store.hasKey = true;
    for (Link& other : links) other.authorized = false;   // a phone with the old key is out
    l->authorized = true;
    changed = true;
    notice = "PHONE PAIRED";
    return true;
  }
  if (p[0] == OP_PROVE && n == 1 + PROOF_LEN && store.hasKey) {
    uint8_t want[PROOF_LEN];
    hmacSha256(store.key, KEY_LEN, l->nonce, NONCE_LEN, want);
    uint8_t diff = 0;   // every byte compared, whatever the first difference
    for (size_t i = 0; i < PROOF_LEN; i++) diff |= want[i] ^ p[1 + i];
    if (!diff) l->authorized = true;
    return !diff;
  }
  return false;
}

bool phoneAllowed(uint16_t conn) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!loaded) return false;
  if (!store.hasKey) return true;
  const Link* l = find(conn);
  return l && l->authorized;
}

bool sensorAllowed(Sensor kind, const uint8_t addr[ADDR_LEN], bool otherConnected, uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!loaded || kind >= SENSOR_COUNT) return false;
  const bool known = store.hasSensor[kind];
  if (known && !memcmp(store.sensor[kind], addr, ADDR_LEN)) return true;
  if (!isOpen(now)) return !known;   // nothing pinned yet: open, as before pairing
  if (otherConnected) return false;
  memcpy(store.sensor[kind], addr, ADDR_LEN);
  store.hasSensor[kind] = true;
  changed = true;
  notice = kind == SENSOR_IMU ? "TILT SENSOR PAIRED" : "AIR SENSOR PAIRED";
  return true;
}

bool takeChange(Store& out) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!changed) return false;
  changed = false;
  out = store;
  return true;
}

const char* takeNotice() {
  std::lock_guard<std::mutex> lock(mutex);
  const char* n = notice;
  notice = nullptr;
  return n;
}

}  // namespace pairing
