// OBD replies (src/obd_proto.cpp) and the log buffers (src/text_ring.h).
// The mode-01 frames follow the 2005 4Runner's answers (supported PIDs from its obd.txt); the
// Toyota block values are the ones recorded while moving its lever through P R N D 4 3 2 L
// (notes/toyota-selector-decode.md).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "obd_proto.h"
#include "text_ring.h"

using namespace obdproto;
using R = Reply;

struct Frame {
  uint8_t d[8] = {};
  int dlc = 8;
  Frame(std::initializer_list<int> bytes, int len = 8) : dlc(len) {
    int i = 0;
    for (int b : bytes) d[i++] = (uint8_t)b;
  }
};
static R::Result feed(R& r, uint32_t now, const Frame& f, uint32_t id = 0x7E8) { return r.feed(now, id, f.d, f.dlc); }
static bool near(float a, float b, float tol = 1e-3f) { return std::fabs(a - b) <= tol; }

static void singleFrames() {
  uint8_t out[8];
  const uint8_t speed[2] = {0x01, 0x0D};

  // 010D -> 03 41 0D 3C: 60 km/h
  R r(speed, 2, 0x7E8, out, sizeof out, 1000, 150);
  assert(r.remaining(1000) == 150 && r.remaining(1149) == 1 && r.remaining(1150) == 0);
  assert(feed(r, 1010, Frame({0x03, 0x41, 0x0D, 0x3C, 0x55, 0x55, 0x55, 0x55})) == R::DONE);
  assert(r.length() == 3 && r.from() == 0x7E8 && out[0] == 0x41 && out[1] == 0x0D && out[2] == 0x3C);
  float v;
  assert(decodePid(0x0D, out, r.length(), v) && v == 60);

  // not ours: another ECU, another PID, another service, extended or remote frames, a flow control
  R q(speed, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(q, 1, Frame({0x03, 0x41, 0x0D, 0x3C}), 0x7E9) == R::IGNORE);
  assert(feed(q, 1, Frame({0x03, 0x41, 0x0D, 0x3C}), 0x7E0) == R::IGNORE);
  assert(feed(q, 1, Frame({0x04, 0x41, 0x0C, 0x1A, 0xF8})) == R::IGNORE);
  assert(feed(q, 1, Frame({0x03, 0x61, 0x0D, 0x3C})) == R::IGNORE);
  assert(q.feed(1, 0x7E8, Frame({0x03, 0x41, 0x0D, 0x3C}).d, 8, true, false) == R::IGNORE);
  assert(q.feed(1, 0x7E8, Frame({0x03, 0x41, 0x0D, 0x3C}).d, 8, false, true) == R::IGNORE);
  assert(feed(q, 1, Frame({0x30, 0x00, 0x00})) == R::IGNORE);
  assert(feed(q, 1, Frame({0x21, 0x41, 0x0D, 0x3C})) == R::IGNORE);   // a consecutive frame out of nowhere

  // malformed: a length the frame can't hold, an empty reply, the PID missing
  assert(feed(q, 1, Frame({0x03, 0x41, 0x0D, 0x3C}, 3)) == R::IGNORE);
  assert(feed(q, 1, Frame({0x07, 0x41, 0x0D, 0x3C}, 4)) == R::IGNORE);
  assert(feed(q, 1, Frame({0x00, 0x41, 0x0D, 0x3C})) == R::IGNORE);
  assert(feed(q, 1, Frame({0x01, 0x41, 0x0D, 0x3C})) == R::IGNORE);
  assert(feed(q, 1, Frame({0x08, 0x41, 0x0D, 0x3C})) == R::IGNORE);
  assert(feed(q, 1, Frame({0x03, 0x41}, 1)) == R::IGNORE && feed(q, 1, Frame({0x03, 0x41}, 9)) == R::IGNORE);
  // a short frame that does hold its bytes is fine (unpadded ECUs)
  assert(feed(q, 1, Frame({0x03, 0x41, 0x0D, 0x3C}, 4)) == R::DONE && q.length() == 3);

  // any ECU while searching: the one that answers is reported
  const uint8_t pids[2] = {0x01, 0x00};
  R any(pids, 2, 0, out, sizeof out, 0, 150);
  assert(feed(any, 1, Frame({0x06, 0x41, 0x00, 0xBF, 0x9F, 0xE8, 0x93}), 0x7F0) == R::IGNORE);
  assert(feed(any, 1, Frame({0x06, 0x41, 0x00, 0xBF, 0x9F, 0xE8, 0x93}), 0x7EA) == R::DONE);
  assert(any.from() == 0x7EA && any.length() == 6);

  // a reply longer than the caller's buffer is cut, not overrun
  uint8_t small[4] = {0, 0, 0, 0xEE};
  R cut(pids, 2, 0x7E8, small, 3, 0, 150);
  assert(feed(cut, 1, Frame({0x06, 0x41, 0x00, 0xBF, 0x9F, 0xE8, 0x93})) == R::DONE);
  assert(cut.length() == 3 && small[2] == 0xBF && small[3] == 0xEE);

  // a request without a PID (mode 03): only the service is matched
  const uint8_t dtc[1] = {0x03};
  R codes(dtc, 1, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(codes, 1, Frame({0x02, 0x43, 0x00})) == R::DONE && codes.length() == 2);
}

