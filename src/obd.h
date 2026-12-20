// OBD-II straight on the car's CAN bus (or, with cfg.obdElm, through a BLE ELM327 adapter: obd_elm.h): the ESP32-S3's own CAN controller (TWAI) with an
// SN65HVD230 transceiver on the OBD port's pins 6 (CAN-H) and 14 (CAN-L), 500 kbit/s, 11-bit IDs
// (ISO 15765-4 — every CAN car since ~2008, and the 2005 4Runner). Requests and multi-frame
// replies (ISO-TP) are handled here; no ELM327 adapter in between.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace obd {

enum State : uint8_t {
  OBD_CAN_FAILED = 0, // CAN driver didn't start (pins?)
  OBD_BUS_ERROR,      // bus off: wrong wiring (CAN-H / CAN-L swapped?) or wrong bit rate
  OBD_INIT,           // asking the engine computer which PIDs it has
  OBD_NO_ECU,         // nothing answers (ignition off, or the transceiver isn't on the bus)
  OBD_LIVE,           // polling
  OBD_LISTEN,         // listen-only (cfg.canListen): logging the bus, no OBD values
  OBD_SCANNING,       // ELM adapter (cfg.obdElm): looking for it
  OBD_CONNECTING,     // ELM adapter: BLE connect, service discovery, AT setup
};

struct Data {
  State state = OBD_INIT;
  // value + millis() when it was last received (0 = never)
  float speedKmh = 0;   uint32_t speedMs = 0;
  float rpm = 0;        uint32_t rpmMs = 0;
  float coolantC = 0;   uint32_t coolantMs = 0;
  float intakeC = 0;    uint32_t intakeMs = 0;
  float loadPct = 0;    uint32_t loadMs = 0;
  float throttlePct = 0; uint32_t throttleMs = 0;
  float volts = 0;      uint32_t voltsMs = 0;      // PID 0x42 (control module voltage), if the car has it
  float mafGs = 0;      uint32_t mafMs = 0;    // mass airflow, g/s (-> fuel use)
  uint8_t gear = 0;     uint32_t gearMs = 0;   // Toyota 21DA byte A: current gear 1..5
  char selector = 0;    uint32_t selectorMs = 0;   // 'N' (P or N), 'R', 'D', hold '4' '3' '2' 'L'; 0 = unknown
};

// Fault codes of the engine ECU: stored (mode 03, what lights the warning lamp) and pending
// (mode 07, seen once, not confirmed yet). Read only when asked (requestDtcs) and after a clear:
// the fault code screen asks when it comes up, and for its REFRESH button.
constexpr int DTC_MAX = 6;   // codes kept of each kind
struct Dtcs {
  uint32_t ms = 0;            // millis() when last asked, 0 = not yet (for this car)
  bool ok = false;            // the car answered: the fields below count
  int8_t mil = -1;            // warning lamp ("check engine"): 1 on, 0 off, -1 the car doesn't say
  uint8_t stored = 0, pending = 0;   // how many the car has; the first DTC_MAX of each below
  uint16_t storedCode[DTC_MAX] = {}, pendingCode[DTC_MAX] = {};   // as sent: obdproto::dtcText
};

// The bench firmware (pio run -e bench) has the diagnostics that transmit: serial 'k', obd_probe.
bool benchBuild();
bool probing();   // probe.txt is being written (after begin())
// For health.h: bytes of the task's stack never used (UINT32_MAX = no task), CAN frames the
// driver had no room for, log lines that didn't fit their buffers.
uint32_t stackFree();
uint32_t framesLost();
uint32_t linesDropped();
// False: the background task couldn't be created (nothing is read from the car).
// Starts the CAN driver (or the ELM adapter search) and a background task. ELM: after
// ecoflow::begin(), whose scan callback hands the advertisements on.
bool begin();
Data latest();
Dtcs dtcs();
void requestDtcs();   // read them on the next round (while OBD_LIVE)
// Clear the codes (mode 04) - this also erases the freeze frame and resets the readiness
// monitors. Only while OBD_LIVE; the outcome comes through takeClearResult().
void requestClearDtcs();
enum ClearResult : uint8_t { CLEAR_NONE = 0, CLEAR_DONE, CLEAR_FAILED };
ClearResult takeClearResult();
// True when `ms` (one of the *Ms fields) is recent enough to show.
bool fresh(uint32_t ms, uint32_t maxAgeMs = 3000);
// Take up to `size` bytes of pending diagnostics text (bus state, ECU, supported PIDs).
size_t takeLog(char* out, size_t size);
// Same for the bus log in listen-only mode (cfg.canListen), for /incl/can.txt.
size_t takeCan(char* out, size_t size);
// Same for the probe log (raw maker-specific replies, see cfg.obdProbe).
size_t takeProbe(char* out, size_t size);
// Serial 'k': loopback test of the CAN wiring + transceiver, result printed (needs no car).
void requestSelfTest();
// Serial 'x': listen-only sniff of the car's bus for 3 s (never transmits; safe with the engine on).
void requestSniff();
// Serial 'n': CAN controller counters and where the OBD task is (works even if the task hangs).
void printStatus();

}  // namespace obd
