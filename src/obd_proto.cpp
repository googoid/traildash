#include "obd_proto.h"
#include <string.h>

namespace obdproto {

Reply::Reply(const uint8_t* req, int n, uint32_t ecu, uint8_t* out, int cap, uint32_t now, uint32_t timeoutMs)
    : sid((uint8_t)(req[0] + 0x40)), pid(n >= 2 ? req[1] : 0), hasPid(n >= 2), ecu(ecu), out(out), cap(cap),
      start(now), since(now), wait(timeoutMs), timeout(timeoutMs) {}

uint32_t Reply::remaining(uint32_t now) const {
  const uint32_t all = now - start, step = now - since;
  if (all >= REQUEST_MAX_MS || step >= wait) return 0;
  const uint32_t a = REQUEST_MAX_MS - all, b = wait - step;
  return a < b ? a : b;
}

Reply::Result Reply::feed(uint32_t now, uint32_t id, const uint8_t* d, int dlc, bool extended, bool remote) {
  if (extended || remote || dlc < 2 || dlc > 8) return IGNORE;
  if (ecu ? id != ecu : (id < ID_REPLY_MIN || id > ID_REPLY_MAX)) return IGNORE;
  if (sender && id != sender) return IGNORE;   // in a long reply: only that ECU
  const uint8_t type = d[0] >> 4;

  if (!total && type == 0) {   // single frame
    const int len = d[0] & 0x0F;
    if (len < 1 || len > dlc - 1) return IGNORE;   // announces more than the frame holds
    if (d[1] == 0x7F) {   // negative response: 7F, the service, the reason
      if (len < 3 || d[2] != (uint8_t)(sid - 0x40)) return IGNORE;
      if (d[3] != 0x78) return FAILED;
      if (++pendings > MAX_PENDING) return FAILED;   // "response pending" for ever
      window(now, PENDING_MS);
      return WAIT;
    }
    if (d[1] != sid || (hasPid && (len < 2 || d[2] != pid))) return IGNORE;   // someone else's reply
    got = len;
    memcpy(out, d + 1, (size_t)length());
    sender = id;
    return DONE;
  }

  if (!total && type == 1) {   // first frame: 12-bit length, 6 data bytes
    const int announced = (d[0] & 0x0F) << 8 | d[1];
    if (dlc != 8 || announced < 7) return IGNORE;
    if (d[2] != sid || (hasPid && d[3] != pid)) return IGNORE;
    total = announced;
    sender = id;
    got = 0;
    for (int i = 2; i < 8; i++, got++)
      if (got < cap) out[got] = d[i];
    seq = 1;
    window(now, timeout);
    return FLOW;
  }

  if (total && type == 2) {   // consecutive frame
    if ((d[0] & 0x0F) != (seq & 0x0F)) return FAILED;   // lost a frame
    seq++;
    for (int i = 1; i < dlc && got < total; i++, got++)
      if (got < cap) out[got] = d[i];
    if (got >= total) return DONE;
    window(now, timeout);
    return WAIT;
  }
  return IGNORE;
}

bool decodePid(uint8_t pid, const uint8_t* b, int n, float& v) {
  if (n < 3 || b[0] != 0x41 || b[1] != pid) return false;
  const bool two = pid == 0x0C || pid == 0x10 || pid == 0x42;
  if (two && n < 4) return false;
  const float A = b[2], AB = two ? b[2] * 256.f + b[3] : 0;
  switch (pid) {
    case 0x0D: v = A; return true;
    case 0x0C: v = AB / 4.f; return true;
    case 0x05: v = A - 40.f; return true;
    case 0x0F: v = A - 40.f; return true;
    case 0x04: v = A * 100.f / 255.f; return true;
    case 0x11: v = A * 100.f / 255.f; return true;
    case 0x10: v = AB / 100.f; return true;
    case 0x42: v = AB / 1000.f; return true;
  }
  return false;
}

bool pidSupported(const uint8_t bitmap[12], uint8_t p) {
  if (p == 0) return true;
  const uint8_t i = (uint8_t)(p - 1);
  return i < 96 && (bitmap[i / 8] & (0x80 >> (i % 8)));
}

namespace toyota {

static bool isBlock(const uint8_t* b, int n, uint8_t block, int need) {
  return n >= need && b[0] == 0x61 && b[1] == block;
}

uint8_t gear(const uint8_t* b, int n) { return isBlock(b, n, BLOCK_GEAR, 3) ? b[2] : 0; }

Switches switches(const uint8_t* b, int n) {
  if (!isBlock(b, n, BLOCK_SWITCHES, 3)) return SW_INVALID;
  return b[2] & 0x10 ? SW_PARK_NEUTRAL : SW_IN_RANGE;
}

bool brake(const uint8_t* b, int n) { return isBlock(b, n, BLOCK_SWITCHES, 3) && (b[2] & 0x04); }

char range(const uint8_t* b, int n) {
  if (!isBlock(b, n, BLOCK_RANGE, 6)) return 0;
  const uint8_t c = b[4], d = b[5];   // 61 D9 A B C D
  if (c == 0x04) return 'R';
  if (c == 0x03) return 'L';
  if (c == 0x02) return '2';
  if (d & 0x02) return '4';
  if (d & 0x04) return 'D';
  if (d & 0x01) return '3';
  return 0;
}

}  // namespace toyota
}  // namespace obdproto
