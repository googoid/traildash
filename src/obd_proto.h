// What the car's replies mean, apart from the CAN driver: putting a diagnostic reply together
// (ISO 15765-2 single and multi-frame), with its deadlines; the mode-01 values; the Toyota
// mode-21 data blocks for gear and selector. Pure C++ (no Arduino): tools/test/obd_test.cpp
// feeds it frames on the PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace obdproto {

constexpr uint32_t ID_FUNCTIONAL = 0x7DF, ID_REPLY_MIN = 0x7E8, ID_REPLY_MAX = 0x7EF;
constexpr uint32_t PENDING_MS = 5000;     // the ECU asked for more time ("response pending")
constexpr int MAX_PENDING = 3;            // ... at most this often
constexpr uint32_t REQUEST_MAX_MS = 12000;   // no request waits longer than this in total

// What the CAN side may do, from the settings and the build. Listen-only never transmits.
// The loopback self-test and the maker-data probe put extra frames on the bus for diagnostics
// only: bench build (-DTRAILDASH_BENCH, `pio run -e bench`), and never while listening. The raw
// bus log needs every frame, so it runs only while nothing is asked of the car.
struct CanPlan {
  bool transmit;   // OBD requests (and ACKs)
  bool rawLog;     // every changed frame to can.txt
  bool probe;      // extra Toyota mode-21 requests, logged to probe.txt
  bool selfTest;   // serial 'k'
};
constexpr CanPlan canPlan(bool listen, bool canLog, bool probe, bool bench) {
  return {!listen, canLog && listen, probe && bench && !listen, bench && !listen};
}

// The reply to one request (up to 7 bytes: service ID, then PID or block number).
class Reply {
 public:
  // ecu: the reply ID to listen to, 0 = any OBD ECU (7E8..7EF). out/cap: where the payload
  // goes ("service + 0x40, PID, data ..."); a longer reply is cut off at cap.
  Reply(const uint8_t* req, int n, uint32_t ecu, uint8_t* out, int cap, uint32_t now, uint32_t timeoutMs);

  enum Result : uint8_t {
    IGNORE,    // not for us, or malformed: keep waiting, the deadline stands
    WAIT,      // the ECU is busy, or more frames follow: a new deadline runs
    FLOW,      // first frame of a long reply: send flow control to from() - 8, then keep feeding
    DONE,      // complete: length() bytes in out, from from()
    FAILED,    // refused, or a frame of a long reply was lost
  };
  Result feed(uint32_t now, uint32_t id, const uint8_t* data, int dlc, bool extended = false, bool remote = false);

  // ms left to wait for the next frame, 0 = give up.
  uint32_t remaining(uint32_t now) const;
  int length() const { return got < cap ? got : cap; }
  uint32_t from() const { return sender; }

 private:
  void window(uint32_t now, uint32_t ms) { since = now; wait = ms; }
  uint8_t sid, pid;
  bool hasPid;
  uint32_t ecu;
  uint8_t* out;
  int cap;
  uint32_t start, since, wait, timeout;
  int pendings = 0;
  int total = 0, got = 0;   // long reply: announced and received bytes
  uint8_t seq = 0;
  uint32_t sender = 0;
};

// An ELM327 adapter's answer to one request (spaces and headers off, CAN auto formatting on), as
// text without the '>' prompt -> the reply payload, like Reply gives it. Lines that aren't hex
// ("SEARCHING...", "NO DATA", "BUS INIT: ...OK") are skipped; a long reply comes as its length
// ("01E") and numbered frames ("0:61D9...", "1:..."). The first reply to this request counts;
// other ECUs' answers and refusals (7F) don't. Returns the payload length (cut off at cap), 0 =
// no (complete) answer.
int elmReply(const char* text, const uint8_t* req, int n, uint8_t* out, int cap);

// Mode 01 reply "41 pid A B ..." -> the value. False: not this PID's reply, too short, or a
// PID that isn't read here.
//   0D km/h   0C rpm   05 coolant °C   0F intake °C   04 load %   11 throttle %
//   10 airflow g/s     42 control module voltage V
bool decodePid(uint8_t pid, const uint8_t* reply, int n, float& value);

