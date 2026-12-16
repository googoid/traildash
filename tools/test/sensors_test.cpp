#include <Arduino.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include "board.h"
#include "imu_link.h"
#include "remote.h"
#include "settings.h"
#include "tilt.h"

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
}

int main() {
  checkStream();
  checkCalibration();
  puts("sensor tests passed");
}
