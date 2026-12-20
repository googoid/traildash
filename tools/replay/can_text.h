// One line of /incl/can.txt (listen-only bus log, src/obd.cpp): "seconds ID len data".
// Host only: the capture replay tool and its test.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cantext {

struct Frame {
  double seconds = 0;
  uint32_t id = 0;
  bool extended = false;   // written with 8 hex digits
  int len = 0;
  uint8_t data[8] = {};
};

enum Line { FRAME, COMMENT, MALFORMED };

// COMMENT: empty, or starting with '#'.
inline Line parse(const char* line, Frame& f) {
  while (*line == ' ' || *line == '\t') line++;
  if (!*line || *line == '#' || *line == '\r' || *line == '\n') return COMMENT;
  char id[16];
  int used = 0;
  unsigned len = 0;
  if (sscanf(line, "%lf %15s %u%n", &f.seconds, id, &len, &used) != 3 || len > 8) return MALFORMED;
  const size_t digits = strlen(id);
  if ((digits != 3 && digits != 8) || strspn(id, "0123456789ABCDEFabcdef") != digits) return MALFORMED;
  f.id = (uint32_t)strtoul(id, nullptr, 16);
  f.extended = digits == 8;
  f.len = (int)len;
  const char* p = line + used;
  for (unsigned i = 0; i < len; i++) {
    unsigned byte;
    int n = 0;
    if (sscanf(p, " %2x%n", &byte, &n) != 1) return MALFORMED;
    f.data[i] = (uint8_t)byte;
    p += n;
  }
  while (*p == ' ' || *p == '\r' || *p == '\n') p++;
  return *p ? MALFORMED : FRAME;
}

}  // namespace cantext
