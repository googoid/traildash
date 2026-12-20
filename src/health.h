// What went wrong at start-up, and how much room is left while running.
// Pure C++ (tools/test/health_test.cpp); main.cpp fills it in.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace health {

// ---------------------------------------------------------------- start-up
enum Part : uint8_t {
  P_STRIPS,        // internal DMA strip buffers
  P_UI_BUFFERS,    // background images in PSRAM
  P_DISPLAY,       // RGB panel
  P_BLE,           // Bluetooth stack
  P_IMU_QUEUE,     // remote IMU sample queue
  P_TASK_RENDER, P_TASK_SENSORS, P_TASK_SD, P_TASK_CONSOLE, P_TASK_OBD,
  PART_COUNT
};

class Boot {
 public:
  void fail(Part p) { mask |= 1u << p; }
  bool failed(Part p) const { return mask >> p & 1; }
  bool any() const { return mask != 0; }
  // Without any of these there is nothing to draw with: the render task isn't started
  // (it would draw through null buffers), the rest keeps running and the buzzer says so.
  bool canRender() const { return !failed(P_STRIPS) && !failed(P_UI_BUFFERS) && !failed(P_DISPLAY) && !failed(P_TASK_RENDER); }
  // No touch, alarm or trips without the sensor task: start again (the screen says why first).
  bool mustRestart() const { return failed(P_TASK_SENSORS); }
  // What stays on the screen, the most serious first; null = nothing to show.
  const char* note() const {
    return failed(P_TASK_SENSORS) ? "START-UP FAILED"
         : failed(P_BLE)          ? "BLUETOOTH FAILED"
         : failed(P_IMU_QUEUE)    ? "NO SENSOR MEMORY"
         : failed(P_TASK_SD)      ? "SD CARD TASK FAILED"
         : failed(P_TASK_OBD)     ? "OBD TASK FAILED" : nullptr;
  }
  // All of them by name, for the serial log and obd.txt: "display, Bluetooth".
  size_t describe(char* out, size_t size) const {
    static const char* const name[PART_COUNT] = {"strip buffers", "UI buffers", "display", "Bluetooth", "IMU queue",
                                                 "render task", "sensor task", "SD task", "console task", "OBD task"};
    size_t n = 0;
    if (size) out[0] = 0;
    for (int p = 0; p < PART_COUNT; p++) {
      if (!failed((Part)p)) continue;
      const int k = snprintf(out + n, size - n, "%s%s", n ? ", " : "", name[p]);
      if (k < 0 || (size_t)k >= size - n) { out[n] = 0; break; }   // whole names only
      n += (size_t)k;
    }
    return n;
  }

 private:
  uint32_t mask = 0;
};

// ---------------------------------------------------------------- while running
enum Task : uint8_t { T_RENDER, T_SENSORS, T_SD, T_CONSOLE, T_OBD, TASK_COUNT };
constexpr uint32_t NONE = UINT32_MAX;       // no such task / not measured
constexpr uint32_t STACK_LOW = 512;         // bytes never used, below this is marked
constexpr uint32_t DMA_LOW = 4096;          // bytes of internal DMA memory free at the worst moment

struct Margins {
  uint32_t stackFree[TASK_COUNT] = {NONE, NONE, NONE, NONE, NONE};   // bytes of each stack never used
  uint32_t dmaFreeMin = NONE, dmaLargest = NONE;   // internal DMA memory: least ever free, largest block now
  uint32_t sensorTickMaxUs = 0;   // longest time between two sensor ticks (4000 when on time)
  uint32_t frameMaxMs = 0;        // slowest frame
  uint32_t sdLoopMaxMs = 0;       // longest pass of the SD task (its writes)
  uint32_t imuLost = 0, imuOverflow = 0;   // remote IMU samples lost on the air / dropped from the queue
  uint32_t canRxLost = 0;         // CAN frames the driver's queue had no room for
  uint32_t logDropped = 0;        // log lines and IMU records that didn't fit their buffers

  // Takes over whatever is worse in `now`. True when that is worth a new line in the log:
  // any room that shrank or count that grew, or a time at least a quarter longer than before
  // (they creep up by a few microseconds all the time).
  bool worsen(const Margins& now) {
    bool worse = false;
    auto low = [&](uint32_t& mine, uint32_t v) { if (v < mine) { mine = v; worse = true; } };
    auto high = [&](uint32_t& mine, uint32_t v) { if (v > mine) { mine = v; worse = true; } };
    auto time = [&](uint32_t& mine, uint32_t v) {
      if (v <= mine) return;
      if (v - mine >= mine / 4) worse = true;
      mine = v;
    };
    for (int t = 0; t < TASK_COUNT; t++) low(stackFree[t], now.stackFree[t]);
    low(dmaFreeMin, now.dmaFreeMin);
    low(dmaLargest, now.dmaLargest);
    time(sensorTickMaxUs, now.sensorTickMaxUs);
    time(frameMaxMs, now.frameMaxMs);
    time(sdLoopMaxMs, now.sdLoopMaxMs);
    high(imuLost, now.imuLost);
    high(imuOverflow, now.imuOverflow);
    high(canRxLost, now.canRxLost);
    high(logDropped, now.logDropped);
    return worse;
  }

  bool low() const {
    for (uint32_t s : stackFree) if (s < STACK_LOW) return true;
    return dmaFreeMin < DMA_LOW;
  }

  // One line: "[health] stack free: render 2140, ... B; DMA ...".
  size_t format(char* out, size_t size) const {
    static const char* const name[TASK_COUNT] = {"render", "sensors", "sd", "console", "obd"};
    size_t n = 0;
    auto add = [&](const char* fmt, auto... a) {
      if (n >= size) return;
      const int k = snprintf(out + n, size - n, fmt, a...);
      if (k > 0) n += (size_t)k < size - n ? (size_t)k : size - n - 1;
    };
    add("[health]%s stack free:", low() ? " LOW" : "");
    bool first = true;
    for (int t = 0; t < TASK_COUNT; t++) {
      if (stackFree[t] == NONE) continue;
      add("%s %s %lu", first ? "" : ",", name[t], (unsigned long)stackFree[t]);
      first = false;
    }
    add("%s", " B");
    if (dmaFreeMin != NONE) add("; DMA free min %lu B, largest block %lu B", (unsigned long)dmaFreeMin, (unsigned long)dmaLargest);
    add("; longest sensor tick %.1f ms, frame %lu ms, SD pass %lu ms", sensorTickMaxUs * 1e-3, (unsigned long)frameMaxMs,
        (unsigned long)sdLoopMaxMs);
    add("; lost: IMU samples %lu, IMU queue %lu, CAN frames %lu, log lines %lu\n", (unsigned long)imuLost,
        (unsigned long)imuOverflow, (unsigned long)canRxLost, (unsigned long)logDropped);
    return n;
  }
};

}  // namespace health
