// Remote IMU (remote/ firmware: XIAO ESP32-C6 + MPU-6050/6500) connected over BLE.
// It writes batches of raw samples to a characteristic in ble.cpp; they are queued
// here and the sensor task feeds them to the tilt filter instead of the built-in IMU.
// Protocol: shared/imu_link.h.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "sensors.h"

namespace remote {

bool begin();                                     // allocate the queue (PSRAM)
bool ready();                                     // it worked

// BLE host task (ble.cpp)
void onPacket(const uint8_t* p, size_t n, uint16_t conn);
void onDisconnect(uint16_t conn);
bool isRemoteConn(uint16_t conn);

bool connected();                                 // BLE link is up
// Read link state and samples together so a reconnect between ticks is never missed.
struct Batch {
  int count;
  float dt;
  bool live;
  bool restarted;  // first batch after a new connection or stale interval
};
Batch take(ImuSample* out, int max);

// lost: samples missing by their numbers. gaps: packets that came REMOTE_GAP_MS or more after
// the one before (they come every 40 ms); maxGapMs: the longest wait on a connection.
struct Stats { uint32_t packets, samples, lost, overflow, gaps, maxGapMs; };
Stats stats();

}  // namespace remote
