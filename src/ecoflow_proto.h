// EcoFlow Delta 2 BLE frames (plain "v2" protocol) — pure C++, no Arduino, so it can be
// tested on a PC. Layout from the community reverse engineering of the Delta 2
// (rabits/ha-ef-ble, anton-ptashnik/ecoflow-api-py, nielsole/ecoflow-bt-reverse-engineering):
//
//   0      0xAA
//   1      version (2)
//   2..3   payload length, LE
//   4      CRC-8 of bytes 0..3 (poly 0x07, init 0)
//   5      product byte
//   6..9   sequence; if seq[0] != 0 the device XORs every payload byte with it
//   10..11 0
//   12     src    13 dst    14 cmd_set    15 cmd_id
//   16..   payload
//   end-2  CRC-16/ARC (poly 0xA001 reflected, init 0) over everything before it, LE
//
// The device sends its state unsolicited (about twice a second):
//   src 0x02, 0x20/0x02  PD heartbeat:  soc u8 @14, watts out u16 @15, watts in u16 @17,
//                                       AC in u16 @112, DC (XT60: car / solar) in u16 @116
//   src 0x03, 0x20/0x02  EMS heartbeat: charge limit u8 @12, minutes to full u32 @17 (5939 = none),
//                                       minutes to empty u32 @21, soc float @26
// Outputs that are on (1): USB u8 @24, 12 V u8 @33 and AC u8 @120 of the PD heartbeat; the inverter's own
// heartbeat (src 0x04, cmd_id 0x02) has AC u8 @45. Switching them: switchOutput() below.
//
// Encrypted firmware (advertised encryption type 7) wraps everything in "EncPacket" frames:
//   5A 5A | type<<4 | 01 | length (payload + 2) LE | payload | CRC-16/ARC of all before, LE
// type 0 = handshake command (plain payload), type 1 = protocol: AES-128-CBC of one v2 frame
// (PKCS#7). Handshake (ha-ef-ble connection.py): ECDH on secp160r1, then a session key from
// the key table, then auth status 0x35/0x89 and login 0x35/0x86 = hex(MD5(user id + serial)).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace efproto {

static constexpr size_t HDR = 16;
static constexpr size_t MAX_PAYLOAD = 400;

inline uint8_t crc8(const uint8_t* p, size_t n) {
  uint8_t c = 0;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int b = 0; b < 8; b++) c = c & 0x80 ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
  }
  return c;
}

inline uint16_t crc16(const uint8_t* p, size_t n) {
  uint16_t c = 0;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int b = 0; b < 8; b++) c = c & 1 ? (uint16_t)((c >> 1) ^ 0xA001) : (uint16_t)(c >> 1);
  }
  return c;
}

struct Frame {
  uint8_t version, src, dst, cmdSet, cmdId;
  const uint8_t* payload;   // de-XORed, points into the caller's buffer
  uint16_t len;
};

// Look for one complete frame at the start of buf[0..n).
// Returns the number of bytes to drop from the front of buf:
//   0       need more data
//   > 0     consumed; *ok says whether f holds a valid frame (false: garbage skipped)
// The payload is de-XORed in place.
inline size_t take(uint8_t* buf, size_t n, Frame& f, bool& ok) {
  ok = false;
  if (n == 0) return 0;
  if (buf[0] != 0xAA) {   // resync on the next start byte
    size_t i = 1;
    while (i < n && buf[i] != 0xAA) i++;
    return i;
  }
  if (n < 5) return 0;
  if (crc8(buf, 4) != buf[4]) return 1;
  const uint16_t len = buf[2] | (uint16_t)buf[3] << 8;
  if (buf[1] != 2 || len > MAX_PAYLOAD) return 1;   // v3 (Delta 3 and newer) is laid out differently
  const size_t total = HDR + len + 2;
  if (n < total) return 0;
  const uint16_t want = buf[total - 2] | (uint16_t)buf[total - 1] << 8;
  if (crc16(buf, total - 2) != want) return 1;
  uint8_t* pl = buf + HDR;
  if (buf[6]) for (size_t i = 0; i < len; i++) pl[i] ^= buf[6];
  f.version = buf[1];
  f.src = buf[12]; f.dst = buf[13]; f.cmdSet = buf[14]; f.cmdId = buf[15];
  f.payload = pl; f.len = len;
  ok = true;
  return total;
}

