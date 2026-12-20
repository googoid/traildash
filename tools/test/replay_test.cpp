// The IMU recording (src/imu_log.h) and its replay (tools/replay): a session fed to the tilt
// filter while it is recorded, as main.cpp's sensor task does it. Writes the recording and the
// angles the filter gave; run.sh then replays the recording with the real tool in a fresh
// process and compares the two files byte for byte.
//
//   replay_test <recording.bin> <angles.csv>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
#include "replay.h"

static std::vector<uint8_t> rec;
static void put(const imulog::Record& r) { rec.insert(rec.end(), r.bytes, r.bytes + r.n); }
static void putStart() {
  float m[9];
  const bool stored = tilt::getMount(m);
  put(imulog::start(testMs, m, stored, cfg.remoteForward));
}

int main(int argc, char** argv) {
  assert(argc == 3);
  FILE* csv = fopen(argv[2], "w");
  assert(csv);
  fputs("t_s,pitch,roll,adapt,bump,seeding\n", csv);

  // ---- the session: 40 s at 250 Hz in batches of 10, as the remote sends them
  snprintf(cfg.remoteForward, sizeof cfg.remoteForward, "-y");
  tilt::begin();
  testMs = 1000;
  putStart();
  uint32_t lcg = 12345;
  auto noise = [&] { lcg = lcg * 1664525u + 1013904223u; return ((int)(lcg >> 16 & 0xFF) - 128) / 8192.f; };
  bool leveling = false;
  for (int tick = 0; tick < 1000; tick++) {
    testMs += 40;
    const float t = tick * 0.04f;
    if (tick == 600) { tilt::reseed(); put(imulog::event(imulog::RESEED, testMs)); }   // the link dropped
    // still for 10 s, then pitching and rolling, with a jolt now and then
    const float pitch = t < 10 ? 0.05f : 0.05f + 0.3f * sinf(t * 0.4f), roll = t < 10 ? -0.02f : 0.2f * sinf(t * 0.25f);
    ImuSample batch[10];
    for (ImuSample& s : batch) {
      const float ax = sinf(roll), ay = -sinf(pitch) * cosf(roll), az = cosf(pitch) * cosf(roll);
      const float jolt = (t > 12 && tick % 97 == 0) ? 0.4f : 0;
      // onto the link's integers and back, as the samples arrive on the device
      const ImuSample exact = {ax + noise(), ay + noise(), az + noise() + jolt, noise() * 20, t < 10 ? 0 : 5 * cosf(t), noise() * 20};
      const float v[6] = {exact.ax, exact.ay, exact.az, exact.gx, exact.gy, exact.gz};
      float back[6];
      for (int k = 0; k < 6; k++) {
        const float scale = k < 3 ? IMU_LINK_ACC_PER_G : IMU_LINK_GYR_PER_DPS;
        back[k] = (int16_t)lroundf(v[k] * scale) / scale;
      }
      s = {back[0], back[1], back[2], back[3], back[4], back[5]};
    }
    put(imulog::samples(testMs, 0.004f, batch, 10));
    for (const ImuSample& s : batch) {
      tilt::update(s, 0.004f);
      const Attitude a = tilt::attitude();
      fprintf(csv, "%.3f,%.2f,%.2f,%.2f,%d,%d\n", testMs * 1e-3, a.pitch, a.roll, a.adapt, a.bump, tilt::seeding());
    }
    if (leveling && tilt::levelState() != tilt::LevelState::Running) {
      leveling = false;
      assert(tilt::levelState() == tilt::LevelState::Applied);
      putStart();   // the new mount
    }
    if (tick == 100 || tick == 300) {   // Set Level while still, and again while moving (refused)
      tilt::startLevelCalibration();
      put(imulog::event(imulog::LEVEL, testMs));
      leveling = tick == 100;
    }
    if (tick % 5 == 0) {   // a speed reading every 200 ms: accelerating from 10 s on
      const float mps = t < 10 ? 0 : fminf(25.f, (t - 10) * 1.5f);
      tilt::setSpeed(mps, testMs - 60, 0);
      put(imulog::speed(testMs, mps, testMs - 60, 0));
    }
  }
  assert(tilt::isLevelCalibrated() && tilt::levelState() == tilt::LevelState::Moving);
  fclose(csv);
  FILE* f = fopen(argv[1], "wb");
  assert(f && fwrite(rec.data(), 1, rec.size(), f) == rec.size());
  fclose(f);

  // ---- the format (this dirties the filter, so it comes last)
  auto count = [](const std::vector<uint8_t>& d) { return replay::run(d.data(), d.size(), [](uint32_t, const Attitude&, bool) {}); };
  replay::Result r = count(rec);
  assert(r.valid && !r.rest && r.samples == 10000 && !r.dropped);
  assert(r.records == 1 + 1000 + 1 + 2 + 200 + 1);   // start, batches, reseed, level x 2, speeds, new mount
  // a file cut off inside a record (power lost) replays up to it
  std::vector<uint8_t> cut(rec.begin(), rec.end() - 5);
  r = count(cut);
  assert(r.valid && r.rest && r.records == 1 + 1000 + 1 + 2 + 200 + 1 - 1);
  // records dropped while recording are reported
  std::vector<uint8_t> gap = rec;
  const imulog::Record g = imulog::dropped(5000, 7);
  gap.insert(gap.end(), g.bytes, g.bytes + g.n);
  r = count(gap);
  assert(r.valid && r.dropped == 7);
  // anything else stops the replay and says so
  std::vector<uint8_t> bad = rec;
  bad.push_back('?');
  assert(!count(bad).valid);
  bad = rec;
  bad[3] = 'X';   // not our header
  assert(!count(bad).valid && count(bad).records == 0);
  imulog::Event e;
  const imulog::Record many = imulog::samples(1, 0.004f, nullptr, 0);
  uint8_t over[8];
  memcpy(over, many.bytes, 8);
  over[7] = imulog::MAX_SAMPLES + 1;
  assert(imulog::parse(over, sizeof over, e) == -1 && imulog::parse(many.bytes, 7, e) == 0);
  // every record fits its buffer
  ImuSample full[imulog::MAX_SAMPLES] = {};
  assert(imulog::samples(1, 0.004f, full, 99).n == sizeof(imulog::Record::bytes));
  float m[9] = {};
  assert(imulog::start(1, m, true, "+x").n == imulog::detail::START_LEN);
  // extreme values are clipped to the link's range, not wrapped
  full[0] = {9, -9, 0, 1000, -1000, 0};
  assert(imulog::parse(imulog::samples(1, 0.004f, full, 1).bytes, 20, e) == 20);
  assert(e.sample[0].ax > 3.99f && e.sample[0].ay == -4 && e.sample[0].gx > 255.9f && e.sample[0].gy == -256);
  puts("IMU recording tests passed");
}
