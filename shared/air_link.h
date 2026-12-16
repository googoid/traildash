// Air bag pressure link: XIAO ESP32-C6 + two pressure sensors (air/) -> TrailDash (src/).
// Shared by both firmwares — change it in one place only.
//
// Works like the remote IMU link (imu_link.h): the XIAO is the BLE central, finds TrailDash
// by its advertised NAV service, connects, and writes one packet without response to
// AIR_CHAR_UUID twice a second. It sends voltages only: pressure, faults and the calibration
// are TrailDash's job (src/pressure.h, src/air.h).
#pragma once
#include <stdint.h>

// What TrailDash advertises (= NAV_SERVICE_UUID in src/ble.h); the XIAO scans for it.
#define AIR_LINK_ADV_UUID "CCCF9685-6127-47E1-9884-2E68EF1D44A3"
// Service + characteristic the XIAO writes to (not advertised, found after connecting).
#define AIR_SERVICE_UUID "B41D2C0A-6E0F-4C53-9D0B-7A52E3C8F601"
#define AIR_CHAR_UUID    "B41D2C0B-6E0F-4C53-9D0B-7A52E3C8F601"

// Packet v2, little-endian, 10 bytes:
//   u8  version (=2)
//   u8  channels (=2)
//   u16 seq          packet number (wraps; gaps = lost packets)
//   u16 supplyMv     sensor supply
//   2 x u16 mv       sensor output, left then right
// Voltages are what the sensor puts out, before the divider, not averaged over time.
#define AIR_LINK_VERSION   2
#define AIR_LINK_CHANNELS  2
#define AIR_LINK_HDR       6
#define AIR_LINK_SIZE      (AIR_LINK_HDR + AIR_LINK_CHANNELS * 2)
#define AIR_LINK_MAX_MV    7000     // 3.3 V at the pin, doubled by the divider: more is not a reading

inline void airLinkPack(uint8_t* out, uint16_t seq, uint16_t supplyMv, const uint16_t* mv) {
  auto put = [&](int at, uint16_t v) { out[at] = v & 0xFF; out[at + 1] = v >> 8; };
  out[0] = AIR_LINK_VERSION;
  out[1] = AIR_LINK_CHANNELS;
  put(2, seq);
  put(4, supplyMv);
  for (int i = 0; i < AIR_LINK_CHANNELS; i++) put(AIR_LINK_HDR + 2 * i, mv[i]);
}
