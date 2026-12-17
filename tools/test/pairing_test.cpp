// BLE pairing (src/pairing.cpp): the pairing window, phone enrollment and proof, sensor pinning.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "pairing.h"

using namespace pairing;

static void hexOf(const uint8_t* p, size_t n, char* out) {
  for (size_t i = 0; i < n; i++) std::snprintf(out + 2 * i, 3, "%02x", p[i]);
}

static void nonceOf(uint8_t seed, uint8_t out[NONCE_LEN]) {
  for (size_t i = 0; i < NONCE_LEN; i++) out[i] = (uint8_t)(seed + 7 * i);
}
static void connect(uint16_t conn, uint8_t seed) {
  uint8_t n[NONCE_LEN];
  nonceOf(seed, n);
  onConnect(conn, n);
}
static uint8_t flags(uint16_t conn, uint32_t now) {
  uint8_t s[STATUS_LEN];
  assert(status(conn, now, s) == STATUS_LEN && s[0] == VERSION);
  return s[1];
}
static bool enroll(uint16_t conn, const uint8_t key[KEY_LEN], uint32_t now) {
  uint8_t m[1 + KEY_LEN] = {OP_ENROLL};
  std::memcpy(m + 1, key, KEY_LEN);
  return write(conn, m, sizeof m, now);
}
// What the phone does: read the nonce, answer with its HMAC.
static bool prove(uint16_t conn, const uint8_t key[KEY_LEN], uint32_t now) {
  uint8_t s[STATUS_LEN], m[1 + PROOF_LEN] = {OP_PROVE};
  status(conn, now, s);
  hmacSha256(key, KEY_LEN, s + 2, NONCE_LEN, m + 1);
  return write(conn, m, sizeof m, now);
}