static void refusalsAndDeadlines() {
  uint8_t out[8];
  const uint8_t block[2] = {0x21, 0xDA};

  // refused: "sub-function not supported"
  R r(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(r, 10, Frame({0x03, 0x7F, 0x21, 0x12})) == R::FAILED);
  // a refusal of another service, or one too short to name it, is not ours
  R o(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(o, 10, Frame({0x03, 0x7F, 0x01, 0x12})) == R::IGNORE);
  assert(feed(o, 10, Frame({0x02, 0x7F, 0x21, 0x78})) == R::IGNORE);
  assert(o.remaining(149) == 1 && o.remaining(150) == 0);   // ignored frames don't extend the wait

  // "response pending": more time, but not for ever
  R p(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(p, 100, Frame({0x03, 0x7F, 0x21, 0x78})) == R::WAIT);
  assert(p.remaining(100) == PENDING_MS && p.remaining(100 + PENDING_MS) == 0);
  assert(feed(p, 4000, Frame({0x03, 0x7F, 0x21, 0x78})) == R::WAIT);
  assert(feed(p, 8000, Frame({0x03, 0x7F, 0x21, 0x78})) == R::WAIT);
  assert(p.remaining(8000) == REQUEST_MAX_MS - 8000);   // the total limit is nearer than the new window
  assert(p.remaining(REQUEST_MAX_MS) == 0);
  assert(feed(p, 9000, Frame({0x03, 0x7F, 0x21, 0x78})) == R::FAILED);
  // ... and the answer after a pending one is taken
  R late(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(late, 100, Frame({0x03, 0x7F, 0x21, 0x78})) == R::WAIT);
  assert(feed(late, 2000, Frame({0x03, 0x61, 0xDA, 0x03})) == R::DONE && toyota::gear(out, late.length()) == 3);

  // the clock wrapping around during a request
  R w(block, 2, 0x7E8, out, sizeof out, 0xFFFFFFF0u, 150);
  assert(w.remaining(0xFFFFFFF0u) == 150 && w.remaining(0x10) == 118 && w.remaining(0x86) == 0);
}

