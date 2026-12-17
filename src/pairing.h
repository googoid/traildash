// Who may use the BLE link. The link itself is unencrypted and its UUIDs are public, so
// without this anyone in range could change settings, reset trips or feed fake sensor data.
//
// Pairing takes a physical action on the device: hold the AIR screen for 2 s (or serial 'w').
// For the next minute
//   - the phone app may enroll: it sends a random 16-byte key, kept by both sides;
//   - the remote IMU and the air pressure board are remembered by their Bluetooth address
//     (the first one of each kind that sends data).
// From then on a phone has to prove it holds the key on every connection (HMAC-SHA256 of a
// fresh nonce: the key itself is only on the air while enrolling), and sensor data from any
// other address is refused. Until something is paired the link stays open, as it always was.
//
// The pairing is kept on the SD card (/incl/link_a|b.txt); without a card it lasts until
// power-off. To start over: serial 'W', or delete those two files.
//
// Pure C++ (no Arduino, own SHA-256): tools/test/pairing_test.cpp runs it on the PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace pairing {

constexpr size_t KEY_LEN = 16, NONCE_LEN = 16, PROOF_LEN = 32, ADDR_LEN = 6;
constexpr uint32_t WINDOW_MS = 60000;

enum Sensor : uint8_t { SENSOR_IMU = 0, SENSOR_AIR = 1, SENSOR_COUNT = 2 };

// Pairing characteristic (see ble.h PAIR_CHAR_UUID).
//   read   u8 version (=1), u8 flags, 16-byte nonce of this connection
//   write  OP_ENROLL + 16-byte key   accepted while the pairing window is open
//          OP_PROVE + 32 bytes       HMAC-SHA256(key, nonce)
//   Read again to see what the write did (FLAG_AUTHORIZED).
constexpr uint8_t VERSION = 1;
constexpr size_t STATUS_LEN = 2 + NONCE_LEN;
enum : uint8_t { OP_ENROLL = 1, OP_PROVE = 2 };
enum : uint8_t {
  FLAG_PAIRED = 1,       // a phone key is set: unproven connections are refused
  FLAG_WINDOW = 2,       // the pairing window is open
  FLAG_AUTHORIZED = 4,   // this connection may use the link
  FLAG_IMU = 8,          // the remote IMU is pinned to an address
  FLAG_AIR = 16,         // the air pressure board is
};

// What is kept on the card.
struct Store {
  bool hasKey = false;
  uint8_t key[KEY_LEN] = {};
  bool hasSensor[SENSOR_COUNT] = {};
  uint8_t sensor[SENSOR_COUNT][ADDR_LEN] = {};
};
size_t format(const Store& s, char* out, size_t size);   // "key=<hex>\nimu=<hex>\nair=<hex>\n"
bool parse(const char* text, Store& s);                  // false: malformed (s is left empty)

// Start-up: nothing is accepted until the stored pairing is loaded (an empty Store if none).
void load(const Store& s);
bool ready();

void openWindow(uint32_t now);
bool windowOpen(uint32_t now);
void forget();   // unpair everything: the link is open again

// BLE host task
void onConnect(uint16_t conn, const uint8_t nonce[NONCE_LEN]);
void onDisconnect(uint16_t conn);
size_t status(uint16_t conn, uint32_t now, uint8_t out[STATUS_LEN]);
bool write(uint16_t conn, const uint8_t* p, size_t n, uint32_t now);   // true: the connection is authorized now
bool phoneAllowed(uint16_t conn);
// Data from a sensor at this address. `otherConnected`: another device of that kind is
// already streaming (the window then doesn't hand its place to a newcomer).
bool sensorAllowed(Sensor kind, const uint8_t addr[ADDR_LEN], bool otherConnected, uint32_t now);

// SD task: true when the pairing changed and has to be saved.
bool takeChange(Store& out);
// Something for the screen ("PHONE PAIRED", ...), once.
const char* takeNotice();

void hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t msgLen, uint8_t out[PROOF_LEN]);

}  // namespace pairing
