// Random input for everything that takes bytes from outside: the phone's settings and pairing
// writes, the firmware update, the SD card file requests, the sensors' packets, the car's CAN frames and the ELM
// adapter's text, the EcoFlow frames, and what is read back from the SD card. Nothing may read
// or write out of bounds (the sanitizers of tools/test/run.sh stop the run), and what each
// parser promises has to hold for any input.
//
// Inputs are made from valid examples by a fixed random sequence, so every run is the same and
// a failure can be repeated: it prints the target and the input, and
//   .pio/test/fuzz_test <target> <hex bytes>
// runs that one input again. TRAILDASH_FUZZ_ITERATIONS sets the inputs per target (default 20000).
//
// With a compiler that has libFuzzer (not Apple's), the same targets run under it:
//   clang++ -std=c++17 -g -fsanitize=fuzzer,address,undefined -DTRAILDASH_LIBFUZZER \
//     -Itools/test/host -Isrc -Ishared src/settings.cpp src/pairing.cpp src/obd_proto.cpp \
//     src/ota.cpp src/files.cpp src/remote.cpp src/air.cpp tools/test/fuzz_test.cpp -o fuzz && ./fuzz
// (add -DTRAILDASH_SD_MOUNT='"."' and run it in an empty folder: the file requests use the folder)
// (its first input byte picks the target).
#include <Arduino.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <unistd.h>
#include "air.h"
#include "ecoflow_proto.h"
#include "files.h"
#include "obd_proto.h"
#include "ota.h"
#include "pairing.h"
#include "remote.h"
#include "settings.h"
#include "sha256.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/common_interface_defs.h>
#define TRAILDASH_ASAN 1
#endif
#endif

using Bytes = std::vector<uint8_t>;

// ------------------------------------------------------------------ what is running now
static const char* currentTarget = "";
static const uint8_t* currentInput = nullptr;
static size_t currentLen = 0;

static void printInput() {
  fprintf(stderr, "\nfuzz_test: failed in target '%s' with %zu bytes. To repeat:\n  .pio/test/fuzz_test %s ", currentTarget,
          currentLen, currentTarget);
  for (size_t i = 0; i < currentLen; i++) fprintf(stderr, "%02x", currentInput[i]);
  fprintf(stderr, "%s\n", currentLen ? "" : "\"\"");
}

