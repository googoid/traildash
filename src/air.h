// Air bag pressures from the air/ firmware (XIAO ESP32-C6 + two sensors) connected over BLE.
// It writes raw voltages to a characteristic in ble.cpp; here they become pressures, with the
// calibration from the settings. Protocol: shared/air_link.h.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "air_link.h"
#include "pressure.h"

namespace air {

// BLE host task (ble.cpp)
void onPacket(const uint8_t* p, size_t n, uint16_t conn);
void onDisconnect(uint16_t conn);
bool isAirConn(uint16_t conn);

bool connected();               // BLE link is up

struct Data {
  bool live = false;            // link up and the last packet is recent; otherwise ignore the rest
  AirStatus status[AIR_LINK_CHANNELS] = {AIR_NO_SUPPLY, AIR_NO_SUPPLY};   // left, right
  bool steady[AIR_LINK_CHANNELS] = {false, false};                        // settled enough to calibrate
  float psi[AIR_LINK_CHANNELS] = {0, 0};                                  // valid while status is AIR_OK
  float mv[AIR_LINK_CHANNELS] = {0, 0};                                   // smoothed
  uint16_t supplyMv = 0;
  uint32_t packets = 0, lost = 0;
  bool ok(int i) const { return live && status[i] == AIR_OK; }
};
Data latest();

// Calibration, one side at a time (0 = left, 1 = right). Stored with the settings (config.txt).
// Anything but CAL_OK changes nothing. Any task.
enum CalResult : uint8_t { CAL_NONE, CAL_OK, CAL_NO_READING, CAL_UNSTEADY, CAL_OUT_OF_RANGE, CAL_BAD_COMMAND };
CalResult setZero(int side);                  // the bag is open to the air now
CalResult setGauge(int side, float psi);      // a trusted gauge shows this now
CalResult resetCal(int side);
// What the last calibration did, for a toast; null if nothing new.
const char* takeNotice();

// Phone app (characteristic in ble.h): status as "key=value" lines, and
// "zero=left" | "gauge=left:30.5" | "reset=left" (or right).
size_t formatStatus(char* out, size_t size);
void phoneCommand(const char* text);

}  // namespace air
