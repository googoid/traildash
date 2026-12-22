// BLE link to the iPhone app (ios/TrailDashLink): the phone connects as a central
// and writes GPS speed + course to one characteristic, about once per second.
#pragma once
#include <stdint.h>
#include "tilt.h"

// Shared with the iOS app — keep in sync with ios/TrailDashLink/NavProtocol.swift
// (tools/test/protocol_test.cpp compares the UUIDs and numbers of this link with the app's)
#define NAV_SERVICE_UUID "CCCF9685-6127-47E1-9884-2E68EF1D44A3"
#define NAV_CHAR_UUID    "1CCA3ED6-DCF2-4A66-A435-AB5016547E5A"

// Settings (same service). Text, "key=value" lines, '\n'-separated:
//   read   "v=1", device status (card, sensor, level, leveling: 0/1, read-only),
//          level_result=idle|running|applied|interrupted|timeout|moving|bad_axis (last attempt,
//          read-only),
//          "odo=<km>" (total distance, 0.1 km; left out until the device has read its card),
//          sd_error=0|1 (config load or SD write failed since boot, read-only),
//          "fw=<git revision>" (read-only),
//          then app settings in config.txt syntax
//          (settings::formatCompact)
//   write  only the app settings above (can_listen, ecoflow_user and air_* stay local),
//          e.g. "backlight=60\n", clamped like config.txt,
//          applied at once and saved to config.txt (with an SD card). Read again to
//          see the values in effect. "odo=<km>" sets the total distance (state file,
//          not config.txt), e.g. to add a drive it missed.
#define CFG_CHAR_UUID    "1219E800-95D4-4A08-9572-1D76DCB4B1FF"
#define CFG_PROTO_VER    1
// level_result as the app reads it (ios: LevelAttempt in DeviceConfig.swift)
inline const char* levelResultName(tilt::LevelState s) {
  return s == tilt::LevelState::Running ? "running"
       : s == tilt::LevelState::Applied ? "applied"
       : s == tilt::LevelState::Interrupted ? "interrupted"
       : s == tilt::LevelState::TimedOut ? "timeout"
       : s == tilt::LevelState::Moving ? "moving"
       : s == tilt::LevelState::BadAxis ? "bad_axis" : "idle";
}
#define CFG_MAX_LEN      384
// Actions: write one byte. The device confirms with a toast on its screen.
#define CTRL_CHAR_UUID   "CA5380E5-BE5F-4B00-8875-DB58900DAEAC"
enum : uint8_t { CMD_NONE = 0, CMD_SET_LEVEL = 1, CMD_RESET_PEAKS = 2, CMD_RESET_TRIP = 3, CMD_RESET_TRIP_B = 4 };

// Air bag sensors: live values and calibration. Text, see air.h (air::formatStatus, phoneCommand).
//   read   "key=value" lines; "result" is what the last write did
//   write  "zero=left" | "gauge=left:30.5" | "reset=left" (or right). The display shows a toast too.
#define AIR_CAL_CHAR_UUID "BD029371-53E2-4204-A044-DA9E16BE82E3"

// Pairing (same service): who may use the link, see pairing.h. Firmware without it is open.
// Once a phone is paired, everything above is refused until the connection has proved the
// key: writes are ignored, the settings read is just "v=1", "locked=1" and "fw=...".
#define PAIR_CHAR_UUID   "5B26432F-97D8-4C71-9645-ABDCC3569827"

// Firmware update (same service), see ota.h: control (write, read, notify) and data (write
// without response). Only for a phone that proved the pairing key.
#define OTA_CHAR_UUID      "6DB4507A-0251-46F6-A1DD-95A788BD1851"
#define OTA_DATA_CHAR_UUID "76ECE8B6-E73F-4D05-9022-9FC0A1B38323"

// SD card files (same service), see files.h: control (write, write without response, read,
// notify) and data (write without response, notify). Only for a phone that proved the pairing key.
#define FILES_CHAR_UUID      "DD73CC49-4972-493A-9929-2C9DE727D10F"
#define FILES_DATA_CHAR_UUID "8099FA5D-253B-4C25-8E60-F8424A58437C"

// Odometer (same service): read or notify, "odo=<km>\n" as in the settings. Notified to a
// subscribed, authorized phone when the value moved (odo_notify.h), so the app has the km of
// the end of the drive without asking.
#define ODO_CHAR_UUID      "3FF3E0FA-ED3A-45C7-BF99-70680BF4F078"

// Packet v1, little-endian, 10 bytes:
//   u8  version (=1)
//   u8  flags        bit0 speed valid, bit1 course valid
//   u16 speed        0.01 m/s
//   u16 speedAcc     0.01 m/s (0xFFFF = unknown)
//   u16 course       0.01 deg, 0 = north, clockwise
//   u16 courseAcc    0.01 deg (0xFFFF = unknown)
#define NAV_FLAG_SPEED  0x01
#define NAV_FLAG_COURSE 0x02

struct NavFix {
  bool  speedValid = false, courseValid = false;
  float speedMs = 0;       // m/s
  float speedAccMs = -1;   // m/s, <0 = unknown
  float courseDeg = 0;     // 0..360
  float courseAccDeg = -1; // deg, <0 = unknown
  uint32_t rxMs = 0;       // millis() when received
  uint32_t seq = 0;        // increments with every packet
};

namespace blelink {
// Call during setup, BEFORE the RGB display starts (BT init reads/writes NVS flash).
bool begin();
bool connected();
NavFix latest();   // copy of the most recent packet (seq == 0: none yet)
// Phone app actions (CMD_*): the last one requested, cleared by taking it.
uint8_t takeCommand();
// Device status reported with the settings (call regularly).
void setStatus(bool card, bool sensor, bool levelSet, tilt::LevelState level);
// Total distance: reported with the settings (call regularly) ...
void setOdo(double km);
// ... and a new value the app wrote ("odo=<km>"): true once per write.
bool takeOdo(double& km);
// Tell a subscribed phone the odometer when it moved. Call now and then from a task that may
// wait for the BLE host (not the sensor task).
void odoTick(uint32_t now);
// Firmware update: notify the phone of the status (ota::status) after it changed.
void otaNotify(bool resend = false);
// SD card files (files.h): run the request under way. SD task only; true while one is
// (call again in a few ms).
bool filesPoll(uint32_t now);
}
