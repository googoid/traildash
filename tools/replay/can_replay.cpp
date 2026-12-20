// Replays a bus capture from the car (/incl/can.txt: can_listen = 1, can_log = 1) through the
// firmware's own decoding of the car's frames (src/obd_proto.cpp):
//
//   tools/replay/build.sh && .pio/test/can_replay can.txt > values.csv
//
// One CSV row per change of a decoded value: seconds, speed, rpm, selector, gear. The summary
// (stderr) says how many frames each decoder took and the ranges seen, and counts the lines
// that are no frames. Exit status 1 if there were any, or if nothing was decoded.
#include <cstdio>
#include "can_text.h"
#include "obd_proto.h"

int main(int argc, char** argv) {
  if (argc != 2) { fprintf(stderr, "usage: %s can.txt > values.csv\n", argv[0]); return 2; }
  FILE* f = fopen(argv[1], "r");
  if (!f) { perror(argv[1]); return 1; }
  using namespace obdproto::toyota;
  long frames = 0, malformed = 0, nSpeed = 0, nRpm = 0, nShift = 0, badSpeed = 0, badRpm = 0;
  float speed = -1, rpm = -1, maxSpeed = 0, maxRpm = 0;
  char selector = 0;
  uint8_t gear = 0;
  double km = 0, lastSpeedAt = -1;
  char seen[16] = "";
  puts("t_s,speed_kmh,rpm,selector,gear");
  char line[256];
  while (fgets(line, sizeof line, f)) {
    cantext::Frame fr;
    const cantext::Line kind = cantext::parse(line, fr);
    if (kind == cantext::COMMENT) {
      // a new power-up: the clock starts again and nothing is known yet, as on the device
      if (strstr(line, "power-up")) { speed = rpm = -1; selector = 0; gear = 0; lastSpeedAt = -1; }
      continue;
    }
    if (kind == cantext::MALFORMED) { malformed++; continue; }
    frames++;
    if (fr.extended) continue;
    bool changed = false;
    float v;
    switch (broadcast(fr.id, fr.data, fr.len, v)) {
      case BC_SPEED:
        nSpeed++;
        // the log holds changes only: the speed held since the last frame, over that time
        if (lastSpeedAt >= 0 && fr.seconds > lastSpeedAt && fr.seconds - lastSpeedAt < 60) km += speed * (fr.seconds - lastSpeedAt) / 3600.;
        lastSpeedAt = fr.seconds;
        changed = v != speed;
        speed = v;
        if (v > maxSpeed) maxSpeed = v;
        break;
      case BC_RPM:
        nRpm++;
        changed = v != rpm;
        rpm = v;
        if (v > maxRpm) maxRpm = v;
        break;
      default:
        if (fr.id == ID_SPEED) badSpeed++;
        if (fr.id == ID_RPM) badRpm++;
        break;
    }
    char sel;
    uint8_t g;
    if (shifter(fr.id, fr.data, fr.len, sel, g)) {
      nShift++;
      if (sel && sel != selector) {
        selector = sel;
        changed = true;
        if (!strchr(seen, sel) && strlen(seen) < sizeof seen - 1) seen[strlen(seen)] = sel;
      }
      if (g && g != gear) { gear = g; changed = true; }
    }
    if (changed) {
      char s[8] = "", r[8] = "";
      if (speed >= 0) snprintf(s, sizeof s, "%.0f", speed);
      if (rpm >= 0) snprintf(r, sizeof r, "%.0f", rpm);
      printf("%.3f,%s,%s,%c,%u\n", fr.seconds, s, r, selector ? selector : ' ', gear);
    }
  }
  fclose(f);
  fprintf(stderr, "%ld frames, %ld malformed lines\n", frames, malformed);
  fprintf(stderr, "speed (3D0): %ld frames, %ld not decoded, max %.0f km/h, %.2f km\n", nSpeed, badSpeed, maxSpeed, km);
  fprintf(stderr, "rpm (2C4): %ld frames, %ld not decoded, max %.0f rpm\n", nRpm, badRpm, maxRpm);
  fprintf(stderr, "lever and gear (2D0): %ld frames, positions seen: %s\n", nShift, seen);
  return malformed || !(nSpeed + nRpm + nShift) ? 1 : 0;
}