inline uint16_t u16(const uint8_t* p) { return p[0] | (uint16_t)p[1] << 8; }
inline uint32_t u32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
inline float f32(const uint8_t* p) { uint32_t v = u32(p); float f; memcpy(&f, &v, 4); return f; }

enum Output : uint8_t { OUT_AC = 0, OUT_USB, OUT_12V, OUTPUTS };

struct Charge {
  float percent = -1;
  uint32_t ms = 0;
  bool fresh(uint32_t now, uint32_t age) const { return percent >= 0 && now - ms < age; }
};

// A valid heartbeat can omit the charge field or carry an invalid reading.
// Keep each charge timestamp separate from the power and time estimates.
struct State {
  Charge pdSoc, emsSoc;
  uint32_t pdMs = 0, emsMs = 0;
  int   inW = -1;          // total input (charging) power
  int   outW = -1;         // total output power
  int   acInW = -1;        // AC charger input
  int   dcInW = -1;        // XT60 input (car charger / solar)
  int   minToFull = -1;    // as the unit estimates it
  int   minToEmpty = -1;
  int   chargeLimit = -1;  // max charge level set in the EcoFlow app, %
  int8_t on[OUTPUTS] = {-1, -1, -1};   // from the PD heartbeat: 1 on, 0 off, -1 not reported
  int8_t invAc = -1;       // AC output as the inverter itself reports it
  uint32_t invMs = 0;
};

enum Kind { NONE = 0, PD = 1, EMS = 2, INV = 3 };

// Apply one frame to st. Returns which heartbeat it was (NONE: not used).
inline Kind apply(const Frame& f, State& st, uint32_t now) {
  const uint8_t* p = f.payload;
  if (f.src == 0x04 && f.cmdId == 0x02 && f.len >= 46) {   // ha-ef-ble takes any command set here
    st.invAc = p[45] == 1;
    st.invMs = now;
    return INV;
  }
  if (f.cmdSet != 0x20 || f.cmdId != 0x02) return NONE;
  if (f.src == 0x02 && f.len >= 19) {
    st.pdMs = now;
    if (p[14] <= 100) st.pdSoc = {(float)p[14], now};
    st.outW = u16(p + 15);
    st.inW = u16(p + 17);
    st.acInW = f.len >= 118 ? u16(p + 112) : -1;
    st.dcInW = f.len >= 118 ? u16(p + 116) : -1;
    st.on[OUT_USB] = f.len > 24 ? p[24] == 1 : -1;
    st.on[OUT_12V] = f.len > 33 ? p[33] == 1 : -1;
    st.on[OUT_AC] = f.len > 120 ? p[120] == 1 : -1;
    return PD;
  }
  if (f.src == 0x03 && f.len >= 25) {
    st.emsMs = now;
    st.chargeLimit = p[12] <= 100 ? p[12] : -1;
    const uint32_t full = u32(p + 17), empty = u32(p + 21);
    // 5939 min (98 h 59) is what the unit reports when there is nothing to estimate
    st.minToFull = full < 5939 ? (int)full : -1;
    st.minToEmpty = empty < 5939 ? (int)empty : -1;
    if (f.len >= 30) {   // finer than the PD's whole percent
      const float s = f32(p + 26);
      if (s >= 0 && s <= 100.5f) st.emsSoc = {s > 100 ? 100 : s, now};
    }
    return EMS;
  }
  return NONE;
}

// Manufacturer data (after the 2-byte company id 0xB5B5): version, 16-char serial,
// status, product type, ..., capability flags @22 (bit 0: encrypted, bits 3..5: encryption type).
// The status byte @17 is the charge level (bit 7: a flag), so the charge shows without connecting.
struct Advert {
  bool ok = false;
  char sn[17] = {0};
  int  encType = -1;   // -1: not advertised
  int  soc = -1;       // %
};

