// Recording of what the tilt filter is fed (config.txt: imu_log = 1 -> /incl/imu.bin), so a drive
// can be replayed through tilt.cpp on the PC (tools/replay) before its tuning is changed.
// Pure C++, the same code writes on the device and reads on the PC.
//
// The file is a sequence of records, little-endian, each starting with its type:
//   'H' "TDIMU" u8 version, u32 ms, 9 x f32 mount, u8 level stored, 2 x char forward axis
//         a power-up, or a new mount (after Set Level): what the filter starts from
//   'S' u32 ms, u16 period us, u8 count, count x 6 x i16     samples as in shared/imu_link.h
//   'R' u32 ms                                               tilt::reseed()
//   'V' u32 ms, f32 m/s, u32 reading ms, u8 source           tilt::setSpeed()
//   'L' u32 ms                                               tilt::startLevelCalibration()
//   'G' u32 ms, u32 count                                    records dropped here (card too slow)
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "imu_link.h"
#include "sensors.h"

namespace imulog {

constexpr uint8_t VERSION = 1;
enum Type : uint8_t { START = 'H', SAMPLES = 'S', RESEED = 'R', SPEED = 'V', LEVEL = 'L', DROPPED = 'G' };
constexpr int MAX_SAMPLES = 16;

struct Record {
  uint8_t bytes[8 + MAX_SAMPLES * 12];
  size_t n = 0;
};

namespace detail {
inline void put(Record& r, const void* p, size_t n) { memcpy(r.bytes + r.n, p, n); r.n += n; }
inline void u8(Record& r, uint8_t v) { put(r, &v, 1); }
inline void u16(Record& r, uint16_t v) { const uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; put(r, b, 2); }
inline void u32(Record& r, uint32_t v) {
  const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
  put(r, b, 4);
}
inline void f32(Record& r, float v) { uint32_t u; memcpy(&u, &v, 4); u32(r, u); }
inline uint16_t gu16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
inline uint32_t gu32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
inline float gf32(const uint8_t* p) { const uint32_t u = gu32(p); float v; memcpy(&v, &u, 4); return v; }
inline int16_t raw(float v, float scale) {
  const long x = lroundf(v * scale);
  return (int16_t)(x < -32768 ? -32768 : x > 32767 ? 32767 : x);
}
constexpr size_t START_LEN = 1 + 5 + 1 + 4 + 36 + 1 + 2;
}  // namespace detail

inline Record start(uint32_t ms, const float mount[9], bool levelStored, const char* forward) {
  Record r;
  detail::u8(r, START);
  detail::put(r, "TDIMU", 5);
  detail::u8(r, VERSION);
  detail::u32(r, ms);
  for (int i = 0; i < 9; i++) detail::f32(r, mount[i]);
  detail::u8(r, levelStored);
  detail::put(r, forward, 2);
  return r;
}
// The samples go back to the link's integers, which is what they were made from: nothing is lost.
inline Record samples(uint32_t ms, float dt, const ImuSample* s, int count) {
  Record r;
  if (count > MAX_SAMPLES) count = MAX_SAMPLES;
  detail::u8(r, SAMPLES);
  detail::u32(r, ms);
  detail::u16(r, (uint16_t)lroundf(dt * 1e6f));
  detail::u8(r, (uint8_t)count);
  for (int i = 0; i < count; i++) {
    const float v[6] = {s[i].ax, s[i].ay, s[i].az, s[i].gx, s[i].gy, s[i].gz};
    for (int k = 0; k < 6; k++)
      detail::u16(r, (uint16_t)detail::raw(v[k], k < 3 ? IMU_LINK_ACC_PER_G : IMU_LINK_GYR_PER_DPS));
  }
  return r;
}
inline Record event(Type type, uint32_t ms) {
  Record r;
  detail::u8(r, type);
  detail::u32(r, ms);
  return r;
}
inline Record speed(uint32_t ms, float mps, uint32_t readingMs, uint8_t source) {
  Record r = event(SPEED, ms);
  detail::f32(r, mps);
  detail::u32(r, readingMs);
  detail::u8(r, source);
  return r;
}
inline Record dropped(uint32_t ms, uint32_t count) {
  Record r = event(DROPPED, ms);
  detail::u32(r, count);
  return r;
}

struct Event {
  Type type = START;
  uint32_t ms = 0;
  // START
  float mount[9] = {};
  bool levelStored = false;
  char forward[3] = {};
  // SAMPLES
  float dt = 0;
  int count = 0;
  ImuSample sample[MAX_SAMPLES];
  // SPEED
  float mps = 0;
  uint32_t readingMs = 0;
  uint8_t source = 0;
  // DROPPED
  uint32_t dropped = 0;
};

// The record at p: its length, 0 = the file ends inside it (or before it), -1 = not a record.
inline int parse(const uint8_t* p, size_t n, Event& e) {
  using namespace detail;
  if (!n) return 0;
  e.type = (Type)p[0];
  size_t len;
  switch (e.type) {
    case START: len = START_LEN; break;
    case SAMPLES:
      if (n < 8) return 0;
      if (p[7] > MAX_SAMPLES) return -1;
      len = 8 + (size_t)p[7] * 12;
      break;
    case RESEED: case LEVEL: len = 5; break;
    case SPEED: len = 14; break;
    case DROPPED: len = 9; break;
    default: return -1;
  }
  if (n < len) return 0;
  if (e.type == START) {
    if (memcmp(p + 1, "TDIMU", 5) != 0 || p[6] != VERSION) return -1;
    e.ms = gu32(p + 7);
    for (int i = 0; i < 9; i++) e.mount[i] = gf32(p + 11 + 4 * i);
    e.levelStored = p[47];
    e.forward[0] = (char)p[48]; e.forward[1] = (char)p[49]; e.forward[2] = 0;
    return (int)len;
  }
  e.ms = gu32(p + 1);
  if (e.type == SAMPLES) {
    e.dt = gu16(p + 5) * 1e-6f;
    e.count = p[7];
    for (int i = 0; i < e.count; i++) {
      const uint8_t* s = p + 8 + 12 * i;
      float v[6];
      for (int k = 0; k < 6; k++) v[k] = (int16_t)gu16(s + 2 * k) / (k < 3 ? IMU_LINK_ACC_PER_G : IMU_LINK_GYR_PER_DPS);
      e.sample[i] = {v[0], v[1], v[2], v[3], v[4], v[5]};
    }
  } else if (e.type == SPEED) {
    e.mps = gf32(p + 5);
    e.readingMs = gu32(p + 9);
    e.source = p[13];
  } else if (e.type == DROPPED) {
    e.dropped = gu32(p + 5);
  }
  return (int)len;
}

}  // namespace imulog