// RFC 4231 test cases 1, 2 and 6 (a key longer than the block).
static void hmacVectors() {
  uint8_t out[PROOF_LEN], key[131];
  char text[65];
  std::memset(key, 0x0b, 20);
  hmacSha256(key, 20, (const uint8_t*)"Hi There", 8, out);
  hexOf(out, 32, text);
  assert(!std::strcmp(text, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
  hmacSha256((const uint8_t*)"Jefe", 4, (const uint8_t*)"what do ya want for nothing?", 28, out);
  hexOf(out, 32, text);
  assert(!std::strcmp(text, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
  std::memset(key, 0xaa, 131);
  const char* msg = "Test Using Larger Than Block-Size Key - Hash Key First";
  hmacSha256(key, 131, (const uint8_t*)msg, std::strlen(msg), out);
  hexOf(out, 32, text);
  assert(!std::strcmp(text, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));

  // the same key and nonce as tools/test/pairing_test.swift: both ends agree on the proof
  uint8_t nonce[NONCE_LEN];
  nonceOf(10, nonce);
  for (int i = 0; i < 16; i++) key[i] = (uint8_t)(i + 1);
  hmacSha256(key, KEY_LEN, nonce, NONCE_LEN, out);
  hexOf(out, 32, text);
  assert(!std::strcmp(text, "c884faca880185aee07e98edbe51f1b9e6d44ddc10aab750802e1e397919bd28"));
}

static void stored() {
  Store s, r;
  char text[128];
  assert(format(s, text, sizeof text) == 0 && text[0] == 0);
  assert(parse("", r) && !r.hasKey && !r.hasSensor[0] && !r.hasSensor[1]);

  s.hasKey = true;
  for (size_t i = 0; i < KEY_LEN; i++) s.key[i] = (uint8_t)(0xA0 + i);
  s.hasSensor[SENSOR_AIR] = true;
  const uint8_t air[ADDR_LEN] = {1, 2, 3, 0xfd, 0xfe, 0xff};
  std::memcpy(s.sensor[SENSOR_AIR], air, ADDR_LEN);
  assert(format(s, text, sizeof text) > 0);
  assert(!std::strcmp(text, "key=a0a1a2a3a4a5a6a7a8a9aaabacadaeaf\nair=010203fdfeff\n"));
  assert(parse(text, r) && r.hasKey && !std::memcmp(r.key, s.key, KEY_LEN));
  assert(!r.hasSensor[SENSOR_IMU] && r.hasSensor[SENSOR_AIR] && !std::memcmp(r.sensor[SENSOR_AIR], air, ADDR_LEN));
  assert(parse("imu=0A0b0C0d0E0f\r\nother=1\n", r) && r.hasSensor[SENSOR_IMU] && r.sensor[SENSOR_IMU][5] == 0x0f && !r.hasKey);

  // a damaged file pairs nothing rather than something else
  assert(!parse("key=a0a1a2\n", r) && !r.hasKey);
  assert(!parse("key=a0a1a2a3a4a5a6a7a8a9aaabacadaeafff\n", r) && !r.hasKey);
  assert(!parse("imu=0a0b0c0d0e0g\n", r) && !r.hasSensor[SENSOR_IMU]);
  char small[20];
  assert(format(s, small, sizeof small) == 0);
}

static void phone() {
  const uint8_t key[KEY_LEN] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  uint8_t other[KEY_LEN];
  std::memcpy(other, key, KEY_LEN);
  other[15] ^= 1;
  Store saved;

  // before the card is read nothing is accepted, paired or not
  connect(1, 10);
  assert(!ready() && !phoneAllowed(1) && !(flags(1, 0) & FLAG_AUTHORIZED));
  openWindow(0);
  assert(!enroll(1, key, 0));
  load(Store());
  assert(ready());

  // unpaired: open, as it always was
  assert(phoneAllowed(1) && phoneAllowed(99));
  assert(flags(1, 70000) == FLAG_AUTHORIZED && !takeChange(saved));

  // enrolling takes the window
  assert(!windowOpen(70000) && !enroll(1, key, 70000) && phoneAllowed(1));
  openWindow(100000);
  assert(windowOpen(100000 + WINDOW_MS - 1) && (flags(1, 100000) & FLAG_WINDOW));
  assert(!windowOpen(100000 + WINDOW_MS) && !enroll(1, key, 100000 + WINDOW_MS));
  openWindow(0xFFFFFF00u);   // across the millis() wrap
  assert(windowOpen(100) && !windowOpen(0xFFFFFF00u + WINDOW_MS));
  openWindow(200000);
  uint8_t shortKey[KEY_LEN] = {OP_ENROLL};
  assert(!write(1, shortKey, KEY_LEN, 200000) && !write(1, shortKey, 0, 200000) && !enroll(7, key, 200000));
  assert(enroll(1, key, 200000));
  assert(flags(1, 200000) == (FLAG_PAIRED | FLAG_WINDOW | FLAG_AUTHORIZED));
  assert(!std::strcmp(takeNotice(), "PHONE PAIRED") && !takeNotice());
  assert(takeChange(saved) && saved.hasKey && !std::memcmp(saved.key, key, KEY_LEN) && !takeChange(saved));

  // paired: a new connection has to prove the key, with its own nonce
  connect(2, 50);
  assert(phoneAllowed(1) && !phoneAllowed(2) && !phoneAllowed(99));
  assert(flags(2, 300000) == FLAG_PAIRED);
  assert(!prove(2, other, 300000) && !phoneAllowed(2));
  uint8_t replay[1 + PROOF_LEN] = {OP_PROVE}, n1[NONCE_LEN];
  nonceOf(10, n1);
  hmacSha256(key, KEY_LEN, n1, NONCE_LEN, replay + 1);   // the proof for connection 1's nonce
  assert(!write(2, replay, sizeof replay, 300000) && !write(2, replay, sizeof replay - 1, 300000));
  assert(!enroll(2, other, 300000));   // no window
  assert(prove(2, key, 300000) && phoneAllowed(2) && (flags(2, 300000) & FLAG_AUTHORIZED));

  // the authorization ends with the connection
  onDisconnect(2);
  assert(!phoneAllowed(2));
  connect(2, 51);
  assert(!phoneAllowed(2));

  // another phone enrolls in a new window: the old key is out at once
  openWindow(400000);
  assert(enroll(2, other, 400000) && phoneAllowed(2) && !phoneAllowed(1));
  assert(!prove(1, key, 400000) && prove(1, other, 400000));
  assert(takeChange(saved) && !std::memcmp(saved.key, other, KEY_LEN));
  takeNotice();

  // after a restart the stored key still locks the link
  onDisconnect(1);
  onDisconnect(2);
  load(saved);
  connect(3, 90);
  assert(!phoneAllowed(3) && prove(3, other, 500000) && phoneAllowed(3));

  // forget: open again, and that is saved too
  forget();
  assert(phoneAllowed(3) && phoneAllowed(99) && flags(3, 500000) == FLAG_AUTHORIZED);
  assert(takeChange(saved) && !saved.hasKey);
  onDisconnect(3);

  // more connections than slots: the extra one is simply never authorized
  openWindow(600000);
  for (uint16_t c = 10; c < 15; c++) connect(c, (uint8_t)c);
  assert(enroll(10, key, 600000) && !enroll(14, key, 600000) && !phoneAllowed(14));
  for (uint16_t c = 10; c < 15; c++) onDisconnect(c);
  forget();
  takeChange(saved);
  takeNotice();
}

static void sensors() {
  const uint8_t a[ADDR_LEN] = {1, 1, 1, 1, 1, 1}, b[ADDR_LEN] = {2, 2, 2, 2, 2, 2}, c[ADDR_LEN] = {3, 3, 3, 3, 3, 3};
  Store saved;
  load(Store());
  const uint32_t t = 1000000;

  // nothing pinned: any sensor, as before
  assert(sensorAllowed(SENSOR_IMU, a, false, t) && sensorAllowed(SENSOR_IMU, b, false, t) && !takeChange(saved));

  // the window pins the first of each kind, each on its own
  openWindow(t);
  assert(sensorAllowed(SENSOR_IMU, a, false, t + 1));
  assert(!std::strcmp(takeNotice(), "TILT SENSOR PAIRED"));
  assert(sensorAllowed(SENSOR_AIR, c, false, t + 2));
  assert(!std::strcmp(takeNotice(), "AIR SENSOR PAIRED"));
  assert(takeChange(saved) && saved.hasSensor[SENSOR_IMU] && !std::memcmp(saved.sensor[SENSOR_IMU], a, ADDR_LEN));
  assert(saved.hasSensor[SENSOR_AIR] && !std::memcmp(saved.sensor[SENSOR_AIR], c, ADDR_LEN));
  assert(flags(1, t + 2) == (FLAG_AUTHORIZED | FLAG_WINDOW | FLAG_IMU | FLAG_AIR));

  // while the pinned one streams, a newcomer can't take its place even in the window
  assert(!sensorAllowed(SENSOR_IMU, b, true, t + 3) && sensorAllowed(SENSOR_IMU, a, false, t + 3));
  assert(!takeChange(saved) && !takeNotice());

  // window over: only the pinned addresses
  const uint32_t later = t + WINDOW_MS;
  assert(sensorAllowed(SENSOR_IMU, a, false, later) && !sensorAllowed(SENSOR_IMU, b, false, later));
  assert(!sensorAllowed(SENSOR_IMU, c, false, later) && sensorAllowed(SENSOR_AIR, c, false, later));
  assert(!sensorAllowed(SENSOR_AIR, a, false, later));

  // a replaced board: pair again with the old one gone
  openWindow(later);
  assert(sensorAllowed(SENSOR_IMU, b, false, later + 1) && !sensorAllowed(SENSOR_IMU, a, true, later + 2));
  assert(takeChange(saved) && !std::memcmp(saved.sensor[SENSOR_IMU], b, ADDR_LEN));
  takeNotice();

  // restart, then forget
  load(saved);
  assert(sensorAllowed(SENSOR_IMU, b, false, 5) && !sensorAllowed(SENSOR_IMU, a, false, later + WINDOW_MS + 5));
  forget();
  assert(sensorAllowed(SENSOR_IMU, a, false, later + WINDOW_MS + 5));
  assert(takeChange(saved) && !saved.hasSensor[SENSOR_IMU] && !saved.hasSensor[SENSOR_AIR]);
}

int main() {
  hmacVectors();
  stored();
  phone();
  sensors();
  std::puts("pairing tests passed");
}
