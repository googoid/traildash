// OBD-II straight on the car's CAN bus: the ESP32-S3's own CAN controller (TWAI) with an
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

// Starts the CAN driver and a background task.
void begin();
Data latest();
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