// Mode 01 PID 00/20/40 replies -> is PID p (0x01..0x60) announced? bitmap: 12 bytes, 4 per range.
bool pidSupported(const uint8_t bitmap[12], uint8_t p);

// Fault codes: the reply to mode 03 (stored) or 07 (pending), "43 ..." / "47 ...", two bytes a
// code. On CAN it starts with their number ("43 02 0171 0300"); the older protocols send three a
// message, the unused ones 0000 ("43 0171 0000 0000"). Returns how many codes the reply holds -
// the first `max` of them in out - or -1 when it isn't this mode's reply.
int dtcs(uint8_t mode, const uint8_t* reply, int n, bool can, uint16_t* out, int max);
// A code as it is written, "P0171": the top two bits pick P C B U, then four hex digits.
void dtcText(uint16_t code, char out[6]);
// Mode 01 PID 01 reply "41 01 A ..." -> is the warning lamp (MIL, "check engine") on, and how
// many stored codes does the ECU count? False: not that reply.
bool milStatus(const uint8_t* reply, int n, bool& mil, uint8_t& count);
// Mode 04 (clear the codes) answered "44"?
bool cleared(const uint8_t* reply, int n);

// Toyota engine ECU (it also runs the gearbox), mode 21 data blocks, replies "61 block A B C ...".
// Found by probing a 2005 4Runner V8 (A750E), lever moved through P R N D 4 3 2 L:
//   21DA  A        current gear, 1..5
//   21E6  A        bit 0x10 = P or N (neutral start switch: no block tells them apart),
//                  bit 0x04 = brake pedal
//   21D9  C, D     R 04 00 · D 00 04 · 4 00 06 · 3 00 01 · 2 02 00 · L 03 00 · P/N 00 00
namespace toyota {
constexpr uint8_t BLOCK_GEAR = 0xDA, BLOCK_SWITCHES = 0xE6, BLOCK_RANGE = 0xD9;

// 21DA -> gear number as sent; 0 = not a 21DA reply.
uint8_t gear(const uint8_t* reply, int n);

enum Switches : uint8_t { SW_INVALID, SW_PARK_NEUTRAL, SW_IN_RANGE };   // SW_IN_RANGE: ask 21D9
Switches switches(const uint8_t* reply, int n);
bool brake(const uint8_t* reply, int n);   // 21E6: brake pedal pressed

// 21D9 -> 'R' 'D' '4' '3' '2' 'L'; 0 = not a 21D9 reply, or no lever switch closed
// (the lever is between two positions: keep showing the last one).
char range(const uint8_t* reply, int n);

// The car's own broadcast frames: speed and rpm without asking. Decoded from a 2005 4Runner drive
// (2026-12-20): 3D0 A = speed in km/h (0 when parked; summed over the drive it gave the distance),
// 2C4 A B = engine rpm x 1.28 (checked against PID 0C at idle). 2D0 A B is NOT the speed: it follows
// the gearbox input shaft (0 when stopped in D, but ~2.5 x rpm in P); it also has the lever and the gear, see shifter().
// Other cars may differ.
constexpr uint32_t ID_SPEED = 0x3D0, ID_RPM = 0x2C4, ID_SHIFT = 0x2D0;
enum Broadcast : uint8_t { BC_NONE, BC_SPEED, BC_RPM };
// One received frame -> which value it carries (km/h or rpm in `value`); BC_NONE: another ID,
// too short, or out of range.
Broadcast broadcast(uint32_t id, const uint8_t* data, int dlc, float& value);
// Frame 2D0 -> lever and gear, checked on the car lever position by position (2026-12-20):
//   C: 08 = P or N (the same), 02 = R, 10 = D; bit 80 comes on for a moment around shifts
//   D: 08 = 4, 04 = 3, 02 = 2, 01 = L (C is 00 then)
//   E: 20..24 = 1st..5th gear (matches shaft speed / road speed over a drive)
// selector: 'N' 'R' 'D' '4' '3' '2' 'L', 0 = between positions (keep the last one); gear 1..5,
// 0 = not given. false: not this frame, or too short.
bool shifter(uint32_t id, const uint8_t* data, int dlc, char& selector, uint8_t& gear);
}  // namespace toyota

}  // namespace obdproto