#define CHECK(cond) \
  do { if (!(cond)) { fprintf(stderr, "fuzz_test: %s:%d: %s does not hold\n", __FILE__, __LINE__, #cond); printInput(); abort(); } } while (0)

// Counts the inputs a parser took as valid. The examples of every target must get there:
// starting from text that is refused at the first byte would test very little.
static long accepted = 0;

// ------------------------------------------------------------------ targets
// The phone's settings write, config.txt, serial "C...": any text.
static void settingsText(const uint8_t* d, size_t n) {
  cfg = Settings{};
  const std::string text((const char*)d, n);   // cut at a NUL, like every caller's buffer
  double odo = 0;
  const bool phone = settings::updateFromPhone(text.c_str(), odo);
  CHECK(phone ? odo < 10000000 : odo < 0);
  if (phone) accepted++;
  settings::update(text.c_str());
  settings::needsRestart(text.c_str());
  settings::apply(text.c_str());

  // whatever came in, the settings stay within what the rest of the firmware relies on
  CHECK(cfg.rollWarnDeg >= 1 && cfg.rollDangerDeg >= cfg.rollWarnDeg + 1);
  CHECK(cfg.pitchWarnDeg >= 1 && cfg.pitchDangerDeg >= cfg.pitchWarnDeg + 1);
  CHECK(cfg.backlight >= 5 && cfg.backlight <= 100);
  CHECK(cfg.logIntervalS >= 0.2f && cfg.logIntervalS <= 60);
  CHECK(cfg.speedCorrPct >= -20 && cfg.speedCorrPct <= 20);
  CHECK(cfg.airLowPsi >= 0 && cfg.airHighPsi >= cfg.airLowPsi + 1);
  CHECK((cfg.remoteForward[0] == '+' || cfg.remoteForward[0] == '-') && strchr("xyz", cfg.remoteForward[1]) &&
        cfg.remoteForward[1] && !cfg.remoteForward[2]);
  CHECK(memchr(cfg.obdName, 0, sizeof cfg.obdName) && memchr(cfg.ecoflowUser, 0, sizeof cfg.ecoflowUser));
  for (int i = 0; i < 2; i++)
    CHECK(pressure::validZero(cfg.airZeroMv[i]) && pressure::validGain(cfg.airGain[i]));

  // config.txt fits its buffer (storage.cpp: 3072), and reading it back changes no switch or text
  static char file[3072];
  CHECK(settings::format(file, sizeof file) < sizeof file);
  const Settings before = cfg;
  cfg = Settings{};
  settings::apply(file);
  CHECK(cfg.buzzer == before.buzzer && cfg.log == before.log && cfg.canListen == before.canListen &&
        cfg.canLog == before.canLog && cfg.imuLog == before.imuLog && cfg.obdElm == before.obdElm &&
        cfg.obdProbe == before.obdProbe && cfg.fuel == before.fuel && cfg.backlight == before.backlight &&
        cfg.airRatiometric == before.airRatiometric);
  CHECK(!strcmp(cfg.remoteForward, before.remoteForward) && !strcmp(cfg.obdName, before.obdName) &&
        !strcmp(cfg.ecoflowUser, before.ecoflowUser));

  // what the phone is shown fits its characteristic (ble.h CFG_MAX_LEN, less the status lines
  // before it), and the phone can write it back as it is
  char compact[384];
  const size_t k = settings::formatCompact(compact, sizeof compact);
  CHECK(k == strlen(compact) && k < 250);
  CHECK(settings::updateFromPhone(compact, odo) && odo < 0);
}

// The stored pairing (SD card), read back.
static void pairingStore(const uint8_t* d, size_t n) {
  const std::string text((const char*)d, n);
  pairing::Store s;
  if (!pairing::parse(text.c_str(), s)) {
    CHECK(!s.hasKey && !s.hasSensor[0] && !s.hasSensor[1]);   // left empty
    return;
  }
  accepted++;
  char out[128];   // main.cpp's buffer
  const size_t k = pairing::format(s, out, sizeof out);
  CHECK(k < sizeof out && k == strlen(out));
  pairing::Store again;
  CHECK(pairing::parse(out, again));
  CHECK(again.hasKey == s.hasKey && (!s.hasKey || !memcmp(again.key, s.key, sizeof s.key)));
  for (int i = 0; i < pairing::SENSOR_COUNT; i++)
    CHECK(again.hasSensor[i] == s.hasSensor[i] && (!s.hasSensor[i] || !memcmp(again.sensor[i], s.sensor[i], pairing::ADDR_LEN)));
}

// A paired device, no pairing window: whatever a stranger writes, it is never let in. (A
// write that happens to be the right proof would be: 2^-256.)
static void pairingStranger(const uint8_t* d, size_t n) {
  pairing::Store s;
  s.hasKey = true;
  for (size_t i = 0; i < sizeof s.key; i++) s.key[i] = (uint8_t)(0xA5 ^ i);
  s.hasSensor[pairing::SENSOR_IMU] = true;
  memset(s.sensor[pairing::SENSOR_IMU], 0x11, pairing::ADDR_LEN);
  pairing::load(s);
  uint8_t nonce[pairing::NONCE_LEN];
  for (size_t i = 0; i < sizeof nonce; i++) nonce[i] = (uint8_t)(i * 7 + 1);
  const uint16_t conn = 3;
  pairing::onConnect(conn, nonce);
  accepted++;   // (nothing to accept here: every input is a stranger's)
  CHECK(!pairing::phoneAllowed(conn));
  CHECK(!pairing::write(conn, d, n, testMs));
  CHECK(!pairing::phoneAllowed(conn));
  uint8_t st[pairing::STATUS_LEN];
  CHECK(pairing::status(conn, testMs, st) == pairing::STATUS_LEN);
  CHECK((st[1] & pairing::FLAG_PAIRED) && !(st[1] & pairing::FLAG_AUTHORIZED));
  // sensor data from another address than the remembered one is refused
  uint8_t addr[pairing::ADDR_LEN] = {};
  memcpy(addr, d, n < sizeof addr ? n : sizeof addr);
  if (memcmp(addr, s.sensor[pairing::SENSOR_IMU], sizeof addr))
    CHECK(!pairing::sensorAllowed(pairing::SENSOR_IMU, addr, false, testMs));
  pairing::Store changed;
  CHECK(!pairing::takeChange(changed));   // nothing a stranger did is written to the card
  pairing::onDisconnect(conn);
}

// The pairing characteristic with the window open or shut: a script of writes.
static void pairingLink(const uint8_t* d, size_t n) {
  pairing::load(pairing::Store{});
  if (n && (d[0] & 1)) pairing::openWindow(testMs);
  uint8_t nonce[pairing::NONCE_LEN] = {};
  memcpy(nonce, d, n < sizeof nonce ? n : sizeof nonce);
  const uint16_t conn = (uint16_t)(n > 1 ? d[1] : 0);
  pairing::onConnect(conn, nonce);
  if (pairing::write(conn, d, n, testMs)) accepted++;
  uint8_t st[pairing::STATUS_LEN];
  pairing::status(conn, testMs, st);
  pairing::phoneAllowed(conn);
  uint8_t addr[pairing::ADDR_LEN] = {};
  memcpy(addr, d, n < sizeof addr ? n : sizeof addr);
  pairing::sensorAllowed(pairing::SENSOR_AIR, addr, n > 2 && (d[2] & 1), testMs);
  pairing::Store changed;
  if (pairing::takeChange(changed)) {
    char out[128];
    CHECK(pairing::format(changed, out, sizeof out) < sizeof out);
  }
  pairing::takeNotice();
  pairing::onDisconnect(conn);
  pairing::forget();
  pairing::takeChange(changed);
  pairing::takeNotice();
}

// A copy with nothing behind it: reading past the end is caught by the sanitizer.
struct Exact {
  uint8_t* p;
  Exact(const uint8_t* d, size_t n) : p(new uint8_t[n]) { if (n && d) memcpy(p, d, n); else if (n) memset(p, 0, n); }
  ~Exact() { delete[] p; }
};

// The car's CAN frames as replies to a request, and every decoder of a reply.
static void obdFrames(const uint8_t* d, size_t n) {
  const uint8_t req[2] = {(uint8_t)(n > 0 ? d[0] : 1), (uint8_t)(n > 1 ? d[1] : 0)};
  const int reqLen = n > 2 && (d[2] & 1) ? 1 : 2;
  const uint32_t ecu = n > 2 && (d[2] & 2) ? 0x7E8 : 0;
  const int cap = n > 3 ? 1 + d[3] % 64 : 64;
  Exact out(nullptr, cap);
  uint32_t now = 1000;
  obdproto::Reply reply(req, reqLen, ecu, out.p, cap, now, 150);
  // then frames of 10 bytes: ID and length, flags, 8 data bytes
  for (size_t i = 4; i + 10 <= n; i += 10) {
    const uint8_t h = d[i], flags = d[i + 1];
    const uint32_t id = (flags & 4) ? 0x700u + h : 0x7E8u + (h & 7);
    const Exact frame(d + i + 2, 8);
    // the controller reports lengths up to 15 for 8 data bytes
    const auto r = reply.feed(now, id, frame.p, (h >> 3) & 15, flags & 1, flags & 2);
    CHECK(reply.length() >= 0 && reply.length() <= cap);
    CHECK(reply.remaining(now) <= obdproto::REQUEST_MAX_MS);
    now += h & 3;
    if (r == obdproto::Reply::DONE) accepted++;
    if (r == obdproto::Reply::DONE || r == obdproto::Reply::FAILED) break;
  }

  const Exact b(d, n);
  const int len = (int)n;
  float v;
  for (const uint8_t pid : {0x0D, 0x0C, 0x05, 0x0F, 0x04, 0x11, 0x10, 0x42, 0x00, 0xFF}) obdproto::decodePid(pid, b.p, len, v);
  for (const uint8_t mode : {0x03, 0x07}) {
    for (const bool can : {true, false}) {
      uint16_t codes[6];
      const int count = obdproto::dtcs(mode, b.p, len, can, codes, 6);
      CHECK(count >= -1);
    }
  }
  bool mil;
  uint8_t count;
  obdproto::milStatus(b.p, len, mil, count);
  obdproto::cleared(b.p, len);
  namespace ty = obdproto::toyota;
  ty::gear(b.p, len);
  ty::switches(b.p, len);
  ty::brake(b.p, len);
  const char range = ty::range(b.p, len);
  CHECK(!range || strchr("RD432L", range));
  if (n >= 2) {
    const uint32_t id = (uint32_t)(d[0] | d[1] << 8) & 0x7FF;
    const int dlc = len - 2 > 8 ? 8 : len - 2;
    const Exact frame(d + 2, dlc);
    ty::broadcast(id, frame.p, dlc, v);
    char sel;
    uint8_t gear;
    if (ty::shifter(id, frame.p, dlc, sel, gear)) CHECK((!sel || strchr("NRD432L", sel)) && gear <= 9);
    char text[6];
    obdproto::dtcText((uint16_t)id, text);
    CHECK(strlen(text) == 5);
    uint8_t bitmap[12];
    memcpy(bitmap, b.p, n < 12 ? n : 12);
    if (n >= 12) obdproto::pidSupported(bitmap, d[1]);
  }
}

// The ELM327 adapter's text.
static void elmText(const uint8_t* d, size_t n) {
  if (n < 3) return;
  const uint8_t req[2] = {d[0], d[1]};
  const int cap = 1 + d[2] % 64;
  Exact out(nullptr, cap);
  const std::string text((const char*)d + 3, n - 3);
  const int len = obdproto::elmReply(text.c_str(), req, 1 + (d[2] >> 7), out.p, cap);
  CHECK(len >= 0 && len <= cap);
  if (len) accepted++;
}

// The Delta 2's frames and its advertisement.
static void ecoflowFrames(const uint8_t* d, size_t n) {
  {
    Exact buf(d, n);   // take() de-XORs the payload in place
    efproto::State st;
    for (size_t off = 0; off < n;) {
      efproto::Frame f;
      bool ok;
      const size_t k = efproto::take(buf.p + off, n - off, f, ok);
      CHECK(k <= n - off);
      if (!k) break;
      if (ok && efproto::apply(f, st, 1000) != efproto::NONE) accepted++;
      off += k;
    }
  }
  const Exact buf(d, n);
  for (size_t off = 0; off < n;) {
    uint8_t type;
    const uint8_t* payload;
    uint16_t len;
    bool ok;
    const size_t k = efproto::takeEnc(buf.p + off, n - off, type, payload, len, ok);
    CHECK(k <= n - off);
    if (!k) break;
    if (ok) CHECK(payload >= buf.p + off && payload + len <= buf.p + off + k);
    off += k;
  }
  const efproto::Advert a = efproto::parseAdvert(buf.p, n);
  CHECK(strlen(a.sn) <= 16 && a.soc <= 100);
}

// The firmware update: a script of steps, each an op byte, a length byte and that many bytes.
static void otaScript(const uint8_t* d, size_t n) {
  uint32_t now = 1000;
  for (size_t i = 0; i + 2 <= n;) {
    const uint8_t op = d[i];
    size_t len = d[i + 1];
    i += 2;
    if (len > n - i) len = n - i;
    const Exact p(d + i, len);
    i += len;
    switch (op % 6) {
      case 0: ota::control(1, true, true, p.p, len, now); break;
      case 1: ota::data(1, p.p, len, now); break;
      case 2:
        if (ota::poll(now, op & 0x80) == ota::STEP_SAVE) {
          size_t size;
          const uint8_t* sha;
          const uint8_t* image = ota::image(size, sha);
          CHECK(image && size && size <= ota::MAX_SIZE && image[0] == 0xE9);
          ota::saved(false);   // "the card write failed": a staged update ends only with a restart
          accepted++;
        }
        break;
      case 3: ota::onDisconnect(op & 0x40 ? 1 : 2); break;
      case 4: ota::control(2, op & 0x40, op & 0x80, p.p, len, now); break;   // another phone, maybe unpaired
      default: now += (uint32_t)len * 200; break;
    }
    uint8_t status[ota::STATUS_LEN];
    CHECK(ota::status(status) == ota::STATUS_LEN && status[0] == ota::VERSION && status[1] <= ota::FAILED);
    const int pct = ota::percent();
    CHECK(pct >= -1 && pct <= 100);
  }
  // leave nothing behind for the next input
  const uint8_t abort = ota::OP_ABORT;
  ota::control(1, true, true, &abort, 1, now);
  ota::onDisconnect(1);
  ota::onDisconnect(2);
  while (ota::poll(now, false) == ota::STEP_SAVE) ota::saved(false);
  ota::control(1, true, true, &abort, 1, now);
}

// The remote IMU's and the air pressure board's packets, and the app's calibration commands.
static void sensorPackets(const uint8_t* d, size_t n) {
  static const bool ready = remote::begin();
  CHECK(ready);
  const Exact p(d, n);
  remote::onPacket(p.p, n, 1);
  ImuSample batch[16];
  const remote::Batch got = remote::take(batch, 16);
  CHECK(got.count >= 0 && got.count <= 16);
  if (got.count) accepted++;
  testMs += 40;

  air::onPacket(p.p, n, 2);
  if (air::latest().live) accepted++;
  const std::string text((const char*)d, n < 31 ? n : 31);   // ble.cpp passes at most 31 characters
  air::phoneCommand(text.c_str());
  char out[384];
  const size_t k = air::formatStatus(out, sizeof out);
  CHECK(k < sizeof out);
  air::takeNotice();
}

// ------------------------------------------------------------------ examples to start from
static Bytes str(const char* s) { return Bytes(s, s + strlen(s)); }
static Bytes hex(const char* s) {
  Bytes b;
  for (; s[0] && s[1]; s += 2) {
    while (*s == ' ') s++;
    if (!s[0] || !s[1]) break;
    const char byte[3] = {s[0], s[1], 0};
    b.push_back((uint8_t)strtoul(byte, nullptr, 16));
  }
  return b;
}

// A heartbeat of the power module (efproto::apply: src 2, command 20 02), as the unit frames it.
static Bytes ecoflowExample() {
  uint8_t payload[40] = {};
  for (size_t i = 0; i < sizeof payload; i++) payload[i] = (uint8_t)(i * 3);
  uint8_t frame[efproto::HDR + sizeof payload + 2];
  const size_t n = efproto::buildPacket(frame, 0x02, 0x21, 0x20, 0x02, payload, sizeof payload);
  return Bytes(frame, frame + n);
}
static Bytes ecoflowEncExample() {
  const Bytes inner = ecoflowExample();
  Bytes out(inner.size() + 8);
  out.resize(efproto::buildEnc(out.data(), 1, inner.data(), (uint16_t)inner.size()));
  return out;
}

static Bytes otaExample() {
  Bytes image(1024, 0x5A);   // the smallest size taken
  image[0] = 0xE9;
  Sha256 sha;
  sha.add(image.data(), image.size());
  uint8_t sum[32];
  sha.finish(sum);
  Bytes s = {0, 37, ota::OP_BEGIN, 0x00, 0x04, 0, 0};
  s.insert(s.end(), sum, sum + 32);
  for (size_t off = 0; off < image.size();) {   // data packets: offset, then up to 200 bytes
    const size_t len = image.size() - off < 200 ? image.size() - off : 200;
    s.insert(s.end(), {1, (uint8_t)(4 + len), (uint8_t)off, (uint8_t)(off >> 8), 0, 0});
    s.insert(s.end(), image.begin() + off, image.begin() + off + len);
    off += len;
  }
  s.insert(s.end(), {0, 1, ota::OP_FINISH, 2, 0});
  return s;
}

struct Target {
  const char* name;
  void (*run)(const uint8_t*, size_t);
  std::vector<Bytes> examples;
};
// The SD card files over BLE: a script like the update's. The card is the folder the test
// runs in (main moves to an empty one).
struct FuzzLink : files::Link {
  size_t room = 200;
  uint32_t sizeSeen = 0;
  size_t packet(uint16_t) override { return room; }
  bool send(uint16_t, const uint8_t* p, size_t n) override {
    CHECK(n > files::DATA_HDR && n <= room && n <= files::MAX_PACKET);
    const uint32_t off = (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
    CHECK(off + (n - files::DATA_HDR) <= sizeSeen);
    return room % 3 != 0;
  }
  bool inUse(const char*) override { return false; }
  uint64_t freeBytes() override { return 1u << 20; }
};

static void filesScript(const uint8_t* d, size_t n) {
  static FuzzLink link;
  uint32_t now = 1000;
  for (size_t i = 0; i + 2 <= n;) {
    const uint8_t op = d[i];
    size_t len = d[i + 1];
    i += 2;
    if (len > n - i) len = n - i;
    const Exact p(d + i, len);
    i += len;
    uint8_t s[files::STATUS_LEN];
    files::status(s);
    link.sizeSeen = (uint32_t)s[8] | s[9] << 8 | s[10] << 16 | (uint32_t)s[11] << 24;
    switch (op % 6) {
      case 0: files::control(1, true, true, p.p, len, now); break;
      case 1: files::data(1, p.p, len, now); break;
      case 2:
        link.room = op & 0x80 ? (size_t)(op & 0x7F) * 5 : 200;
        files::poll(now, link);
        files::status(s);
        if (s[1] == files::DONE) accepted++;
        break;
      case 3: files::onDisconnect(op & 0x40 ? 1 : 2); break;
      case 4: files::control(2, op & 0x40, op & 0x80, p.p, len, now); break;   // another phone, maybe unpaired
      default: now += (uint32_t)len * 200; break;
    }
    files::status(s);
    CHECK(s[0] == files::VERSION && s[1] <= files::FAILED && s[2] <= files::ERR_LINK);
    const uint32_t off = (uint32_t)s[4] | s[5] << 8 | s[6] << 16 | (uint32_t)s[7] << 24;
    const uint32_t size = (uint32_t)s[8] | s[9] << 8 | s[10] << 16 | (uint32_t)s[11] << 24;
    if (s[1] == files::SENDING || s[1] == files::RECEIVING) CHECK(off <= size);
  }
  // leave nothing under way for the next input
  const uint8_t abort = files::OP_ABORT;
  files::control(1, true, true, &abort, 1, now);
  files::onDisconnect(1);
  files::onDisconnect(2);
  files::poll(now, link);
}

static Bytes filesExample() {
  // make a folder, upload 3 bytes into it, list it, read the file back, delete the folder
  Bytes b = {0, 4, files::OP_MKDIR, 'd', 'i', 'r', 2, 0};
  const Bytes write = {files::OP_WRITE, 3, 0, 0, 0, 'd', 'i', 'r', '/', 'f'};
  b.push_back(0); b.push_back((uint8_t)write.size()); b.insert(b.end(), write.begin(), write.end());
  const Bytes more = {2, 0, 1, 7, 0, 0, 0, 0, 'a', 'b', 'c', 2, 0, 2, 0,
                      0, 4, files::OP_LIST, 'd', 'i', 'r', 2, 0, 2, 0,
                      0, 10, files::OP_READ, 0, 0, 0, 0, 'd', 'i', 'r', '/', 'f', 2, 0, 2, 0,
                      0, 4, files::OP_DELETE_ALL, 'd', 'i', 'r', 2, 0, 2, 0};
  b.insert(b.end(), more.begin(), more.end());
  return b;
}


static std::vector<Target> targets() {
  return {
    {"settings", settingsText, {
      str("backlight=60\nodo=1234.5\n"), str("roll_warn = 20 # amber\r\nroll_danger=30\npitch_warn=25\npitch_danger=35\n"),
      str("remote_forward=-y\nobd_name=VLink\nfuel=petrol\nspeed_correction=-3.24\nlog_interval=0.5\n"),
      str("can_listen=0\ncan_log=1\nimu_log=1\nobd_elm=true\nobd_probe=false\necoflow_user=1234567890123456789\n"),
      str("air_low=8\nair_high=30.5\nair_zero_left=321.5\nair_gain_right=1.05\nair_ratiometric=0\nredline=4500\nbuzzer=0\nlog=1\n")}},
    {"pairing-store", pairingStore, {
      str("key=000102030405060708090a0b0c0d0e0f\nimu=112233445566\nair=aabbccddeeff\n"), str("imu=112233445566\n"), str("")}},
    {"pairing-stranger", pairingStranger, {
      hex("01 000102030405060708090a0b0c0d0e0f"),
      hex("02 000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"), hex("111111111111")}},
    {"pairing-link", pairingLink, {
      hex("01 000102030405060708090a0b0c0d0e0f"),
      hex("02 000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f")}},
    {"obd-frames", obdFrames, {
      hex("010c023f 4000 04410c1af8000000"),                                   // rpm, one frame
      hex("21d9023f 4000 100861d900000004 4000 2100060000000000"),             // a Toyota block in two frames
      hex("0300033f 4000 0643020171030000"),                                   // two fault codes
      hex("010c023f 4000 037f0c7800000000 4000 04410c1af8000000"),             // "busy", then the answer
      hex("d003 0000 10 00 22 000000")}},                                      // the car's own speed frame
    {"elm", elmText, {
      str("\x01\x0c\x01" "410C1AF8\r\r"), str("\x21\xd9\x01" "006\r0:61D900000004\r"), str("\x01\x00\x01" "SEARCHING...\r4100BE3EB811\r"),
      str("\x03\x00\x80" "43020171030000\r"), str("\x01\x0c\x01" "NO DATA\r")}},
    {"ecoflow", ecoflowFrames, {
      ecoflowExample(), ecoflowEncExample(), hex("b5b5 0052333331 5a45423458453130303031 50 0000000038")}},
    {"ota", otaScript, {otaExample(), Bytes{0, 5, ota::OP_BEGIN, 0xFF, 0xFF, 0xFF, 0x7F}, Bytes{3, 0, 4, 1, ota::OP_ABORT}}},
    {"files", filesScript, {filesExample(), Bytes{0, 1, files::OP_LIST, 2, 0, 2, 0}}},
    {"sensor-packets", sensorPackets, {
      hex("01020a00a00f 000001000020 010002000300 000001000020 010002000300"), hex("020200008813 0d06 0d06"),
      str("zero=left"), str("gauge=right:30.5"), str("reset=left")}},
  };
}

// ------------------------------------------------------------------ driver
#ifdef TRAILDASH_LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  static const std::vector<Target> all = targets();
  if (!n) return 0;
  const Target& t = all[d[0] % all.size()];
  currentTarget = t.name; currentInput = d + 1; currentLen = n - 1;
  t.run(d + 1, n - 1);
  return 0;
}
#else
struct Rng {   // xorshift64*: the same sequence everywhere
  uint64_t s;
  uint32_t next() {
    s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
    return (uint32_t)((s * 0x2545F4914F6CDD1DULL) >> 32);
  }
  uint32_t below(uint32_t n) { return n ? next() % n : 0; }
};

static uint8_t interesting(Rng& r) {
  static const uint8_t list[] = {0, 1, 2, 7, 8, 0x10, 0x30, 0x7F, 0x80, 0xFE, 0xFF, '=', '\n', '\r', '#', ' ', ':', '-', '0', '9', 'e', '.'};
  return r.below(3) ? list[r.below(sizeof list)] : (uint8_t)r.next();
}

static Bytes make(Rng& r, const std::vector<Bytes>& examples) {
  Bytes b;
  if (examples.empty() || !r.below(5)) {   // nothing but noise
    b.resize(r.below(20) ? r.below(64) : r.below(600));
    for (auto& x : b) x = (uint8_t)r.next();
    return b;
  }
  b = examples[r.below((uint32_t)examples.size())];
  for (int k = 1 + (int)r.below(4); k > 0; k--) {
    const uint32_t at = r.below((uint32_t)b.size() + 1);
    switch (r.below(9)) {
      case 0: if (!b.empty()) b[at % b.size()] ^= (uint8_t)(1u << r.below(8)); break;
      case 1: if (!b.empty()) b[at % b.size()] = interesting(r); break;
      case 2: b.insert(b.begin() + at, interesting(r)); break;
      case 3: if (!b.empty()) { const uint32_t a = at % b.size(); b.erase(b.begin() + a, b.begin() + a + 1 + r.below((uint32_t)b.size() - a)); } break;
      case 4: b.resize(at); break;
      case 5: for (int i = (int)r.below(40); i > 0; i--) b.push_back(interesting(r)); break;
      case 6: { const Bytes& o = examples[r.below((uint32_t)examples.size())]; b.insert(b.begin() + at, o.begin(), o.end()); } break;
      case 7: if (!b.empty()) { const uint32_t a = at % b.size(); const Bytes part(b.begin() + a, b.end()); b.insert(b.end(), part.begin(), part.end()); } break;
      default: if (!b.empty()) { uint8_t& x = b[at % b.size()]; x = (uint8_t)(x + (r.below(2) ? 1 : -1)); } break;
    }
    if (b.size() > 4000) b.resize(4000);
  }
  return b;
}

static void runOne(const Target& t, const Bytes& in) {
  const Exact copy(in.data(), in.size());
  currentTarget = t.name; currentInput = copy.p; currentLen = in.size();
  t.run(copy.p, in.size());
  currentInput = nullptr; currentLen = 0;
}

int main(int argc, char** argv) {
#ifdef TRAILDASH_ASAN
  __sanitizer_set_death_callback(printInput);
#endif
  // the file requests' card: a folder of our own (built with TRAILDASH_SD_MOUNT ".")
  char card[] = "/tmp/traildash-fuzz-XXXXXX";
  if (!mkdtemp(card) || chdir(card) != 0) { perror("fuzz_test: scratch folder"); return 1; }
  struct Cleanup { const char* dir; ~Cleanup() { std::error_code e; std::filesystem::remove_all(dir, e); } } cleanup{card};
  const std::vector<Target> all = targets();
  if (argc >= 2) {   // one input again: fuzz_test <target> <hex>
    for (const Target& t : all) {
      if (strcmp(t.name, argv[1])) continue;
      runOne(t, hex(argc > 2 ? argv[2] : ""));
      printf("%s: input ran through\n", t.name);
      return 0;
    }
    fprintf(stderr, "no target '%s'\n", argv[1]);
    return 2;
  }
  const char* env = getenv("TRAILDASH_FUZZ_ITERATIONS");
  const long iterations = env ? atol(env) : 20000;
  uint64_t seed = 0x7261696C64617368ULL;
  for (const Target& t : all) {
    Rng r{seed += 0x9E3779B97F4A7C15ULL};
    accepted = 0;
    for (const Bytes& e : t.examples) runOne(t, e);
    if (!accepted) {
      fprintf(stderr, "fuzz_test: none of the examples of '%s' is valid input any more: update them\n", t.name);
      return 1;
    }
    for (long i = 0; i < iterations; i++) runOne(t, make(r, t.examples));
  }
  printf("random input tests passed (%zu targets, %ld inputs each)\n", all.size(), iterations);
}
#endif
