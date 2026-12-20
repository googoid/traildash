// Replays an IMU recording (/incl/imu.bin, config.txt: imu_log = 1) through the tilt filter:
//
//   tools/replay/build.sh && .pio/test/imu_replay imu.bin > angles.csv
//
// One CSV row per sample: seconds, pitch, roll, adapt, bump, seeding. Change the TILT_*
// values in src/config.h, build again and compare the two outputs.
#include <cstdio>
#include <vector>
#include "replay.h"

int main(int argc, char** argv) {
  if (argc != 2) { fprintf(stderr, "usage: %s imu.bin > angles.csv\n", argv[0]); return 2; }
  FILE* f = fopen(argv[1], "rb");
  if (!f) { perror(argv[1]); return 1; }
  std::vector<uint8_t> data;
  uint8_t buf[65536];
  for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
  fclose(f);

  tilt::begin();
  puts("t_s,pitch,roll,adapt,bump,seeding");
  const replay::Result r = replay::run(data.data(), data.size(), [](uint32_t ms, const Attitude& a, bool seeding) {
    printf("%.3f,%.2f,%.2f,%.2f,%d,%d\n", ms * 1e-3, a.pitch, a.roll, a.adapt, a.bump, seeding);
  });
  fprintf(stderr, "%zu records, %zu samples, %zu records dropped while recording%s\n", r.records, r.samples, r.dropped,
          !r.valid ? "; STOPPED at bytes that are no record" : r.rest ? "; the file ends inside a record" : "");
  return r.valid ? 0 : 1;
}
