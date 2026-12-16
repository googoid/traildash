// EcoFlow Delta 2 power station over BLE: charge level and charging power (power screen).
// The ESP32 is the BLE central here (the iPhone link in ble.cpp stays a peripheral).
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
#include "config.h"
#include "ecoflow_proto.h"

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
  efproto::State live;
  efproto::Charge advertised;
  uint32_t advMs = 0;      // last sighting, even if it had no charge field
  char sn[17] = {0};       // serial of the unit
  int encType = -1;        // advertised encryption type (-1 = not advertised)

  float charge(uint32_t now) const {
    if (live.emsSoc.fresh(now, EF_STALE_MS)) return live.emsSoc.percent;
    if (live.pdSoc.fresh(now, EF_STALE_MS)) return live.pdSoc.percent;
    return advertised.fresh(now, 120000) ? advertised.percent : -1;
  }

  bool observe(const efproto::Advert& a, uint32_t now) {
    if (state != EF_SEARCHING && state != EF_FAILED) return false;
    if (strcmp(sn, a.sn)) {
      *this = Data{};
      memcpy(sn, a.sn, sizeof sn);
    }
    encType = a.encType;
    advMs = now;
    if (a.soc >= 0) advertised = {(float)a.soc, now};
    return true;
  }

  void endSession(const char* failure) {
    live = {};
    state = failure ? EF_FAILED : EF_SEARCHING;
    note = failure;
  }
};

// Call after blelink::begin() (NimBLE initialised). Starts a background task.
void begin();
Data latest();
// Diagnostics text for /incl/ecoflow.txt, like obd::takeLog.
size_t takeLog(char* out, size_t size);
// Serial 'e': state and the raw heartbeats.
void printStatus();

}  // namespace ecoflow