inline Advert parseAdvert(const uint8_t* m, size_t n) {
  Advert a;
  if (n < 2 + 17 || m[0] != 0xB5 || m[1] != 0xB5) return a;
  const uint8_t* d = m + 2;
  const size_t dn = n - 2;
  for (int i = 0; i < 16; i++) a.sn[i] = (d[1 + i] >= 0x20 && d[1 + i] < 0x7F) ? (char)d[1 + i] : '?';
  if (dn > 22) a.encType = (d[22] >> 3) & 7;
  if (dn > 17 && (d[17] & 0x7F) <= 100) a.soc = d[17] & 0x7F;
  a.ok = true;
  return a;
}

// ------------------------------------------------------------------ building frames
// v2 frame from the app (src 0x21) to a module; returns its length (16 + payload + 2).
inline size_t buildPacket(uint8_t* out, uint8_t src, uint8_t dst, uint8_t cmdSet, uint8_t cmdId,
                          const uint8_t* payload, uint16_t len) {
  out[0] = 0xAA; out[1] = 2; out[2] = len & 0xFF; out[3] = len >> 8;
  out[4] = crc8(out, 4);
  out[5] = 0x0D;
  memset(out + 6, 0, 6);
  out[12] = src; out[13] = dst; out[14] = cmdSet; out[15] = cmdId;
  if (len) memcpy(out + HDR, payload, len);
  const uint16_t c = crc16(out, HDR + len);
  out[HDR + len] = c & 0xFF; out[HDR + len + 1] = c >> 8;
  return HDR + len + 2;
}

// The command that turns an output on or off: where it goes, and its payload.
struct SwitchCmd { uint8_t dst, cmdSet, cmdId, len, payload[7]; };
inline SwitchCmd switchOutput(Output o, bool on) {
  const uint8_t v = on ? 1 : 0;
  switch (o) {
    case OUT_AC:  return {0x05, 0x20, 0x42, 7, {v, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};   // FF: leave X-Boost, voltage... as set
    case OUT_USB: return {0x02, 0x20, 0x22, 1, {v}};
    default:      return {0x05, 0x20, 0x51, 1, {v}};
  }
}

// EncPacket around payload (already encrypted for type 1); returns its length (payload + 8).
inline size_t buildEnc(uint8_t* out, uint8_t type, const uint8_t* payload, uint16_t len) {
  out[0] = 0x5A; out[1] = 0x5A; out[2] = (uint8_t)(type << 4); out[3] = 0x01;
  out[4] = (len + 2) & 0xFF; out[5] = (len + 2) >> 8;
  memcpy(out + 6, payload, len);
  const uint16_t c = crc16(out, 6 + len);
  out[6 + len] = c & 0xFF; out[7 + len] = c >> 8;
  return len + 8;
}

// One EncPacket from the front of buf[0..n): like take(). On *ok, type and payload are set.
inline size_t takeEnc(const uint8_t* buf, size_t n, uint8_t& type, const uint8_t*& payload, uint16_t& len, bool& ok) {
  ok = false;
  if (n == 0) return 0;
  if (buf[0] != 0x5A) {
    size_t i = 1;
    while (i < n && buf[i] != 0x5A) i++;
    return i;
  }
  if (n < 2) return 0;
  if (buf[1] != 0x5A) return 1;
  if (n < 8) return 0;
  const uint16_t l = buf[4] | (uint16_t)buf[5] << 8;
  if (l < 2 || l > 1024) return 2;
  const size_t total = 6 + (size_t)l;
  if (n < total) return 0;
  const uint16_t want = buf[total - 2] | (uint16_t)buf[total - 1] << 8;
  if (crc16(buf, total - 2) != want) return 2;
  type = buf[2] >> 4;
  payload = buf + 6;
  len = l - 2;
  ok = true;
  return total;
}

// Position of the two 8-byte key-table words for the session key (seed from the device).
// Returns -1 when they fall outside the table.
inline long keyPos(const uint8_t seed[2], size_t tableLen) {
  const long pos = seed[0] * 0x10L + ((seed[1] - 1) & 0xFF) * 0x100L;
  return pos + 16 <= (long)tableLen ? pos : -1;
}

inline bool isDelta2(const char* sn) { return !strncmp(sn, "R331", 4) || !strncmp(sn, "R335", 4); }

}  // namespace efproto
