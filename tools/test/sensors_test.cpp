#include <Arduino.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include "board.h"
#include "imu_link.h"
#include "remote.h"
#include "settings.h"
#include "tilt.h"

namespace board {
static bool pin = false, statusOk = true, pointOk = true, ackOk = true;
static uint8_t report = 0x81;  // ready, one finger
void buzzer(bool value) { pin = value; }
void exio(uint8_t, bool) {}
bool i2cRead16(uint8_t, uint16_t reg, uint8_t* p, size_t) {
  if (reg == 0x814E) { p[0] = report; return statusOk; }
  return pointOk;
}
bool i2cWrite16(uint8_t, uint16_t, const uint8_t*, size_t) { return ackOk; }
}

static void checkControls() {
  using namespace board;
  assert(touch::read().down);
  statusOk = false;
  for (int i = 0; i < 120; ++i) {
    testMs += 20;
    assert(touch::read().canceled);
  }
  statusOk = true;
  assert(touch::read().canceled);  // still held
  auto release = [] {
    report = 0x80;
    TouchPoint t = touch::read();
    assert(!t.down && !t.canceled);
    report = 0x81;
    assert(touch::read().down);
  };
  release();
  pointOk = false;
  assert(touch::read().canceled);
  pointOk = true;
  release();
  ackOk = false;
  assert(touch::read().canceled);
  ackOk = true;
  release();
  report = 0;
  testMs += 20;
  assert(touch::read().down);
  testMs += 250;
  assert(touch::read().canceled);
  release();

  updateTiltAlarm(-33, 0, true, false, 800);
  assert(pin);
  cfg.buzzer = false;
  updateTiltAlarm(-33, 0, true, false, 820);
  assert(!pin);
  cfg.buzzer = true;
  updateTiltAlarm(0, 38, true, false, 840);
  assert(pin);
  updateTiltAlarm(0, 38, false, false, 860);
  assert(!pin);
}

static void packet(int16_t y = 0) {
  static uint16_t seq = 0;
  uint8_t p[IMU_LINK_HDR + IMU_LINK_SAMPLE] = {IMU_LINK_VERSION, 1};
  auto put = [&](int i, uint16_t x) { p[i] = x & 255; p[i + 1] = x >> 8; };
  put(2, seq++);
  put(4, 4000);
  put(IMU_LINK_HDR + 2, y);
  put(IMU_LINK_HDR + 4, y ? 7094 : 8192);
  remote::onPacket(p, sizeof p, 1);
}

static void checkStream() {
  assert(remote::begin());
  ImuSample s[4];
  packet();
  auto b = remote::take(s, 4);
  assert(b.live && b.restarted && b.count == 1);
  packet();
  remote::onDisconnect(1);
  packet(4096);  // same connection handle, no intervening sensor tick
  b = remote::take(s, 4);
  assert(b.restarted && b.count == 1 && s[0].ay == 0.5f);
  packet();
  testMs += REMOTE_STALE_MS;
  packet(4096);  // first packet after a stall precedes the next take()
  b = remote::take(s, 4);
  assert(b.restarted && b.count == 1 && s[0].ay == 0.5f);
  packet();
  testMs += REMOTE_STALE_MS;
  b = remote::take(s, 4);
  assert(!b.live && !b.count);
  packet();
  assert(remote::take(s, 4).restarted);
  packet();
  assert(!remote::take(s, 4).restarted);
}

static void checkCalibration() {
  using namespace tilt;
  const ImuSample flat{0, 0, 1, 0, 0, 0}, slope{0, 0.5f, 0.8660254f, 0, 0, 0};
  auto feed = [](const ImuSample& s, int n) {
    while (n--) { testMs += 4; update(s, 0.004f); }
  };
  begin();
  feed(flat, 25);
  startLevelCalibration();
  feed(flat, 100);
  reseed();
  assert(levelState() == LevelState::Interrupted && !isLevelCalibrated());
  feed(flat, 25);
  startLevelCalibration();
  feed(flat, 250);
  float previous[9], current[9];
  assert(levelState() == LevelState::Applied && takePendingLevel(previous));
  startLevelCalibration();
  feed(flat, 249);
  reseed();
  feed(slope, 500);
  assert(levelState() == LevelState::Interrupted && !hasUnsavedLevel());
  assert(getMount(current) && !memcmp(previous, current, sizeof current));
  assert(fabsf(attitude().roll - 30.f) < 0.01f);
  testMs = UINT32_MAX - 1000;
  startLevelCalibration();
  for (int i = 0; i < 51; ++i) { testMs += 96; feed(slope, 1); }
  assert(levelState() == LevelState::TimedOut && !hasUnsavedLevel());
  reseed();
  feed(flat, 25);
  startLevelCalibration();
  feed(flat, 250);
  assert(levelState() == LevelState::Applied && hasUnsavedLevel());
  assert(takePendingLevel(previous));

  // The window must be still: each of these keeps the mount that was just stored.
  auto refused = [&](LevelState why) {
    assert(levelState() == why && !hasUnsavedLevel());
    assert(getMount(current) && !memcmp(previous, current, sizeof current));
  };
  auto window = [&](auto&& sample) {
    startLevelCalibration();
    for (int i = 0; i < 250; ++i) { testMs += 4; update(sample(i), 0.004f); }
  };
  window([&](int i) { return i < 125 ? flat : slope; });            // tipped half way through
  refused(LevelState::Moving);
  window([&](int i) { ImuSample s = flat; s.ax = i & 1 ? 0.05f : -0.05f; return s; });   // shaking
  refused(LevelState::Moving);
  window([&](int i) { ImuSample s = flat; s.gy = i & 1 ? 4.f : -4.f; return s; });       // rocking
  refused(LevelState::Moving);
  window([&](int) { return ImuSample{0.5f, 0, 1, 0, 0, 0}; });      // braking hard: more than 1 g
  refused(LevelState::Moving);
  setSpeed(3.f, testMs, 0);                                         // rolling at walking pace
  window([&](int) { return flat; });
  refused(LevelState::Moving);
  setSpeed(0.f, testMs, 0);
  // Sensor noise, a steady gyro offset and a slope are fine.
  window([&](int i) { ImuSample s = slope; s.ax = i & 1 ? 0.004f : -0.004f; s.gx = 1.5f; return s; });
  assert(levelState() == LevelState::Applied && takePendingLevel(previous));
  // remote_forward names the axis that points up: no forward direction can be derived.
  snprintf(cfg.remoteForward, sizeof cfg.remoteForward, "-z");
  window([&](int) { return flat; });
  refused(LevelState::BadAxis);
  snprintf(cfg.remoteForward, sizeof cfg.remoteForward, "+x");
  window([&](int) { return flat; });
  assert(levelState() == LevelState::Applied && hasUnsavedLevel());
}

int main() {
  checkControls();
  checkStream();
  checkCalibration();
  puts("sensor tests passed");
}
