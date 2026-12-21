// The drive log (/incl/logs/NNNNN.csv): its columns, each with its name and how its cell is
// written, in one table, so the header and the rows can't drift apart.
// Pure C++ (no Arduino): tools/test/ui_state_test.cpp checks it on the PC.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "air.h"
#include "obd.h"
#include "vehicle.h"

namespace drivelog {

// What one row is written from. A value that isn't there (no sensor, a stale OBD reading)
// leaves its cell empty.
struct Row {
  uint32_t nowMs = 0;   // millis(): the row's time, and what the OBD readings' age is measured from
  Vehicle v;
  obd::Data obd;
  air::Data air;
};

// Both return the length written (the text is cut at size - 1 if it doesn't fit).
size_t header(char* out, size_t size);
size_t row(char* out, size_t size, const Row& r);

}  // namespace drivelog
