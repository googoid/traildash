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

int main() {
  singleFrames();
  refusalsAndDeadlines();
  longReplies();
  values();
  toyotaBlocks();
  rings();
  std::puts("OBD tests passed");
}