// 21D9 answers in three frames (19 bytes): first frame, flow control, two consecutive frames.
static void longReplies() {
  uint8_t out[64];
  const uint8_t block[2] = {0x21, 0xD9};
  const Frame first({0x10, 0x13, 0x61, 0xD9, 0x5A, 0x3C, 0x00, 0x06});   // A B C D: lever in 4
  const Frame second({0x21, 1, 2, 3, 4, 5, 6, 7}), third({0x22, 8, 9, 10, 11, 12, 13, 0x55});

  R r(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(r, 20, first) == R::FLOW && r.from() == 0x7E8);
  assert(r.remaining(20) == 150);                         // a new window per frame
  assert(feed(r, 30, Frame({0x03, 0x41, 0x0D, 0x3C})) == R::IGNORE);   // a stray single frame meanwhile
  assert(feed(r, 30, second, 0x7E9) == R::IGNORE);        // another ECU's frame doesn't count
  assert(feed(r, 40, second) == R::WAIT && r.remaining(40) == 150);
  assert(feed(r, 60, third) == R::DONE && r.length() == 19);
  const uint8_t want[19] = {0x61, 0xD9, 0x5A, 0x3C, 0x00, 0x06, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
  assert(!std::memcmp(out, want, 19));
  assert(toyota::range(out, r.length()) == '4');

  // a lost frame fails at once instead of mixing two replies
  R lost(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(lost, 20, first) == R::FLOW && feed(lost, 40, third) == R::FAILED);
  // a repeated one too
  R twice(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(twice, 20, first) == R::FLOW && feed(twice, 30, second) == R::WAIT && feed(twice, 40, second) == R::FAILED);

  // the rest never comes: the wait ends
  R stall(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(stall, 20, first) == R::FLOW && feed(stall, 100, second) == R::WAIT);
  assert(stall.remaining(249) == 1 && stall.remaining(250) == 0);

  // a small buffer takes the beginning; the transfer still runs to its end
  uint8_t small[9];
  std::memset(small, 0xEE, sizeof small);
  R cut(block, 2, 0x7E8, small, 8, 0, 150);
  assert(feed(cut, 20, first) == R::FLOW && feed(cut, 30, second) == R::WAIT && feed(cut, 40, third) == R::DONE);
  assert(cut.length() == 8 && small[7] == 2 && small[8] == 0xEE && toyota::range(small, cut.length()) == '4');

  // first frames that are not ours or not sound
  R bad(block, 2, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(bad, 1, Frame({0x10, 0x13, 0x61, 0xDA, 0, 0, 0, 0})) == R::IGNORE);     // another block
  assert(feed(bad, 1, Frame({0x10, 0x13, 0x41, 0xD9, 0, 0, 0, 0})) == R::IGNORE);     // another service
  assert(feed(bad, 1, Frame({0x10, 0x06, 0x61, 0xD9, 0, 0, 0, 0})) == R::IGNORE);     // fits a single frame
  assert(feed(bad, 1, Frame({0x10, 0x13, 0x61, 0xD9, 0, 0, 0, 0}, 7)) == R::IGNORE);  // short frame
  assert(feed(bad, 1, first) == R::FLOW);

  // a 4095-byte announcement into a small buffer: counted, never written past the end
  uint8_t tiny[6];
  R big(block, 2, 0x7E8, tiny, 4, 0, 150);
  assert(feed(big, 1, Frame({0x1F, 0xFF, 0x61, 0xD9, 1, 2, 3, 4})) == R::FLOW);
  for (int i = 1; i < 585; i++) assert(feed(big, 1, Frame({0x20 | (i & 15), 9, 9, 9, 9, 9, 9, 9})) == R::WAIT);
  assert(feed(big, 1, Frame({0x20 | (585 & 15), 9, 9, 9, 9, 9, 9, 9})) == R::DONE && big.length() == 4 && tiny[3] == 2);
}

static void values() {
  float v;
  const uint8_t rpm[] = {0x41, 0x0C, 0x1A, 0xF8}, cold[] = {0x41, 0x05, 0x00}, warm[] = {0x41, 0x05, 0x7B};
  const uint8_t intake[] = {0x41, 0x0F, 0x3A}, load[] = {0x41, 0x04, 0xFF}, thr[] = {0x41, 0x11, 0x33};
  const uint8_t maf[] = {0x41, 0x10, 0x01, 0xF4}, volts[] = {0x41, 0x42, 0x36, 0xB0}, kmh[] = {0x41, 0x0D, 0xFF};
  assert(decodePid(0x0C, rpm, 4, v) && v == 1726);
  assert(decodePid(0x05, cold, 3, v) && v == -40 && decodePid(0x05, warm, 3, v) && v == 83);
  assert(decodePid(0x0F, intake, 3, v) && v == 18);
  assert(decodePid(0x04, load, 3, v) && v == 100 && decodePid(0x11, thr, 3, v) && near(v, 20));
  assert(decodePid(0x10, maf, 4, v) && near(v, 5.0f) && decodePid(0x42, volts, 4, v) && near(v, 14.0f));
  assert(decodePid(0x0D, kmh, 3, v) && v == 255);

  // too short for the value, the wrong PID or service, a PID that isn't read
  v = -1;
  assert(!decodePid(0x0C, rpm, 3, v) && !decodePid(0x10, maf, 3, v) && !decodePid(0x42, volts, 3, v));
  assert(!decodePid(0x0D, kmh, 2, v) && !decodePid(0x0D, rpm, 4, v) && !decodePid(0x0D, kmh, 0, v));
  const uint8_t block[] = {0x61, 0x0D, 0x10}, fuel[] = {0x41, 0x2F, 0x80};
  assert(!decodePid(0x0D, block, 3, v) && !decodePid(0x2F, fuel, 3, v) && v == -1);

  // the 4Runner's PID list: 0100 -> BF 9F E8 93, then 0120 -> 91 05 A0 1F (PIDs 21 .. 40)
  uint8_t bitmap[12] = {0xBF, 0x9F, 0xE8, 0x93, 0x91, 0x05, 0xA0, 0x1F};
  for (int p : {0x01, 0x03, 0x04, 0x05, 0x0C, 0x0D, 0x0F, 0x10, 0x11, 0x13, 0x15, 0x19, 0x1C, 0x1F, 0x20, 0x21, 0x24,
                0x28, 0x2E, 0x30, 0x31, 0x33, 0x3C, 0x3D, 0x3E, 0x3F, 0x40})
    assert(pidSupported(bitmap, (uint8_t)p));
  for (int p : {0x02, 0x0A, 0x0B, 0x14, 0x22, 0x23, 0x2F, 0x34, 0x42, 0x60, 0x61, 0xA4, 0xFF}) assert(!pidSupported(bitmap, (uint8_t)p));
  assert(pidSupported(bitmap, 0));   // "which PIDs" itself is always asked
}

// Frames from the 4Runner drive's can.txt (listen-only, 2026-12-20).
static void broadcasts() {
  using namespace toyota;
  float v = -1;
  const uint8_t speed68[] = {0x44}, parked[] = {0x00};
  assert(broadcast(0x3D0, speed68, 1, v) == BC_SPEED && v == 68);
  assert(broadcast(0x3D0, parked, 1, v) == BC_SPEED && v == 0);
  // 2C4 is rpm x 1.28: 905 raw = 707 rpm (PID 0C read 709-710 at that moment)
  const uint8_t rpm3018[] = {0x0B, 0xCA, 0x00, 0x17, 0x00, 0x80, 0x22, 0x71}, idle[] = {0x03, 0x89, 0x00, 0x12, 0x00, 0x80, 0x22, 0x0E};
  assert(broadcast(0x2C4, rpm3018, 8, v) == BC_RPM && std::fabs(v - 2357.8f) < 0.1f);
  assert(broadcast(0x2C4, idle, 8, v) == BC_RPM && std::fabs(v - 707.0f) < 0.1f);
  v = -1;
  assert(broadcast(0x2C4, idle, 1, v) == BC_NONE && v == -1);           // too short
  assert(broadcast(0x3D0, idle, 0, v) == BC_NONE && v == -1);
  assert(broadcast(0x2C1, rpm3018, 8, v) == BC_NONE && v == -1);        // another ID
  const uint8_t shaft[] = {0x08, 0x21, 0x08, 0x00, 0x20, 0x00, 0x00, 0x2B};   // gearbox input shaft, not the speed
  assert(broadcast(0x2D0, shaft, 8, v) == BC_NONE && v == -1);
  const uint8_t junk[] = {0xFF, 0xFF};
  assert(broadcast(0x2C4, junk, 2, v) == BC_NONE && v == -1);
  // 2D0 from the car, the lever held in each position
  struct { uint8_t f[8]; char sel; uint8_t gear; } sh[] = {
    {{0x07, 0x14, 0x08, 0x00, 0x20, 0x00, 0x00, 0x1D}, 'N', 1},   // P and N
    {{0x00, 0x00, 0x02, 0x00, 0x20, 0x00, 0x00, 0xFC}, 'R', 1},
    {{0x00, 0x00, 0x10, 0x00, 0x20, 0x00, 0x00, 0x0A}, 'D', 1},
    {{0x00, 0x00, 0x00, 0x08, 0x20, 0x00, 0x00, 0x02}, '4', 1},
    {{0x00, 0x00, 0x00, 0x04, 0x20, 0x00, 0x00, 0xFE}, '3', 1},
    {{0x00, 0x00, 0x00, 0x02, 0x20, 0x00, 0x00, 0xFC}, '2', 1},
    {{0x00, 0x00, 0x00, 0x01, 0x20, 0x00, 0x01, 0xFC}, 'L', 1},
    {{0x15, 0x9D, 0x10, 0x00, 0x22, 0x00, 0x00, 0x71}, 'D', 3},   // driving
    {{0x15, 0x9D, 0x90, 0x00, 0x24, 0x00, 0x00, 0x71}, 'D', 5},   // bit 80: around a shift
    {{0x00, 0x00, 0x88, 0x00, 0x20, 0x00, 0x00, 0x00}, 'N', 1},
    {{0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00}, 0, 1},     // between positions
    {{0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00}, 'D', 0},   // no gear
  };
  for (const auto& x : sh) {
    char sel = '?'; uint8_t gear = 9;
    assert(shifter(0x2D0, x.f, 8, sel, gear) && sel == x.sel && gear == x.gear);
  }
  char sel = '?'; uint8_t gear = 9;
  assert(!shifter(0x2C4, sh[0].f, 8, sel, gear) && !shifter(0x2D0, sh[0].f, 4, sel, gear) && sel == '?' && gear == 9);
}

static void toyotaBlocks() {
  using namespace toyota;
  const uint8_t g1[] = {0x61, 0xDA, 0x01}, g5[] = {0x61, 0xDA, 0x05, 0x99};
  assert(gear(g1, 3) == 1 && gear(g5, 4) == 5);
  assert(gear(g1, 2) == 0 && gear(g1, 0) == 0);
  const uint8_t notGear[] = {0x61, 0xE6, 0x05}, refused[] = {0x7F, 0x21, 0x12};
  assert(gear(notGear, 3) == 0 && gear(refused, 3) == 0);

  // 21E6 byte A: 0x10 = P or N, 0x04 = brake, 0x20 toggles by itself
  const uint8_t pn[] = {0x61, 0xE6, 0x10}, pnBrake[] = {0x61, 0xE6, 0x34}, drive[] = {0x61, 0xE6, 0x20};
  const uint8_t driveBrake[] = {0x61, 0xE6, 0x04};
  assert(switches(pn, 3) == SW_PARK_NEUTRAL && switches(pnBrake, 3) == SW_PARK_NEUTRAL);
  assert(switches(drive, 3) == SW_IN_RANGE && switches(driveBrake, 3) == SW_IN_RANGE);
  assert(switches(pn, 2) == SW_INVALID && switches(g1, 3) == SW_INVALID);
  assert(!brake(pn, 3) && brake(pnBrake, 3) && brake(driveBrake, 3) && !brake(drive, 3) && !brake(pnBrake, 2));

  // 21D9 bytes C, D as recorded for each lever position
  struct { uint8_t c, d; char want; } lever[] = {
      {0x04, 0x00, 'R'}, {0x00, 0x04, 'D'}, {0x00, 0x06, '4'}, {0x00, 0x01, '3'}, {0x02, 0x00, '2'}, {0x03, 0x00, 'L'},
      {0x00, 0x00, 0},   // P / N, or between two positions
  };
  for (const auto& l : lever) {
    const uint8_t b[] = {0x61, 0xD9, 0x5A, 0x3C, l.c, l.d, 0x11, 0x22};
    assert(range(b, sizeof b) == l.want);
    assert(range(b, 6) == l.want && range(b, 5) == 0);   // cut before byte D: nothing, not a guess
  }
  const uint8_t other[] = {0x61, 0xD3, 0, 0, 0x04, 0x00};
  assert(range(other, 6) == 0);
}

// ELM327 answers as text (spaces and headers off): the same payload as over CAN.
static void elmReplies() {
  uint8_t out[64];
  const uint8_t speed[2] = {0x01, 0x0D}, rpm[2] = {0x01, 0x0C}, range21[2] = {0x21, 0xD9};
  assert(elmReply("410D3C", speed, 2, out, sizeof out) == 3 && out[2] == 0x3C);
  assert(elmReply("SEARCHING...\n410D3C", speed, 2, out, sizeof out) == 3);   // first request after ATSP0
  assert(elmReply("41 0D 3C", speed, 2, out, sizeof out) == 3);               // spaces on
  assert(elmReply("410C1AF8\n410C1AF0", rpm, 2, out, sizeof out) == 4 && out[3] == 0xF8);   // two ECUs: the first
  assert(elmReply("410D3C", rpm, 2, out, sizeof out) == 0);       // another PID's answer
  assert(elmReply("NO DATA", speed, 2, out, sizeof out) == 0);
  assert(elmReply("7F0112", speed, 2, out, sizeof out) == 0);     // refused
  assert(elmReply("7F2178\n61D9", range21, 2, out, sizeof out) == 2);   // pending, then the answer
  assert(elmReply("BUS INIT: ...OK\n410D00", speed, 2, out, sizeof out) == 3);   // K-line
  assert(elmReply("410D3", speed, 2, out, sizeof out) == 0);      // half a byte
  assert(elmReply("", speed, 2, out, sizeof out) == 0);

  // long reply: length, then numbered frames (6 + 7 + 7 bytes, padding after the 15th)
  const char* d9 = "00F\n0:61D95A3C0004\n1:11223344556677\n2:88AAAAAAAAAAAA";
  assert(elmReply(d9, range21, 2, out, sizeof out) == 15);
  assert(out[4] == 0x00 && out[5] == 0x04 && out[13] == 0x88 && out[14] == 0xAA && toyota::range(out, 15) == 'D');
  assert(elmReply("00F\n0: 61 D9 5A 3C 00 04\n1: 11 22 33 44 55 66 77\n2: 88 AA", range21, 2, out, sizeof out) == 15);
  assert(elmReply(d9, range21, 2, out, 6) == 6 && toyota::range(out, 6) == 'D');   // cut off at cap
  assert(elmReply("00F\n0:61D95A3C0004\n2:88AAAAAAAAAAAA", range21, 2, out, sizeof out) == 0);   // frame 1 lost
  assert(elmReply("00F\n0:61D95A3C0004\n1:11223344556677", range21, 2, out, sizeof out) == 0);    // cut short
  assert(elmReply("00F\n0:61D35A3C0004\n1:11223344556677\n2:88", range21, 2, out, sizeof out) == 0);   // other block
}

// Fault codes: P0171 + P0300 stored on the engine ECU, read on CAN and through an adapter.
static void faultCodes() {
  uint8_t out[64];
  uint16_t code[4];
  char text[6];
  const uint8_t stored[1] = {0x03}, pending[1] = {0x07}, clear[1] = {0x04};

  // two codes fit one frame: 43, their number, the codes, padding
  R r(stored, 1, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(r, 10, Frame({0x06, 0x43, 0x02, 0x01, 0x71, 0x03, 0x00, 0x55})) == R::DONE && r.length() == 6);
  assert(dtcs(0x03, out, r.length(), true, code, 4) == 2 && code[0] == 0x0171 && code[1] == 0x0300);
  dtcText(code[0], text);
  assert(!std::strcmp(text, "P0171"));
  assert(dtcs(0x07, out, r.length(), true, code, 4) == -1);   // not the pending codes' reply

  // none: "43 00"; the pending request's own reply, not the stored one's
  R none(pending, 1, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(none, 5, Frame({0x02, 0x43, 0x00, 0x55, 0x55, 0x55, 0x55, 0x55})) == R::IGNORE);
  assert(feed(none, 10, Frame({0x02, 0x47, 0x00, 0x55, 0x55, 0x55, 0x55, 0x55})) == R::DONE);
  assert(dtcs(0x07, out, none.length(), true, code, 4) == 0);

  // five codes: a long reply (2 + 10 bytes); all are counted, the first four kept
  R l(stored, 1, 0x7E8, out, sizeof out, 0, 150);
  assert(feed(l, 10, Frame({0x10, 0x0C, 0x43, 0x05, 0x01, 0x71, 0x03, 0x00})) == R::FLOW);
  assert(feed(l, 20, Frame({0x21, 0x44, 0x20, 0x81, 0x23, 0xC1, 0x55, 0x55})) == R::DONE && l.length() == 12);
  assert(dtcs(0x03, out, l.length(), true, code, 4) == 5 && code[2] == 0x4420 && code[3] == 0x8123);
  assert(dtcs(0x03, out, 7, true, code, 4) == 2);   // cut off in the middle of the third code

  // the letters: P C B U
  dtcText(0x4420, text); assert(!std::strcmp(text, "C0420"));
  dtcText(0x8123, text); assert(!std::strcmp(text, "B0123"));
  dtcText(0xC155, text); assert(!std::strcmp(text, "U0155"));
  dtcText(0x3FFF, text); assert(!std::strcmp(text, "P3FFF"));

  // K-line / J1850: no count, three places a message
  const uint8_t old[7] = {0x43, 0x01, 0x71, 0x00, 0x00, 0x03, 0x00};
  assert(dtcs(0x03, old, 7, false, code, 4) == 2 && code[0] == 0x0171 && code[1] == 0x0300);
  assert(dtcs(0x03, old, 0, false, code, 4) == -1);

  // through an adapter: one line, or a long reply
  assert(elmReply("43020171 0300", stored, 1, out, sizeof out) == 6 && dtcs(0x03, out, 6, true, code, 4) == 2);
  assert(elmReply("00C\n0:430501710300\n1:44208123C15500", stored, 1, out, sizeof out) == 12);
  assert(dtcs(0x03, out, 12, true, code, 4) == 5);
  assert(elmReply("NO DATA", stored, 1, out, sizeof out) == 0);

  // warning lamp: 41 01 A, bit 7 = lamp, the rest = number of stored codes
  bool mil = false;
  uint8_t count = 0;
  const uint8_t on[6] = {0x41, 0x01, 0x82, 0x07, 0x65, 0x04}, off[6] = {0x41, 0x01, 0x00, 0x07, 0x65, 0x00};
  assert(milStatus(on, 6, mil, count) && mil && count == 2);
  assert(milStatus(off, 6, mil, count) && !mil && count == 0);
  assert(!milStatus(on, 2, mil, count) && !milStatus(old, 7, mil, count));

  // clearing: "44", refused with "7F 04 22" (conditions not correct)
  R c(clear, 1, 0x7E8, out, sizeof out, 0, 2000);
  assert(feed(c, 30, Frame({0x01, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55})) == R::DONE && cleared(out, c.length()));
  R no(clear, 1, 0x7E8, out, sizeof out, 0, 2000);
  assert(feed(no, 30, Frame({0x03, 0x7F, 0x04, 0x22, 0x55, 0x55, 0x55, 0x55})) == R::FAILED);
  R busy(clear, 1, 0x7E8, out, sizeof out, 0, 2000);   // "response pending", then done
  assert(feed(busy, 30, Frame({0x03, 0x7F, 0x04, 0x78, 0x55, 0x55, 0x55, 0x55})) == R::WAIT);
  assert(feed(busy, 900, Frame({0x01, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55})) == R::DONE);
  assert(elmReply("44", clear, 1, out, sizeof out) == 1 && cleared(out, 1));
  assert(elmReply("7F0422", clear, 1, out, sizeof out) == 0 && !cleared(out, 0));
}

static void rings() {
  char store[16], out[32];
  TextRing r;
  assert(!r.ready() && !r.push("x", 1) && r.dropped() == 1);   // no memory: dropped, counted
  r.init(store, sizeof store);
  assert(r.ready() && r.begin(sizeof out) == 0);

  assert(r.push("12.5 ", 5, "abc\n", 4) && r.pending() == 9);
  assert(!r.push("12345678", 8) && r.pending() == 9 && r.dropped() == 2);   // both parts or nothing
  size_t n = r.begin(4);   // a small reader takes part of it
  r.copy(out, n);
  r.end(n);
  assert(n == 4 && !std::memcmp(out, "12.5", 4) && r.pending() == 5);

  // wraps around the end of the storage
  assert(r.push("ABCDEFGH", 8, "IJK", 3) && r.pending() == 16 && !r.push("z", 1));
  n = r.begin(sizeof out);
  assert(n == 16);
  // a writer appends while the reader copies outside the lock: refused (full), the copy is intact
  assert(!r.push("!", 1));
  r.copy(out, n);
  r.end(n);
  assert(!std::memcmp(out, " abc\nABCDEFGHIJK", 16) && r.pending() == 0 && r.dropped() == 4);

  // ... and with room, what arrives during the copy stays for the next take
  assert(r.push("first\n", 6));
  n = r.begin(sizeof out);
  assert(r.push("second\n", 7));
  r.copy(out, n);
  r.end(n);
  assert(n == 6 && !std::memcmp(out, "first\n", 6) && r.pending() == 7);
  n = r.begin(sizeof out);
  r.copy(out, n);
  r.end(n);
  assert(n == 7 && !std::memcmp(out, "second\n", 7));

  // many laps
  for (int i = 0; i < 1000; i++) {
    char line[8];
    const int len = std::snprintf(line, sizeof line, "%d\n", i);
    assert(r.push(line, (size_t)len));
    n = r.begin(sizeof out);
    r.copy(out, n);
    r.end(n);
    assert(n == (size_t)len && !std::memcmp(out, line, n));
  }
}

// Nothing is sent while listening; the diagnostics that transmit exist in the bench build only.
static void canPolicy() {
  using obdproto::canPlan;
  for (int i = 0; i < 16; i++) {
    const bool listen = i & 1, log = i & 2, probe = i & 4, bench = i & 8;
    const obdproto::CanPlan p = canPlan(listen, log, probe, bench);
    assert(p.transmit == !listen);
    if (listen) assert(!p.probe && !p.selfTest);
    if (!bench) assert(!p.probe && !p.selfTest);
    if (p.rawLog) assert(log && !p.transmit);
  }
  static_assert(!canPlan(true, false, false, false).rawLog, "listening alone writes no can.txt");
  static_assert(canPlan(true, true, true, true).rawLog, "the raw log is its own switch");
  static_assert(!canPlan(false, true, false, false).rawLog, "no raw log while polling");
  static_assert(canPlan(false, false, true, true).probe && canPlan(false, false, false, true).selfTest, "bench");
}

int main() {
  canPolicy();
  singleFrames();
  refusalsAndDeadlines();
  longReplies();
  values();
  toyotaBlocks();
  broadcasts();
  elmReplies();
  faultCodes();
  rings();
  std::puts("OBD tests passed");
}
