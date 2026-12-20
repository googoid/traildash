// Start-up failures and running margins (src/health.h).
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "health.h"

using namespace health;

int main() {
  // ---- start-up: what each failure means
  Boot ok;
  char text[160];
  assert(!ok.any() && ok.canRender() && !ok.mustRestart() && !ok.note() && ok.describe(text, sizeof text) == 0 && !text[0]);
  for (Part p : {P_STRIPS, P_UI_BUFFERS, P_DISPLAY, P_TASK_RENDER}) {   // nothing to draw with: no render task, no restart
    Boot b;
    b.fail(p);
    assert(!b.canRender() && !b.mustRestart() && !b.note());
  }
  for (Part p : {P_BLE, P_IMU_QUEUE, P_TASK_SD, P_TASK_OBD}) {          // the screen works and says what is missing
    Boot b;
    b.fail(p);
    assert(b.canRender() && !b.mustRestart() && b.note() && strlen(b.note()) <= 24);
  }
  Boot console;
  console.fail(P_TASK_CONSOLE);                                   // only the serial commands are gone
  assert(console.canRender() && !console.mustRestart() && !console.note() && console.any());
  Boot sensors;
  sensors.fail(P_TASK_SD);
  sensors.fail(P_TASK_SENSORS);
  sensors.fail(P_BLE);
  assert(sensors.mustRestart() && !strcmp(sensors.note(), "START-UP FAILED"));   // the worst one is shown
  assert(sensors.describe(text, sizeof text) && !strcmp(text, "Bluetooth, sensor task, SD task"));
  Boot all;
  for (int p = 0; p < PART_COUNT; p++) all.fail((Part)p);
  char small[20];
  const size_t n = all.describe(small, sizeof small);            // never past the buffer, whole names only
  assert(n < sizeof small && strlen(small) == n && !strcmp(small, "strip buffers"));
  assert(all.describe(text, sizeof text) == strlen(text) && strstr(text, "OBD task"));

  // ---- margins: only what got worse is worth a line
  Margins worst;
  Margins now;
  now.stackFree[T_RENDER] = 3000; now.stackFree[T_SENSORS] = 2000; now.stackFree[T_SD] = 1500;
  now.dmaFreeMin = 20000; now.dmaLargest = 12000;
  now.sensorTickMaxUs = 4100; now.frameMaxMs = 30; now.sdLoopMaxMs = 40;
  assert(worst.worsen(now));           // the first sample
  assert(!worst.worsen(now));          // the same again
  now.stackFree[T_RENDER] = 3100;      // more room than the worst seen: not news
  now.dmaLargest = 15000;
  now.frameMaxMs = 25;
  assert(!worst.worsen(now) && worst.stackFree[T_RENDER] == 3000 && worst.dmaLargest == 12000 && worst.frameMaxMs == 30);
  now.sensorTickMaxUs = 4300;          // a little longer: remembered, not reported
  assert(!worst.worsen(now) && worst.sensorTickMaxUs == 4300);
  now.sensorTickMaxUs = 9000;          // a stall is
  assert(worst.worsen(now) && worst.sensorTickMaxUs == 9000);
  now.stackFree[T_SD] = 1499;
  assert(worst.worsen(now) && worst.stackFree[T_SD] == 1499);
  now.canRxLost = 3;
  assert(worst.worsen(now) && !worst.worsen(now));
  now.imuOverflow = 1;
  assert(worst.worsen(now));
  now.sdLoopMaxMs = 400;
  assert(worst.worsen(now) && worst.sdLoopMaxMs == 400);
  assert(!worst.low());

  char line[400];
  size_t len = worst.format(line, sizeof line);
  assert(len == strlen(line) && line[len - 1] == '\n');
  assert(!strcmp(line, "[health] stack free: render 3000, sensors 2000, sd 1499 B; DMA free min 20000 B, largest block 12000 B; "
                       "longest sensor tick 9.0 ms, frame 30 ms, SD pass 400 ms; "
                       "lost: IMU samples 0, IMU queue 1, CAN frames 3, log lines 0\n"));
  now.stackFree[T_OBD] = 300;          // nearly through its stack
  assert(worst.worsen(now) && worst.low());
  len = worst.format(line, sizeof line);
  assert(strstr(line, "[health] LOW stack free:") && strstr(line, "obd 300 B"));
  Margins dma = worst;
  dma.stackFree[T_OBD] = 4000;
  dma.dmaFreeMin = 4095;
  assert(dma.low());
  char tiny[32];                        // cut off, never overrun
  len = worst.format(tiny, sizeof tiny);
  assert(len < sizeof tiny && strlen(tiny) == len);
  puts("health tests passed");
}
