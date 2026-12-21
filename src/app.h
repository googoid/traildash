// What main.cpp's tasks share with the serial console (console.cpp).
#pragma once
#include <atomic>
#include <stdint.h>
#include "health.h"
#include "vehicle.h"

namespace app {

// Switches and counters that tasks hand each other one at a time.
struct Switches {
  std::atomic<bool> debug{false};
  std::atomic<float> fps{0};
  std::atomic<bool> testPattern{false};
  std::atomic<bool> fbCheck{false};
};
extern Switches sw;

// The vehicle state as the sensor task last published it (vehicle.h).
extern Published<Vehicle> vehicle;

// What the sensor task would otherwise print itself. It must never wait for the serial port
// (a log file being printed holds it for seconds), so it leaves this for the console task.
struct TiltStatus {
  bool live = false;      // the remote IMU is sending
  uint32_t streams = 0;   // counts every start and loss of its data
  bool bump = false;      // the last sample was rejected as a bump
  float acc[3] = {};      // filtered acceleration in the sensor's frame, g
};
extern Published<TiltStatus> tiltStatus;
// A menu action the sensor task ran: its number and how long the button was held (ms).
// False: none since the last call.
bool takeMenuAction(int& action, uint32_t& heldMs);

// What changes the sensor task's state is handed over here and done on its next control
// tick, like the phone app's actions.
enum : uint32_t { DO_LEVEL = 1, DO_RESET_PEAKS = 2, DO_RESET_TRIP = 4, DO_RESET_TRIP_B = 8 };
void ask(uint32_t what);
void showScreen(int screen);

void openPairing();       // for the next minute (also the menu's PAIRING)
void printBootMarks();    // when each start-up stage finished
health::Margins sampleMargins();
const health::Boot& startUp();
bool imuRecording(uint32_t& recordsDropped);
uint32_t driveLogNo();    // number of the newest drive log file

}  // namespace app

namespace console {
// Low priority, away from the sensor task: printing a log file from the card takes seconds,
// and reading a number waits for the rest of the line.
void task(void*);
}
