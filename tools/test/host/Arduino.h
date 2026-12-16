#pragma once
#include <cstdint>
#include <cstring>
#include "esp_heap_caps.h"

// Host tests run the sensor and BLE callbacks on one thread with a manual clock.
inline uint32_t testMs = 0;
inline uint32_t millis() { return testMs; }
inline void delay(uint32_t ms) { testMs += ms; }
using portMUX_TYPE = int;
constexpr int portMUX_INITIALIZER_UNLOCKED = 0;
inline void portENTER_CRITICAL(int*) {}
inline void portEXIT_CRITICAL(int*) {}
constexpr int INPUT = 0, OUTPUT = 1, LOW = 0;
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
struct TestSerial {
  void println(const char*) {}
  void write(const uint8_t*, size_t) {}
  template <typename... Args> void printf(const char*, Args...) {}
};
inline TestSerial Serial;
