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

int dtcs(uint8_t mode, const uint8_t* b, int n, bool can, uint16_t* out, int max) {
  if (n < 1 || b[0] != (uint8_t)(mode + 0x40)) return -1;
  int i = 1, pairs = (n - 1) / 2;
  if (can) {
    if (n < 2) return -1;
    i = 2;
    pairs = (n - 2) / 2;
    if (b[1] < pairs) pairs = b[1];   // what follows the announced codes is padding
  }
  int count = 0;
  for (; pairs > 0; pairs--, i += 2) {
    const uint16_t code = (uint16_t)(b[i] << 8 | b[i + 1]);
    if (!code) continue;   // an unused place
    if (count < max) out[count] = code;
    count++;
  }
  return count;
}

void dtcText(uint16_t code, char out[6]) {
  static const char hex[] = "0123456789ABCDEF";
  out[0] = "PCBU"[code >> 14];
  out[1] = hex[(code >> 12) & 0x3];
  out[2] = hex[(code >> 8) & 0xF];
  out[3] = hex[(code >> 4) & 0xF];
  out[4] = hex[code & 0xF];
  out[5] = 0;
}

bool milStatus(const uint8_t* b, int n, bool& mil, uint8_t& count) {
  if (n < 3 || b[0] != 0x41 || b[1] != 0x01) return false;
  mil = b[2] & 0x80;
  count = b[2] & 0x7F;
  return true;
}

bool cleared(const uint8_t* b, int n) { return n >= 1 && b[0] == 0x44; }

static int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

int elmReply(const char* text, const uint8_t* req, int n, uint8_t* out, int cap) {
  const uint8_t sid = (uint8_t)(req[0] + 0x40);
  const auto ours = [&](const uint8_t* b, int len) { return len >= 1 && b[0] == sid && (n < 2 || (len >= 2 && b[1] == req[1])); };
  int total = -1, got = 0, seq = 0;   // long reply: announced and received bytes, next frame number
  uint8_t first[2] = {};               // its first two bytes, also when cap is smaller
  for (const char* line = text; *line;) {
    const char* end = line;
    while (*end && *end != '\n' && *end != '\r') end++;
    // the line's hex digits (spaces dropped), and where a frame number's ':' was
    char hex[160];
    int k = 0, colon = -1;
    bool clean = true;
    for (const char* p = line; p < end && clean; p++) {
      if (*p == ' ') continue;
      if (*p == ':' && colon < 0 && k > 0) { colon = k; continue; }
      if (hexDigit(*p) < 0 || k >= (int)sizeof hex) clean = false;
      else hex[k++] = *p;
    }
    line = *end ? end + 1 : end;
    if (!clean || !k) continue;

    if (colon < 0 && k == 3 && total < 0) {   // length of a long reply
      total = hexDigit(hex[0]) * 256 + hexDigit(hex[1]) * 16 + hexDigit(hex[2]);
      continue;
    }
    if (colon >= 0) {   // "N:" frame of the long reply
      if (total <= 0 || colon != 1 || hexDigit(hex[0]) != (seq & 0x0F)) return 0;   // lost a frame
      seq++;
      for (int i = colon; i + 1 < k && got < total; i += 2, got++) {
        const uint8_t b = (uint8_t)(hexDigit(hex[i]) * 16 + hexDigit(hex[i + 1]));
        if (got < 2) first[got] = b;
        if (got < cap) out[got] = b;
      }
      if (got >= total) return ours(first, total) ? (total < cap ? total : cap) : 0;
      continue;
    }
    if (k % 2) continue;   // single frame: whole bytes only
    uint8_t b[80];
    const int len = k / 2;
    for (int i = 0; i < len; i++) b[i] = (uint8_t)(hexDigit(hex[2 * i]) * 16 + hexDigit(hex[2 * i + 1]));
    if (!ours(b, len)) continue;   // another ECU's answer, a refusal, an echo
    const int m = len < cap ? len : cap;
    memcpy(out, b, (size_t)m);
    return m;
  }
  return 0;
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

Broadcast broadcast(uint32_t id, const uint8_t* data, int dlc, float& value) {
  if (id == ID_SPEED && dlc >= 1) {
    value = data[0];   // whole km/h, like PID 0D
    return BC_SPEED;
  }
  if (id != ID_RPM || dlc < 2) return BC_NONE;
  const unsigned raw = data[0] << 8 | data[1];
  if (raw > 12800) return BC_NONE;   // > 10000 rpm: not an rpm
  value = raw * 0.78125f;
  return BC_RPM;
}

bool shifter(uint32_t id, const uint8_t* data, int dlc, char& selector, uint8_t& gear) {
  if (id != ID_SHIFT || dlc < 5) return false;
  const uint8_t c = data[2] & 0x7F, d = data[3];
  selector = 0;
  if (c == 0x08 && !d) selector = 'N';
  else if (c == 0x02 && !d) selector = 'R';
  else if (c == 0x10 && !d) selector = 'D';
  else if (!c && d == 0x08) selector = '4';
  else if (!c && d == 0x04) selector = '3';
  else if (!c && d == 0x02) selector = '2';
  else if (!c && d == 0x01) selector = 'L';
  gear = (data[4] & 0xF0) == 0x20 && (data[4] & 0x0F) <= 4 ? (data[4] & 0x0F) + 1 : 0;
  return true;
}

}  // namespace toyota
}  // namespace obdproto
