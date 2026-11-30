// EcoFlow Delta 2 power station over BLE: charge level and charging power (power screen).
// The ESP32 is the BLE central, like for the OBD adapter (obd.cpp). The scan is shared:
// obd.cpp's scan callback hands every advertisement to onAdvert().
//
// The charge level is in the Delta 2's advertisement, so it shows without connecting.
// Power and times need a connection. Plain firmware sends them as is; encrypted firmware
// (advertised encryption type 7) needs the handshake and a login with the EcoFlow account's
// user ID (config.txt: ecoflow_user). Without that ID only the advertised level is shown,
// and TrailDash never connects (which leaves the unit's single connection to the EcoFlow app).
// Frames and fields: ecoflow_proto.h.
#pragma once
#include <stdint.h>
#include <stddef.h>

class NimBLEAdvertisedDevice;

namespace ecoflow {

enum State : uint8_t {
  EF_SEARCHING = 0,   // not connected (nothing seen, or level from the advertisement only)
  EF_CONNECTING,      // BLE connect + service discovery
  EF_WAITING,         // connected: handshake / login, or waiting for the first heartbeat
  EF_LIVE,            // heartbeats arriving
  EF_FAILED,          // connection gave up (see note); retried later
};

struct Data {
  State state = EF_SEARCHING;
  const char* note = nullptr;   // why it isn't live (short, upper case), null = nothing to say
  float soc = -1;          // %, from the heartbeats, < 0 = unknown
  int inW = -1, outW = -1; // total input (charging) / output power, W
  int acInW = -1, dcInW = -1;   // input split: AC charger / XT60 (car charger, solar)
  int minToFull = -1, minToEmpty = -1;
  int chargeLimit = -1;    // %
  uint32_t pdMs = 0;       // millis() of the last PD heartbeat (soc, watts), 0 = never
  uint32_t emsMs = 0;      // same for the EMS heartbeat (times, limit)
  int advSoc = -1;         // charge level from the advertisement
  uint32_t advMs = 0;      // when it was seen
  char sn[17] = {0};       // serial of the unit
  int encType = -1;        // advertised encryption type (-1 = not advertised)
};

// Call after obd::begin() (NimBLE initialised). Starts a background task.
void begin();
Data latest();
// From the shared scan callback (NimBLE host task).
void onAdvert(const NimBLEAdvertisedDevice* d);
// Diagnostics text for /incl/ecoflow.txt, like obd::takeLog.
size_t takeLog(char* out, size_t size);
// Serial 'e': state and the raw heartbeats.
void printStatus();

}  // namespace ecoflow
