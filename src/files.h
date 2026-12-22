// The SD card's files for the phone app (ios/TrailDashLink/FileBrowser.swift), over BLE: list a
// folder, download a file, upload one, make a folder, delete a file or a folder (with what's in it).
//
// One request at a time, from the paired phone only (it proved the pairing key, like a firmware
// update). The BLE host task takes the requests and the upload data; the card is read and written
// by the SD task alone (poll), a bounded piece per pass, so the drive log keeps going meanwhile.
//
// Two characteristics in the phone's service (ble.h FILES_CHAR_UUID, FILES_DATA_CHAR_UUID):
//   control  write  a request, paths relative to the card's root ("" = the root, "incl/logs"),
//                   '/'-separated, no "." or ".." parts:
//              OP_LIST   + path                    the folder's entries, sent like a file:
//                                                  "d\t0\t<name>\n" (folder), "f\t<bytes>\t<name>\n"
//              OP_READ   + u32 offset + path       the file, from offset
//              OP_WRITE  + u32 size + path         upload; replaces the file once all of it is on
//                                                  the card (until then it is a temporary file)
//              OP_MKDIR  + path
//              OP_DELETE + path                    a file or an empty folder
//              OP_DELETE_ALL + path                a file, or a folder with everything in it. Runs
//                                                  a piece per pass, in state WORKING with offset =
//                                                  files and folders removed so far (notified about
//                                                  every DELETE_NOTE_MS). Stopped or failed halfway,
//                                                  what was removed stays removed.
//              OP_ACK    + u32 offset              download: the phone has every byte before offset
//                                                  (also written without response)
//              OP_ABORT                            stop the request, forget a failure
//            A new request from the same phone replaces the one under way.
//            read / notify  the status, STATUS_LEN bytes, little-endian:
//              u8 version (=1), u8 State, u8 Error, u8 flags, u32 offset, u32 size
//            Download: offset = bytes sent. Upload: offset = bytes on the card, notified every
//            ACK_BYTES; with FLAG_RESEND a packet didn't fit (lost, early, or no room): continue
//            from offset (the device ignores what it already has).
//   data     notify: u32 offset + bytes of a download (or listing). Never more than WINDOW bytes
//            past the phone's last OP_ACK.
//            write without response: u32 offset + bytes of an upload. Only the packet that starts
//            where the last one ended is taken; the phone stays within WINDOW of the status offset.
//
// The file the drive log is being written to can be read, but not replaced or deleted (nor the
// folders it is in).
//
// This file is pure C++ (no Arduino): tools/test/files_test.cpp runs it on the PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace files {

constexpr uint8_t VERSION = 1;
constexpr size_t STATUS_LEN = 12, DATA_HDR = 4;
constexpr size_t MAX_PATH = 120;            // bytes of a path in a request
constexpr size_t MAX_PACKET = 512;          // data notification payload, header included
constexpr uint32_t WINDOW = 24 * 1024;      // bytes either side may have in flight
constexpr uint32_t BUF_LEN = 64 * 1024;     // PSRAM: the upload ring (> WINDOW), a listing, read chunks
constexpr uint32_t ACK_BYTES = 4096;
constexpr uint32_t STALL_MS = 20000;        // nothing from the phone for this long: given up
constexpr uint32_t RESEND_MS = 300;         // at most one FLAG_RESEND per this
constexpr uint32_t DELETE_NOTE_MS = 1000;   // OP_DELETE_ALL: how often it says how far it got
constexpr size_t MAX_DEPTH_PATH = 1024;     // OP_DELETE_ALL: longest path it goes down to

enum : uint8_t {
  OP_LIST = 1, OP_READ = 2, OP_WRITE = 3, OP_MKDIR = 4, OP_DELETE = 5, OP_ACK = 6, OP_ABORT = 7, OP_DELETE_ALL = 8
};
enum : uint8_t { FLAG_RESEND = 1, FLAG_TRUNCATED = 2 };   // truncated: the listing didn't fit BUF_LEN
enum State : uint8_t {
  IDLE = 0,
  WORKING = 1,     // taken, the SD task starts it
  SENDING = 2,     // download or listing under way
  RECEIVING = 3,   // upload under way
  DONE = 4,        // stays until the next request or OP_ABORT
  FAILED = 5,      // see Error; the same
};
enum Error : uint8_t {
  ERR_NONE = 0,
  ERR_REQUEST = 1,     // malformed request or path
  ERR_NOT_PAIRED = 2,  // only a phone that proved the pairing key
  ERR_NO_CARD = 3,
  ERR_NOT_FOUND = 4,   // no such file or folder (or an upload's folder is missing)
  ERR_IS_DIR = 5,      // a folder where a file was meant
  ERR_NOT_DIR = 6,     // a file where a folder was meant
  ERR_IN_USE = 7,      // the device is writing that file (the drive log), or one in that folder
  ERR_NOT_EMPTY = 8,   // a folder with something in it can't be deleted
  ERR_EXISTS = 9,      // the folder to make is there already
  ERR_FULL = 10,       // not enough room on the card
  ERR_CARD = 11,       // reading or writing the card failed
  ERR_MEMORY = 12,
  ERR_STALLED = 13,
  ERR_LINK = 14,       // the phone disconnected
};

// What poll() needs from the device (tests stand in for it).
struct Link {
  // Largest data notification to this connection, header included (ATT MTU - 3), at most MAX_PACKET.
  virtual size_t packet(uint16_t conn) = 0;
  // Queue one data notification. False: no room now, try again later.
  virtual bool send(uint16_t conn, const uint8_t* p, size_t n) = 0;
  // The device has this file open for writing, or one in this folder (full path, as poll opens it).
  virtual bool inUse(const char* path) = 0;
  virtual uint64_t freeBytes() = 0;
  virtual ~Link() = default;
};

// ---- BLE host task
// A write to the control characteristic. `paired`: this connection proved the pairing key;
// `card`: an SD card is mounted. True: the status changed (notify it).
bool control(uint16_t conn, bool paired, bool card, const uint8_t* p, size_t n, uint32_t now);
enum Reply : uint8_t { QUIET = 0, CHANGED, RESEND };   // what to notify after an upload packet
Reply data(uint16_t conn, const uint8_t* p, size_t n, uint32_t now);
void onDisconnect(uint16_t conn);
size_t status(uint8_t out[STATUS_LEN], bool resend = false);

// ---- SD task
// Call often while busy() (every few ms), now and then otherwise. True: the status changed
// (notify it).
bool poll(uint32_t now, Link& link);

// ---- any task
bool busy();   // a request is under way: poll soon
uint16_t owner();   // the connection of the last request (0xFFFF: none)

}  // namespace files
