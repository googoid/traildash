// Firmware update from the phone app (ios/TrailDashLink/FirmwareUpdate.swift), over BLE.
//
//  1. The app sends the image; it is collected in PSRAM (the screen shows the progress).
//  2. Complete and the SHA-256 right: the SD task writes it to the card (storage::stageUpdate)
//     and the device restarts.
//  3. At start-up, with the display still stopped, the image is copied from the card to the
//     spare app partition (ota_flash.cpp) and the device restarts into it.
//  4. The new firmware runs on trial: if it resets before it has shown frames for TRIAL_MS,
//     the bootloader goes back to the previous one.
//
// Flash is only written at start-up (the display must not run then, see board::displayPause),
// so an update needs the SD card. Only the paired phone may send one, and not while driving.
//
// Two characteristics in the phone's service (ble.h OTA_CHAR_UUID, OTA_DATA_CHAR_UUID):
//   control  write  OP_BEGIN + u32 size + 32-byte SHA-256 of the image | OP_FINISH | OP_ABORT
//            read / notify  the status, STATUS_LEN bytes, little-endian:
//              u8 version (=1), u8 State, u8 Error, u8 flags, u32 offset, u32 size
//            offset: image bytes taken so far. Notified every ACK_BYTES, on every change of
//            state, and with FLAG_RESEND when a data packet didn't fit there (lost or early
//            packet, or no room): the app continues from `offset`.
//   data     write without response: u32 offset + image bytes. Only the packet that starts at
//            the status offset is taken.
//
// This file is pure C++ (no Arduino): tools/test/ota_test.cpp runs it on the PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace ota {

constexpr uint8_t VERSION = 1;
constexpr size_t STATUS_LEN = 12, SHA_LEN = 32, DATA_HDR = 4;
constexpr uint32_t MAX_SIZE = 3u << 20;     // what PSRAM can spare next to the frame buffers
constexpr uint32_t ACK_BYTES = 4096;
constexpr uint32_t STALL_MS = 20000;        // no data for this long: given up
constexpr uint32_t RESEND_MS = 300;         // at most one FLAG_RESEND per this
constexpr uint32_t TRIAL_MS = 15000;        // a new firmware must run this long to be kept
constexpr float MOVING_KMH = 3;             // no update above this speed (the screen goes dark for it)

enum : uint8_t { OP_BEGIN = 1, OP_FINISH = 2, OP_ABORT = 3 };
enum : uint8_t { FLAG_RESEND = 1 };
enum State : uint8_t {
  IDLE = 0,
  RECEIVING = 1,
  VERIFYING = 2,   // all bytes here, checksum pending
  SAVING = 3,      // being written to the card
  STAGED = 4,      // on the card: restarting to install it
  FAILED = 5,      // see Error; stays until the next OP_BEGIN or OP_ABORT
};
enum Error : uint8_t {
  ERR_NONE = 0,
  ERR_REQUEST = 1,     // malformed, or OP_FINISH before the last byte
  ERR_NOT_PAIRED = 2,  // only a phone that proved the pairing key may update
  ERR_NO_CARD = 3,
  ERR_SIZE = 4,
  ERR_MEMORY = 5,
  ERR_MOVING = 6,
  ERR_STALLED = 7,
  ERR_CHECKSUM = 8,
  ERR_IMAGE = 9,       // not an ESP32 app image
  ERR_CARD = 10,       // writing it to the card failed
  ERR_ABORTED = 11,
  ERR_LINK = 12,       // the phone disconnected
  ERR_BUSY = 13,       // another connection is sending one
};

// ---- BLE host task
// A write to the control characteristic. `paired`: this connection proved the pairing key;
// `card`: an SD card is mounted. True: the status changed (notify it).
bool control(uint16_t conn, bool paired, bool card, const uint8_t* p, size_t n, uint32_t now);
enum Reply : uint8_t { QUIET = 0, PROGRESS, RESEND };   // what to notify after a data packet
Reply data(uint16_t conn, const uint8_t* p, size_t n, uint32_t now);
void onDisconnect(uint16_t conn);
size_t status(uint8_t out[STATUS_LEN], bool resend = false);

// ---- SD task
enum Step : uint8_t { STEP_NONE = 0, STEP_CHANGED, STEP_SAVE };
// Call regularly. STEP_CHANGED: notify the status. STEP_SAVE: the image is complete and
// verified - write image() to the card, then call saved().
Step poll(uint32_t now, bool moving);
const uint8_t* image(size_t& size, const uint8_t*& sha);   // valid from STEP_SAVE until saved()
void saved(bool ok);                                       // -> STAGED (restart now) or FAILED

// ---- any task
State state();
int percent();   // 0..100 received while an update is coming in, -1 otherwise

// ---- start-up, ota_flash.cpp (device only). Flash access: call while the display is stopped.
// The running firmware is new and still on trial (decided once, call first).
bool onTrial();
// Keep the firmware on trial for good.
bool confirm();
// Copy the image staged on the card to the spare app partition and make it the one to boot.
// True: restart now. False: nothing staged, or it failed (`failed` says which).
bool installStaged(bool& failed);

}  // namespace ota
