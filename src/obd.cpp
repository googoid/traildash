#include "obd.h"
#include "config.h"
#include "obd_elm.h"
#include "obd_proto.h"
#include "settings.h"
#include "text_ring.h"
#include <Arduino.h>
#include <driver/twai.h>
#include <soc/twai_struct.h>
#include <stdarg.h>
#include <string.h>

namespace obd {

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static Data data;
#ifdef TRAILDASH_BENCH
static constexpr bool BENCH = true;
#else
static constexpr bool BENCH = false;
#endif
static obdproto::CanPlan plan = {};   // set once in begin(): the CAN settings need a restart
static bool elm = false;   // cfg.obdElm at power-up: a BLE ELM327 adapter instead of the CAN transceiver

// ------------------------------------------------------------------ diagnostics log
// Everything about the connection goes to Serial and into a buffer that the SD task
// appends to /incl/obd.txt, so a test drive without a laptop can be read afterwards.
static constexpr size_t LOG_BUF = 4096;
static TextRing logRing;   // PSRAM (internal RAM is short), allocated in begin(); guarded by mux

// The one reader (the SD task) takes its share: the lock only brackets the bookkeeping, the
// copy out of PSRAM runs with interrupts on (see text_ring.h).
static size_t takeFrom(TextRing& ring, char* out, size_t size) {
  if (!ring.ready()) return 0;
  portENTER_CRITICAL(&mux);
  const size_t n = ring.begin(size);
  portEXIT_CRITICAL(&mux);
  if (!n) return 0;
  ring.copy(out, n);
  portENTER_CRITICAL(&mux);
  ring.end(n);
  portEXIT_CRITICAL(&mux);
  return n;
}

static void olog(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void olog(const char* fmt, ...) {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  if (n > (int)sizeof line - 1) n = sizeof line - 1;
  Serial.print(line);
  char ts[16];
  int t = snprintf(ts, sizeof ts, "%8.1f ", millis() * 1e-3f);
  portENTER_CRITICAL(&mux);
  logRing.push(ts, t, line, n);   // full: dropped and counted (the SD task empties it every few seconds)
  portEXIT_CRITICAL(&mux);
}

size_t takeLog(char* out, size_t size) { return takeFrom(logRing, out, size); }

static void setState(State s) {
  portENTER_CRITICAL(&mux);
  data.state = s;
  portEXIT_CRITICAL(&mux);
}

// The car is gone, or just found again: nothing read before counts as current. Without this
// a value up to 20 s old (the voltage) would show next to fresh ones after a quick restart.
static void clearValues() {
  portENTER_CRITICAL(&mux);
  const State s = data.state;
  data = Data();
  data.state = s;
  portEXIT_CRITICAL(&mux);
}

bool benchBuild() { return BENCH; }
bool probing() { return plan.probe; }

Data latest() {
  portENTER_CRITICAL(&mux);
  Data d = data;
  portEXIT_CRITICAL(&mux);
  return d;
}

bool fresh(uint32_t ms, uint32_t maxAgeMs) { return ms && millis() - ms < maxAgeMs; }

// ------------------------------------------------------------------ CAN (TWAI)
static const char* volatile where = "start";   // for printStatus
static volatile uint32_t whereMs = 0;
static void at(const char* w) { where = w; whereMs = millis(); }

// How the requests went since power-up, and what the receive queue lost (serial 'n', obd.txt).
static struct {
  uint32_t requests, answered, timeouts, refused, notSent;
} stats;
static uint32_t rxLost = 0;   // rx_missed + rx_overrun as last reported

static TextRing probeRing, canRing;

static TaskHandle_t taskHandle = nullptr;
static bool canUp = false;   // the CAN driver is installed (not with the ELM adapter, not after a failed start)
uint32_t stackFree() { return taskHandle ? (uint32_t)uxTaskGetStackHighWaterMark(taskHandle) : UINT32_MAX; }
uint32_t framesLost() {
  twai_status_info_t s = {};
  return canUp && twai_get_status_info(&s) == ESP_OK ? s.rx_missed_count + s.rx_overrun_count : 0;
}
uint32_t linesDropped() { return logRing.dropped() + probeRing.dropped() + canRing.dropped(); }

void printStatus() {
  twai_status_info_t s = {};
  esp_err_t e = twai_get_status_info(&s);
  Serial.printf("[obd] state %d, task at \"%s\" for %lu ms; CAN %s: ctrl state %d, tx err %lu, rx err %lu, "
                "bus errors %lu, arb lost %lu, tx failed %lu, rx queued %lu, rx missed %lu\n",
                (int)latest().state, where, (unsigned long)(millis() - whereMs), esp_err_to_name(e), (int)s.state,
                (unsigned long)s.tx_error_counter, (unsigned long)s.rx_error_counter, (unsigned long)s.bus_error_count,
                (unsigned long)s.arb_lost_count, (unsigned long)s.tx_failed_count, (unsigned long)s.msgs_to_rx,
                (unsigned long)s.rx_missed_count);
  Serial.printf("[obd] requests %lu: %lu answered, %lu timed out, %lu refused or broken, %lu not sent; rx overruns %lu; "
                "log lines dropped: diagnostics %lu, probe %lu, bus %lu\n", (unsigned long)stats.requests,
                (unsigned long)stats.answered, (unsigned long)stats.timeouts, (unsigned long)stats.refused,
                (unsigned long)stats.notSent, (unsigned long)s.rx_overrun_count, (unsigned long)logRing.dropped(),
                (unsigned long)probeRing.dropped(), (unsigned long)canRing.dropped());
  // last captured bus error (SJA1000 ECC): type, direction, frame segment
  const uint32_t ecc = TWAI.error_code_capture_reg.val;
  static const char* const type[4] = {"bit", "form", "stuff", "other"};
  const unsigned seg = ecc & 0x1F;
  const char* segName = seg == 0x19 ? "ACK slot" : seg == 0x1B ? "ACK delimiter" : seg == 0x08 ? "CRC" : seg == 0x18 ? "CRC delimiter"
                      : seg == 0x03 ? "start of frame" : seg == 0x02 || seg == 0x06 ? "ID" : seg == 0x04 ? "SRR/RTR" : seg == 0x0B ? "DLC"
                      : seg == 0x0A ? "data" : seg == 0x1A ? "end of frame" : seg == 0x11 || seg == 0x12 ? "error/overload flag" : "?";
  Serial.printf("[obd] last bus error: %s error, %s, segment 0x%02X (%s)\n", type[(ecc >> 6) & 3], ecc & 0x20 ? "receiving" : "transmitting",
                seg, segName);
}

// Diagnostic IDs (ISO 15765-4, 11 bit): requests to 7DF (every ECU) or 7E0..7E7 (one ECU),
// replies from 7E8..7EF (= request ID + 8). The hardware filter only lets the replies in,
// so the car's own broadcast traffic never reaches the queue.
using obdproto::ID_FUNCTIONAL;
using obdproto::ID_REPLY_MIN;
using obdproto::ID_REPLY_MAX;

static bool canBegin() {
  const bool listen = !plan.transmit;
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX,
                                                        listen ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL);
  g.tx_queue_len = listen ? 0 : 2;
  // raw log: the whole bus, ~530 frames/s on the 4Runner; else the replies + ~70/s speed and rpm frames
  g.rx_queue_len = plan.rawLog ? 64 : 32;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  // Dual filter, standard frames (SJA1000 layout); mask bit 1 = don't care.
  //   filter 1: ID in bits 31..21, RTR 20, first data byte 19..16 + 3..0 -> 7E8..7EF (the replies)
  //   filter 2: ID in bits 15..5, RTR 4 -> 2C4 and 3D0, the car's own rpm and speed: they differ
  //             in ID bits 0x114 only (that also lets 2D0 = lever and gear in, and five unused IDs, which are dropped)
  using obdproto::toyota::ID_RPM;
  using obdproto::toyota::ID_SPEED;
  static_assert((ID_RPM & ~0x114u) == (ID_SPEED & ~0x114u), "one mask for both broadcast IDs");
  twai_filter_config_t f = {ID_REPLY_MIN << 21 | ID_RPM << 5,
                            0x7u << 21 | 1u << 20 | 0xFu << 16 | 0x114u << 5 | 1u << 4 | 0xFu, false};
  if (plan.rawLog) f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  esp_err_t e = twai_driver_install(&g, &t, &f);
  if (e == ESP_OK) e = twai_start();
  olog("[obd] CAN 500k%s%s on TX %d / RX %d: %s\n", listen ? " listen-only" : "", plan.rawLog ? ", logging the bus" : "",
       PIN_CAN_TX, PIN_CAN_RX, esp_err_to_name(e));
  return e == ESP_OK;
}

// Bus off (only after many errors of our own frames: wiring / bit rate) -> recover and restart.
static bool busOk() {
  at("busOk");
  twai_status_info_t s;
  if (twai_get_status_info(&s) != ESP_OK) return false;
  if (s.state == TWAI_STATE_RUNNING) return true;
  setState(OBD_BUS_ERROR);
  if (s.state == TWAI_STATE_BUS_OFF) {
    olog("[obd] CAN bus off (tx errors %lu, bus errors %lu) - CAN-H / CAN-L swapped or loose?\n",
         (unsigned long)s.tx_error_counter, (unsigned long)s.bus_error_count);
    twai_initiate_recovery();
  } else if (s.state == TWAI_STATE_STOPPED) {
    twai_start();
  }
  return false;
}

static void store(float& v, uint32_t& ms, float x) {
  portENTER_CRITICAL(&mux);
  v = x; ms = millis();
  portEXIT_CRITICAL(&mux);
}

// Lever and gear from the car's own frame 2D0 (obdproto::toyota::shifter): no mode-21 requests needed.
static uint32_t bcShiftMs = 0;
static void takeShifter(uint32_t id, const uint8_t* d, int len) {
  char sel;
  uint8_t gear;
  if (!obdproto::toyota::shifter(id, d, len, sel, gear)) return;
  const uint32_t now = millis();
  portENTER_CRITICAL(&mux);
  if (gear) { data.gear = gear; data.gearMs = now; }
  if (sel) { data.selector = sel; data.selectorMs = now; }
  portEXIT_CRITICAL(&mux);
  bcShiftMs = now;
}

// The car's own speed and rpm frames (normal mode lets them through the filter, see canBegin):
// stored as they come; while they are fresh, the poll round doesn't ask for PIDs 0D / 0C.
static uint32_t bcSpeedMs = 0, bcRpmMs = 0;   // when the last one came, 0 = not yet
static constexpr uint32_t BC_FRESH_MS = 500;
static bool takeBroadcast(const twai_message_t& m) {
  if (!m.extd && m.identifier >= ID_REPLY_MIN && m.identifier <= ID_REPLY_MAX) return false;   // a reply
  float v;
  const uint8_t len = m.data_length_code > 8 ? 8 : m.data_length_code;
  switch (m.extd || m.rtr ? obdproto::toyota::BC_NONE : obdproto::toyota::broadcast(m.identifier, m.data, len, v)) {
    case obdproto::toyota::BC_SPEED: store(data.speedKmh, data.speedMs, v); bcSpeedMs = millis(); break;
    case obdproto::toyota::BC_RPM: store(data.rpm, data.rpmMs, v); bcRpmMs = millis(); break;
    default: break;
  }
  if (!m.extd && !m.rtr) takeShifter(m.identifier, m.data, len);
  return true;
}

// Next diagnostic reply within waitMs (broadcast frames on the way are taken in); false = none.
static bool receive(twai_message_t& m, uint32_t waitMs) {
  const uint32_t t0 = millis();
  for (;;) {
    const uint32_t gone = millis() - t0;
    if (twai_receive(&m, pdMS_TO_TICKS(gone < waitMs ? waitMs - gone : 0)) != ESP_OK) return false;
    if (!takeBroadcast(m)) return true;
  }
}

static void drain() {
  twai_message_t m;
  while (receive(m, 0)) {}
}

// Our frames failing on a bus that has traffic means the car's ECUs can't read them (bad stub,
// wiring, transceiver): each attempt is an error frame on the car's bus (ABS/VSC live there too).
// After TX_FAIL_LIMIT frames in a row failed (each after its one resend), transmit nothing for TX_BACKOFF_MS.
static constexpr int TX_FAIL_LIMIT = 5;
static constexpr uint32_t TX_BACKOFF_MS = 30000;
static int txFailsInRow = 0;

// One single-shot transmission, waiting for its outcome: true = sent (ACKed).
static bool transmitOnce(const twai_message_t& m) {
  twai_status_info_t s;
  if (twai_get_status_info(&s) != ESP_OK) return false;
  const uint32_t failedBefore = s.tx_failed_count;
  if (twai_transmit(&m, pdMS_TO_TICKS(20)) != ESP_OK) {
    twai_clear_transmit_queue();   // nobody ACKs (bus unpowered): don't let frames pile up
    return false;
  }
  // a frame takes ~0.25 ms; a busy bus can hold it back a little
  for (uint32_t t0 = millis(); millis() - t0 < 10;) {
    if (twai_get_status_info(&s) != ESP_OK) return false;
    if (!s.msgs_to_tx) return s.tx_failed_count == failedBefore;
    vTaskDelay(1);
  }
  twai_clear_transmit_queue();
  return false;
}

static bool sendFrame(uint32_t id, const uint8_t* d, int n) {
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = 8;   // always 8, padded: some ECUs ignore shorter frames
  // Single shot: no automatic resend. Without the car (nobody ACKs) the controller would
  // otherwise repeat the frame endlessly, an error interrupt storm that starves the touch I2C.
  m.ss = 1;
  memcpy(m.data, d, n);
  // Another tester on the bus (the 4Runner's LPG controller polls 7DF several times a second)
  // can start a frame at the same moment: lost arbitration, or with the same ID a bit error. That
  // is normal, so resend once after a short random gap; only a second failure counts.
  bool ok = transmitOnce(m);
  if (!ok) {
    vTaskDelay(pdMS_TO_TICKS(1 + esp_random() % 4));
    ok = transmitOnce(m);
  }
  txFailsInRow = ok ? 0 : txFailsInRow + 1;
  return ok;
}

static uint32_t ecuRx = 0;   // the engine computer's reply ID once found (7E8 normally), 0 = not yet

// One request (single frame, up to 7 bytes) -> the reply payload (SID + 0x40 ...) in `out`.
// Multi-frame replies (ISO-TP first frame + consecutive frames) are put together; flow
// control goes back to the replying ECU. Returns the payload length, 0 = no (complete) answer.
// Which frames count, their lengths and every deadline: obdproto::Reply.
// ELM adapter: the same, through obdelm (`single`: the reply fits one frame, see obdelm::request).
static int request(const uint8_t* req, int n, uint8_t* out, int cap, uint32_t timeoutMs = OBD_REPLY_TIMEOUT_MS,
                   bool single = true) {
  at("request");
  if (elm) {
    stats.requests++;
    const int len = obdelm::request(req, n, out, cap, single, timeoutMs > OBD_REPLY_TIMEOUT_MS ? timeoutMs : 0);
    if (len) stats.answered++;
    else stats.timeouts++;
    return len;
  }
  uint8_t f[8] = {(uint8_t)n};
  memcpy(f + 1, req, n);
  drain();
  stats.requests++;
  if (!sendFrame(ecuRx ? ecuRx - 8 : ID_FUNCTIONAL, f, 8)) { stats.notSent++; return 0; }
  obdproto::Reply reply(req, n, ecuRx, out, cap, millis(), timeoutMs);
  twai_message_t m;
  for (;;) {
    const uint32_t left = reply.remaining(millis());
    if (!left || !receive(m, left)) break;
    switch (reply.feed(millis(), m.identifier, m.data, m.data_length_code, m.extd, m.rtr)) {
      case obdproto::Reply::DONE:
        if (!ecuRx) ecuRx = reply.from();
        stats.answered++;
        return reply.length();
      case obdproto::Reply::FAILED:
        stats.refused++;
        return 0;
      case obdproto::Reply::FLOW: {
        static const uint8_t fc[8] = {0x30, 0x00, 0x00};   // continue, no block limit, no gap
        if (!sendFrame(reply.from() - 8, fc, 8)) { stats.notSent++; return 0; }
        break;
      }
      default:
        break;
    }
  }
  stats.timeouts++;
  return 0;
}

// ------------------------------------------------------------------ mode 01
static uint8_t supported[12];   // bitmap of mode-01 PIDs 0x01..0x60 (bit for PID p at [(p-1)/8])
static bool isSupported(uint8_t pid) { return obdproto::pidSupported(supported, pid); }

// ELM adapter: 0100 to every ECU, the adapter searching the protocol. On CAN, the engine ECU
// alone from then on (7E0 -> 7E8), like ecuRx on the CAN path; it gives the Toyota blocks too.
static bool discoverElm(bool verbose, uint8_t bits[4]) {
  at("discover (ELM)");
  obdelm::newSearch();
  const uint8_t q[2] = {0x01, 0x00};
  uint8_t r[8];
  if (obdelm::request(q, 2, r, sizeof r, false, OBD_ELM_SEARCH_TIMEOUT_MS) != 6) {
    if (verbose) olog("[obd] 0100: no answer\n");
    return false;
  }
  memcpy(bits, r + 2, 4);
  obdelm::describe();
  ecuRx = 0;
  if (obdelm::setHeader(ID_REPLY_MIN - 8)) {
    if (obdelm::request(q, 2, r, sizeof r) == 6) {
      ecuRx = ID_REPLY_MIN;
      memcpy(bits, r + 2, 4);
    } else {
      obdelm::setHeader(ID_FUNCTIONAL);   // no engine ECU at 7E0: keep asking everyone
    }
  }
  return true;
}

// CAN: 0100 to every OBD ECU (functional request). Listen for the whole window and prefer 7E8
// (the engine by convention).
static bool discoverCan(bool verbose, uint8_t bits[4]) {
  // The engine first, on its own ID (7E0 -> 7E8): the functional 7DF is the ID other testers use
  // too (the LPG controller), and two frames with one ID collide instead of arbitrating.
  const uint8_t q[2] = {0x01, 0x00};
  uint8_t r[8];
  ecuRx = ID_REPLY_MIN;
  const uint32_t notSent = stats.notSent;
  if (request(q, 2, r, sizeof r) == 6) {
    olog("[obd] ECU %03lX answers\n", (unsigned long)ecuRx);
    memcpy(bits, r + 2, 4);
    return true;
  }
  ecuRx = 0;
  if (stats.notSent != notSent) {   // nothing ACKed it: no point asking everyone too
    if (verbose) {
      twai_status_info_t s;
      twai_get_status_info(&s);
      olog("[obd] request not sent (tx errors %lu): nothing ACKs - car off or CAN not connected\n",
           (unsigned long)s.tx_error_counter);
    }
    return false;
  }
  uint8_t f[8] = {2, 0x01, 0x00};
  drain();
  if (!sendFrame(ID_FUNCTIONAL, f, 8)) {
    if (verbose) {
      twai_status_info_t s;
      twai_get_status_info(&s);
      olog("[obd] request not sent (tx errors %lu): nothing ACKs - car off or CAN not connected\n",
           (unsigned long)s.tx_error_counter);
    }
    return false;
  }
  uint32_t best = 0, t0 = millis();
  twai_message_t m;
  while (millis() - t0 < OBD_REPLY_TIMEOUT_MS) {
    if (!receive(m, 10)) continue;
    if (m.extd || m.data_length_code < 7 || m.data[0] != 6 || m.data[1] != 0x41 || m.data[2] != 0x00) continue;
    olog("[obd] ECU %03lX answers\n", (unsigned long)m.identifier);
    if (!best || m.identifier == ID_REPLY_MIN || (best != ID_REPLY_MIN && m.identifier < best)) {
      best = m.identifier;
      memcpy(bits, m.data + 3, 4);
    }
  }
  if (!best) {
    if (verbose) olog("[obd] 0100: no answer\n");
    return false;
  }
  ecuRx = best;
  return true;
}

// 0100: does anything answer, which ECU is the engine, and which PIDs does it have?
static bool discover(bool verbose) {
  at("discover");
  uint8_t bits[4];
  if (!(elm ? discoverElm(verbose, bits) : discoverCan(verbose, bits))) return false;
  memset(supported, 0, sizeof supported);
  memcpy(supported, bits, 4);
  // 0120, 0140: the next ranges, if announced (last bit of the range before)
  uint8_t r[8];
  for (uint8_t base = 0x20; base <= 0x40 && (supported[base / 8 - 1] & 0x01); base += 0x20) {
    const uint8_t q[2] = {0x01, base};
    if (request(q, 2, r, sizeof r) == 6) memcpy(supported + base / 8, r + 2, 4);
  }
  char list[300];
  size_t k = 0;
  for (int p = 1; p <= 96; p++)
    if (isSupported(p)) k += snprintf(list + k, sizeof list - k, " %02X", p);
  list[k] = 0;
  if (ecuRx) olog("[obd] engine ECU %03lX, supported PIDs:%s\n", (unsigned long)ecuRx, list);
  else olog("[obd] asking all ECUs, supported PIDs:%s\n", list);
  return true;
}

// Read one PID; false on no (usable) answer (an unsupported PID counts as fine).
static bool poll(uint8_t pid) {
  if (!isSupported(pid)) return true;
  const uint8_t q[2] = {0x01, pid};
  uint8_t b[8];
  float v;
  if (!obdproto::decodePid(pid, b, request(q, 2, b, sizeof b), v)) return false;
  switch (pid) {
    case 0x0D: store(data.speedKmh, data.speedMs, v); break;
    case 0x0C: store(data.rpm, data.rpmMs, v); break;
    case 0x05: store(data.coolantC, data.coolantMs, v); break;
    case 0x0F: store(data.intakeC, data.intakeMs, v); break;
    case 0x04: store(data.loadPct, data.loadMs, v); break;
    case 0x11: store(data.throttlePct, data.throttleMs, v); break;
    case 0x10: store(data.mafGs, data.mafMs, v); break;
    case 0x42: store(data.volts, data.voltsMs, v); break;
  }
  return true;
}

// ------------------------------------------------------------------ Toyota data blocks
// A 2005 Toyota gives the gear only through its own mode-21 "data blocks" (21 xx) of the engine
// ECU (7E0 -> 7E8), which also runs the gearbox: block 21DA byte A = current gear (1..5, found
// by probing). The selector comes from blocks 21E6 and 21D9 (see toyotaStep). With cfg.obdProbe,
// these blocks are logged to probe.txt whenever they change, with speed, rpm, throttle, gear
// and selector.
static constexpr size_t PROBE_BUF = 16384;   // probeRing: PSRAM; guarded by mux

static void plog(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void plog(const char* fmt, ...) {
  char line[600];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  if (n > (int)sizeof line - 1) n = sizeof line - 1;
  char ts[16];
  int t = snprintf(ts, sizeof ts, "%9.2f ", millis() * 1e-3f);
  Serial.printf("[probe] %s%s", ts, line);   // live too: watch it over USB while testing in the car
  portENTER_CRITICAL(&mux);
  probeRing.push(ts, t, line, n);
  portEXIT_CRITICAL(&mux);
}

size_t takeProbe(char* out, size_t size) { return takeFrom(probeRing, out, size); }

static bool toyota = false;    // engine ECU (7E8) answers 21DA

// One data block: reply payload "61 lid A B C ..." in b, length returned (0 = no answer).
static int readBlock(uint8_t lid, uint8_t* b, int cap) {
  const uint8_t q[2] = {0x21, lid};
  return request(q, 2, b, cap, OBD_REPLY_TIMEOUT_MS, lid != obdproto::toyota::BLOCK_RANGE);   // 21D9: several frames
}

// 21DA byte A -> gear (1..5)
static bool readGear(uint8_t* b, int cap, int* len) {
  *len = readBlock(obdproto::toyota::BLOCK_GEAR, b, cap);
  const uint8_t gear = obdproto::toyota::gear(b, *len);
  if (!gear) return false;
  portENTER_CRITICAL(&mux);
  data.gear = gear; data.gearMs = millis();
  portEXIT_CRITICAL(&mux);
  return true;
}

static void detectToyota() {
  uint8_t b[64];
  int n;
  toyota = ecuRx == ID_REPLY_MIN && (readGear(b, sizeof b, &n) || readGear(b, sizeof b, &n));
  if (toyota) olog("[obd] Toyota gear (21DA) available\n");
}

// The selector comes from 21E6 and, out of P / N, 21D9: see obdproto::toyota.
static uint32_t hashDA = 0, hashE6 = 0, hashD9 = 0;

static void logBlock(uint8_t lid, uint32_t& hash, const uint8_t* b, int n) {
  if (!plan.probe) return;
  uint32_t h = 2166136261u;   // FNV-1a of the reply
  for (int i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
  if (h == hash) return;
  hash = h;
  char hex[3 * 64 + 1];
  int k = 0;
  for (int i = 0; i < n && i < 64; i++) k += snprintf(hex + k, sizeof hex - k, i ? " %02X" : "%02X", b[i]);
  hex[k] = 0;
  Data d = latest();
  plog("21%02X  %3.0f km/h %4.0f rpm %3.0f%% thr gear %u%c | %s\n", lid, d.speedKmh, d.rpm, d.throttlePct,
       d.gear, d.selector ? d.selector : '?', hex);
}

static void toyotaStep() {
  namespace ty = obdproto::toyota;
  uint8_t b[64];
  int n;
  if (readGear(b, sizeof b, &n)) logBlock(ty::BLOCK_GEAR, hashDA, b, n);
  n = readBlock(ty::BLOCK_SWITCHES, b, sizeof b);
  const ty::Switches sw = ty::switches(b, n);
  if (sw == ty::SW_INVALID) return;
  logBlock(ty::BLOCK_SWITCHES, hashE6, b, n);
  char sel = 'N';
  if (sw == ty::SW_IN_RANGE) {
    n = readBlock(ty::BLOCK_RANGE, b, sizeof b);
    if (n < 6) return;
    logBlock(ty::BLOCK_RANGE, hashD9, b, n);
    sel = ty::range(b, n);
    if (!sel) return;   // lever between positions: keep the last one
  }
  portENTER_CRITICAL(&mux);
  data.selector = sel; data.selectorMs = millis();
  portEXIT_CRITICAL(&mux);
}

// ------------------------------------------------------------------ fault codes
static Dtcs dtcData;                        // guarded by mux
static volatile bool dtcWanted = false;
static volatile bool clearWanted = false;
static volatile uint32_t clearAskedMs = 0;
static volatile ClearResult clearResult = CLEAR_NONE;
static uint32_t dtcHash = 0;                // of the codes last logged

Dtcs dtcs() {
  portENTER_CRITICAL(&mux);
  Dtcs d = dtcData;
  portEXIT_CRITICAL(&mux);
  return d;
}

void requestDtcs() { dtcWanted = true; }

void requestClearDtcs() {
  clearAskedMs = millis();
  clearWanted = true;
}

ClearResult takeClearResult() {
  const ClearResult r = clearResult;
  if (r != CLEAR_NONE) clearResult = CLEAR_NONE;
  return r;
}

static void setDtcs(const Dtcs& d) {
  portENTER_CRITICAL(&mux);
  dtcData = d;
  portEXIT_CRITICAL(&mux);
}

// One kind of codes (mode 03 or 07): how many, -1 = no answer.
static int readCodes(uint8_t mode, bool can, uint16_t* out) {
  uint8_t b[2 + 2 * 31];   // a long reply: up to 31 codes are counted
  const int n = request(&mode, 1, b, sizeof b, OBD_REPLY_TIMEOUT_MS, false);
  return obdproto::dtcs(mode, b, n, can, out, DTC_MAX);
}

static size_t listCodes(char* s, size_t size, const uint16_t* code, int count) {
  size_t k = 0;
  if (!count) k += snprintf(s + k, size - k, " none");
  for (int i = 0; i < count && i < DTC_MAX && k < size; i++) {
    char t[6];
    obdproto::dtcText(code[i], t);
    k += snprintf(s + k, size - k, " %s", t);
  }
  if (count > DTC_MAX && k < size) k += snprintf(s + k, size - k, " + %d more", count - DTC_MAX);
  return k < size ? k : size - 1;
}

// Warning lamp, stored and pending codes. Logged when they change.
static void readDtcs() {
  at("fault codes");
  Dtcs d;
  d.ms = millis();
  if (!d.ms) d.ms = 1;
  // A K-line / J1850 car (adapter only) sends no count, and three codes a message: the first
  // message is read.
  const bool can = !elm || (obdelm::protocol() >= 6 && obdelm::protocol() <= 9);
  uint8_t b[8], count = 0;
  bool mil = false;
  if (isSupported(0x01)) {
    const uint8_t q[2] = {0x01, 0x01};
    if (obdproto::milStatus(b, request(q, 2, b, sizeof b), mil, count)) d.mil = mil;
  }
  const int stored = readCodes(0x03, can, d.storedCode);
  // An ECU without codes may not answer at all; then its own count (PID 01) has to say "none".
  d.ok = stored >= 0 || (d.mil >= 0 && count == 0);
  if (d.ok) {
    d.stored = (uint8_t)(stored > 0 ? stored : 0);
    const int pending = readCodes(0x07, can, d.pendingCode);
    d.pending = (uint8_t)(pending > 0 ? pending : 0);
  }
  setDtcs(d);

  uint32_t h = 2166136261u;   // FNV-1a of what is shown
  const auto mix = [&](uint32_t v) { h = (h ^ v) * 16777619u; };
  mix(d.ok); mix((uint32_t)d.mil); mix(d.stored); mix(d.pending);
  for (int i = 0; i < DTC_MAX; i++) { mix(d.storedCode[i]); mix(d.pendingCode[i]); }
  if (h == dtcHash) return;
  dtcHash = h;
  if (!d.ok) { olog("[obd] fault codes: no answer to the request (03)\n"); return; }
  char s[96], p[96];
  s[listCodes(s, sizeof s, d.storedCode, d.stored)] = 0;
  p[listCodes(p, sizeof p, d.pendingCode, d.pending)] = 0;
  olog("[obd] fault codes: stored%s; pending%s; warning lamp %s\n", s, p, d.mil < 0 ? "unknown" : d.mil ? "ON" : "off");
}

// Mode 04, to the engine ECU (every ECU if none answers alone). It erases the stored and
// pending codes and the freeze frame, and resets the readiness monitors; the ECU may refuse
// (engine running, on some cars).
static void clearDtcs() {
  at("clear codes");
  const uint8_t q[1] = {0x04};
  uint8_t b[8];
  const int n = request(q, 1, b, sizeof b, OBD_CLEAR_TIMEOUT_MS, false);
  const bool done = obdproto::cleared(b, n);
  olog("[obd] clear fault codes: %s\n", done ? "done" : "refused, or no answer");
  if (done) vTaskDelay(pdMS_TO_TICKS(300));   // the ECU is busy erasing for a moment
  readDtcs();
  clearResult = done ? CLEAR_DONE : CLEAR_FAILED;
}

// The receive queue overflowing means replies were lost before the task read them.
static void logRxLost() {
  twai_status_info_t s;
  if (twai_get_status_info(&s) != ESP_OK) return;
  const uint32_t lost = s.rx_missed_count + s.rx_overrun_count;
  if (lost != rxLost)
    olog("[obd] receive queue lost %lu frames (missed %lu, overrun %lu in total)\n", (unsigned long)(lost - rxLost),
         (unsigned long)s.rx_missed_count, (unsigned long)s.rx_overrun_count);
  rxLost = lost;
}

static void logStatus() {
  Data d = latest();
  Serial.printf("[obd] %3.0f km/h  %4.0f rpm  coolant %3.0f C  intake %3.0f C  load %3.0f%%  thr %3.0f%%  %.1f V\n",
                d.speedKmh, d.rpm, d.coolantC, d.intakeC, d.loadPct, d.throttlePct, d.volts);
}

// ------------------------------------------------------------------ self-test
// Loopback through the transceiver: in no-ACK mode the controller sends frames to itself, out on
// TX -> transceiver D -> CAN-H/L -> transceiver R -> RX. Every frame that comes back intact proves
// the wiring, the module's power and the transceiver. Uses an OBD request ID: in the car it is a
// normal "which PIDs" question, so it is harmless there too.
static volatile bool testWanted = false;
void requestSelfTest() {
  if (elm) olog("[obd] self-test: the CAN transceiver isn't used (obd_elm = 1)\n");
  else if (!BENCH) olog("[obd] self-test transmits: bench firmware only (pio run -e bench -t upload)\n");
  else testWanted = true;
}

static void selfTest() {
  at("selfTest");
  if (!plan.selfTest) {   // the loopback test transmits: not on the car's bus while asked to stay silent
    olog("[obd] self-test transmits - set can_listen = 0 first (and run it on the bench)\n");
    return;
  }
  olog("[obd] self-test: CAN loopback through the transceiver\n");
  olog("[obd]   RX pin idle level %d (1 = recessive, transceiver powered)\n", gpio_get_level((gpio_num_t)PIN_CAN_RX));
  twai_stop();
  twai_driver_uninstall();
  // Pin level check first: pull TX low by hand (dominant) for ~20 us and watch RX follow it, then
  // time how long RX takes to go back to recessive. (On a live car bus this is one error frame.)
  {
    const gpio_num_t tx = (gpio_num_t)PIN_CAN_TX, rx = (gpio_num_t)PIN_CAN_RX;
    gpio_reset_pin(tx);
    gpio_reset_pin(rx);
    gpio_set_direction(rx, GPIO_MODE_INPUT);
    gpio_set_pull_mode(rx, GPIO_FLOATING);
    gpio_set_level(tx, 1);
    gpio_set_direction(tx, GPIO_MODE_OUTPUT);
    delayMicroseconds(50);
    const int idle = gpio_get_level(rx);
    portDISABLE_INTERRUPTS();
    // wait for a gap in the car's traffic: RX recessive for 30 us (bus idle)
    uint32_t q0 = esp_cpu_get_cycle_count(), w0 = q0;
    while (esp_cpu_get_cycle_count() - w0 < 240u * 20000) {
      if (!gpio_get_level(rx)) q0 = esp_cpu_get_cycle_count();
      else if (esp_cpu_get_cycle_count() - q0 > 240u * 30) break;
    }
    const uint32_t f0 = esp_cpu_get_cycle_count();
    gpio_set_level(tx, 0);
    uint32_t fall = 0;
    while ((fall = esp_cpu_get_cycle_count() - f0) < 240u * 20 && gpio_get_level(rx)) {}
    delayMicroseconds(4);
    const int dom = gpio_get_level(rx);
    const uint32_t c0 = esp_cpu_get_cycle_count();
    gpio_set_level(tx, 1);
    uint32_t back = 0;
    while ((back = esp_cpu_get_cycle_count() - c0) < 240u * 200 && !gpio_get_level(rx)) {}
    portENABLE_INTERRUPTS();
    const float us = back / 240.f;
    olog("[obd]   pins: TX high -> RX %d, TX low -> RX %d (after %.0f ns), RX back high after %.0f ns\n", idle, dom,
         fall * 1000.f / 240.f, us * 1000.f);
    if (dom) olog("[obd]   RX doesn't follow TX: CTX/CRX swapped, module not powered, or a wire open\n");
    else if (us >= 199) olog("[obd]   RX stays low: CANH/CANL shorted together, or bus stuck dominant\n");
    else if (us > 0.5f) olog("[obd]   slow return (normal CAN: < 0.3 us): no termination - put 120 ohm across CANH/CANL for bench tests\n");
    else olog("[obd]   pins OK\n");
  }
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX, TWAI_MODE_NO_ACK);
  g.tx_queue_len = 2;
  g.rx_queue_len = 16;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  esp_err_t e = twai_driver_install(&g, &t, &f);
  if (e == ESP_OK) e = twai_start();
  if (e != ESP_OK) {
    olog("[obd]   FAIL: driver in test mode: %s\n", esp_err_to_name(e));
  } else {
    constexpr int N = 20;
    int good = 0;
    int replies = 0;
    for (int i = 0; i < N; i++) {
      twai_message_t m = {};
      m.identifier = ID_FUNCTIONAL;
      m.data_length_code = 8;
      m.self = 1;   // self-reception request
      m.data[0] = 2; m.data[1] = 0x01; m.data[2] = 0x00; m.data[7] = (uint8_t)i;
      if (twai_transmit(&m, pdMS_TO_TICKS(50)) != ESP_OK) continue;
      twai_message_t r;
      uint32_t t0 = millis();
      while (millis() - t0 < 50 && twai_receive(&r, pdMS_TO_TICKS(10)) == ESP_OK) {
        if (r.identifier >= ID_REPLY_MIN && r.identifier <= ID_REPLY_MAX && replies < 4) {
          replies++;
          olog("[obd]   ECU reply %03lX: %02X %02X %02X %02X %02X %02X %02X %02X\n", (unsigned long)r.identifier,
               r.data[0], r.data[1], r.data[2], r.data[3], r.data[4], r.data[5], r.data[6], r.data[7]);
        }
        if (r.identifier == ID_FUNCTIONAL && !memcmp(r.data, m.data, 8)) { good++; break; }
      }
    }
    twai_status_info_t s = {};
    twai_get_status_info(&s);
    olog("[obd]   %d of %d frames came back; bus errors %lu, tx errors %lu, rx errors %lu, state %d\n", good, N,
         (unsigned long)s.bus_error_count, (unsigned long)s.tx_error_counter, (unsigned long)s.rx_error_counter,
         (int)s.state);
    if (good == N && !s.bus_error_count) olog("[obd]   PASS: ESP32 -> SN65HVD230 -> bus -> back works\n");
    else if (good) olog("[obd]   PARTLY: some frames lost - loose wire? no 120 ohm on the bench bus?\n");
    else olog("[obd]   FAIL: nothing came back - check 3V3/GND to the module, CTX on GPIO44, CRX on GPIO43\n");
    twai_stop();
    twai_driver_uninstall();
  }
  if (!canBegin()) setState(OBD_CAN_FAILED);
  txFailsInRow = 0;
}

// Listen-only: the controller sends nothing at all, not even ACKs. Counts the car's own frames
// (any ID) and receive errors: traffic + no errors = bus alive and wired right; errors = CAN-H /
// CAN-L swapped or a bad contact; nothing at all = bus asleep (ignition off) or not connected.
static volatile bool sniffWanted = false;
void requestSniff() {
  if (elm) olog("[obd] sniff: the CAN transceiver isn't used (obd_elm = 1)\n");
  else sniffWanted = true;
}

static void sniff() {
  at("sniff");
  olog("[obd] sniff: listen-only, 3 s\n");
  twai_stop();
  twai_driver_uninstall();
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX, TWAI_MODE_LISTEN_ONLY);
  g.rx_queue_len = 32;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  esp_err_t e = twai_driver_install(&g, &t, &f);
  if (e == ESP_OK) e = twai_start();
  if (e != ESP_OK) {
    olog("[obd]   FAIL: driver in listen-only mode: %s\n", esp_err_to_name(e));
  } else {
    constexpr int MAXID = 24;
    uint32_t ids[MAXID], cnt[MAXID];
    uint8_t last[MAXID][8];
    int nIds = 0, frames = 0;
    const uint32_t t0 = millis();
    twai_message_t m;
    while (millis() - t0 < 3000) {
      if (twai_receive(&m, pdMS_TO_TICKS(50)) != ESP_OK) continue;
      frames++;
      int i = 0;
      while (i < nIds && ids[i] != m.identifier) i++;
      if (i == nIds && nIds < MAXID) { ids[nIds] = m.identifier; cnt[nIds] = 0; nIds++; }
      if (i < nIds) { cnt[i]++; memcpy(last[i], m.data, 8); }
    }
    twai_status_info_t s = {};
    twai_get_status_info(&s);
    olog("[obd]   %d frames, %d IDs; rx errors %lu, bus errors %lu, rx missed %lu\n", frames, nIds,
         (unsigned long)s.rx_error_counter, (unsigned long)s.bus_error_count, (unsigned long)s.rx_missed_count);
    for (int i = 0; i < nIds; i++)
      olog("[obd]   %03lX x%-4lu %02X %02X %02X %02X %02X %02X %02X %02X\n", (unsigned long)ids[i], (unsigned long)cnt[i],
           last[i][0], last[i][1], last[i][2], last[i][3], last[i][4], last[i][5], last[i][6], last[i][7]);
    if (frames && !s.bus_error_count) olog("[obd]   bus alive, wiring OK\n");
    else if (s.bus_error_count) olog("[obd]   errors: CAN-H / CAN-L swapped, a bad contact, or not 500 kbit/s\n");
    else olog("[obd]   silent: ignition off (bus asleep), or CAN-H / CAN-L not connected\n");
    twai_stop();
    twai_driver_uninstall();
  }
  if (!canBegin()) setState(OBD_CAN_FAILED);
  txFailsInRow = 0;
}

// ------------------------------------------------------------------ listen-only bus log
// cfg.canListen: the controller never transmits; speed, rpm, lever and gear come from the car's own
// frames. With cfg.canLog as well, every frame whose ID is new or whose data changed is logged to
// /incl/can.txt as "seconds ID len data" (unchanged repeats are only counted). A summary goes to
// obd.txt every 10 s. The log is meant for finding the car's own speed / rpm frames.
static constexpr size_t CAN_BUF = 64 * 1024;
// canRing: PSRAM, allocated in begin() when listening; guarded by mux. Its dropped() counts the
// lines lost because the SD task was behind (or no card).

size_t takeCan(char* out, size_t size) { return takeFrom(canRing, out, size); }

static void canLine(const char* line, int n) {
  portENTER_CRITICAL(&mux);
  canRing.push(line, n);
  portEXIT_CRITICAL(&mux);
}

static void listenTask() {
  constexpr int MAXID = 96;
  struct Seen { uint32_t id, count; uint8_t len, data[8]; };
  const bool rawLog = plan.rawLog;
  Seen* seen = rawLog ? (Seen*)heap_caps_malloc(MAXID * sizeof(Seen), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;   // internal RAM is short
  if (rawLog && !seen) { olog("[obd] listen: no memory\n"); setState(OBD_CAN_FAILED); for (;;) vTaskDelay(portMAX_DELAY); }
  int nIds = 0;
  uint32_t frames = 0, logged = 0, overflowIds = 0, t10 = millis();
  if (rawLog) {
    char l[64];
    int n = snprintf(l, sizeof l, "# %.3f power-up / listen start: seconds ID len data\n", millis() * 1e-3);
    canLine(l, n);
  }
  setState(OBD_LISTEN);
  for (;;) {
    if (testWanted || sniffWanted) {   // sniff = a 3 s per-ID summary; the log keeps going after it
      if (testWanted) selfTest(); else sniff();
      testWanted = false;
      sniffWanted = false;
    }
    at("listen");
    twai_status_info_t s;
    if (twai_get_status_info(&s) == ESP_OK && s.state == TWAI_STATE_STOPPED) twai_start();
    twai_message_t m;
    if (twai_receive(&m, pdMS_TO_TICKS(100)) == ESP_OK && !m.rtr) {
      frames++;
      const uint8_t len = m.data_length_code > 8 ? 8 : m.data_length_code;
      float v;   // speed and rpm straight from the car's own frames (obdproto::toyota::broadcast)
      if (!m.extd) switch (obdproto::toyota::broadcast(m.identifier, m.data, len, v)) {
        case obdproto::toyota::BC_SPEED: store(data.speedKmh, data.speedMs, v); break;
        case obdproto::toyota::BC_RPM: store(data.rpm, data.rpmMs, v); break;
        default: break;
      }
      if (!m.extd) takeShifter(m.identifier, m.data, len);
      if (rawLog) {
        int i = 0;
        while (i < nIds && seen[i].id != m.identifier) i++;
        bool changed = true;
        if (i < nIds) {
          changed = seen[i].len != len || memcmp(seen[i].data, m.data, len) != 0;
        } else if (nIds < MAXID) {
          seen[nIds].id = m.identifier;
          seen[nIds].count = 0;
          nIds++;
        } else {
          overflowIds++;   // more IDs than the table holds: logged every time
          i = -1;
        }
        if (i >= 0) {
          seen[i].count++;
          seen[i].len = len;
          memcpy(seen[i].data, m.data, len);
        }
        if (changed) {
          char l[64];
          int n = snprintf(l, sizeof l, "%.3f %0*lX %u", millis() * 1e-3, m.extd ? 8 : 3,
                           (unsigned long)m.identifier, len);
          for (int k = 0; k < len; k++) n += snprintf(l + n, sizeof l - n, " %02X", m.data[k]);
          l[n++] = '\n';
          canLine(l, n);
          logged++;
        }
      }
    }
    if (millis() - t10 >= 10000) {
      const float dt = (millis() - t10) * 1e-3f;
      t10 = millis();
      twai_get_status_info(&s);
      olog("[obd] listen: %.0f frames/s, %d IDs, %.0f logged/s; rx errors %lu, bus errors %lu, rx missed %lu, "
           "SD lines dropped %lu%s\n", frames / dt, nIds, logged / dt, (unsigned long)s.rx_error_counter,
           (unsigned long)s.bus_error_count, (unsigned long)s.rx_missed_count, (unsigned long)canRing.dropped(),
           frames ? "" : " - bus silent: ignition off, or CAN-H / CAN-L not connected");
      frames = logged = 0;
      if (overflowIds) { olog("[obd] listen: %lu frames of IDs beyond the first %d\n", (unsigned long)overflowIds, MAXID); overflowIds = 0; }
    }
  }
}

// ------------------------------------------------------------------ task
// Talk to the car: find the engine ECU, then poll. CAN: never returns. ELM: returns when the
// adapter disconnects.
static void session() {
  bool live = false;
  int fails = 0;
  int attempts = 0;   // searches without an answer (logged first and every 20th)
  uint32_t lastLog = 0;
  int slow = 0;
  static const uint8_t slowPids[] = {0x05, 0x0F, 0x04, 0x11, 0x42};

  for (;;) {
    if (clearWanted && !live) {   // never later, when the car is back
      clearWanted = false;
      clearResult = CLEAR_FAILED;
    }
    if (elm) {
      if (!obdelm::connected()) return;
    } else {
      if (testWanted || sniffWanted) {
        if (testWanted) selfTest(); else sniff();
        testWanted = false;
        sniffWanted = false;
        live = false;
        continue;
      }
      if (!busOk()) {
        live = false;
        vTaskDelay(pdMS_TO_TICKS(500));
        continue;
      }
      if (txFailsInRow >= TX_FAIL_LIMIT) {
        olog("[obd] %d sends in a row failed - transmitting nothing for %lu s (CAN wiring / stub?)\n", txFailsInRow,
             (unsigned long)(TX_BACKOFF_MS / 1000));
        setState(OBD_BUS_ERROR);
        live = false;
        txFailsInRow = 0;
        for (uint32_t t = 0; t < TX_BACKOFF_MS / 100 && !testWanted && !sniffWanted; t++) vTaskDelay(pdMS_TO_TICKS(100));
        continue;
      }
    }
    if (!live) {
      setState(OBD_INIT);
      bool verbose = attempts % 20 == 0;
      if (!discover(verbose)) {
        setState(OBD_NO_ECU);
        at("wait (no ECU)");
        if (verbose) olog("[obd] no answer from the car - ignition on? (attempt %d)\n", attempts + 1);
        attempts++;
        for (int i = 0; i < OBD_RETRY_MS / 100 && !testWanted && !sniffWanted; i++) vTaskDelay(pdMS_TO_TICKS(100));
        continue;
      }
      live = true;
      fails = 0;
      attempts = 0;
      clearValues();
      hashDA = hashE6 = hashD9 = 0;   // the probe log shows each block again after a restart
      setDtcs(Dtcs());
      dtcHash = 0;
      setState(OBD_LIVE);
      dtcWanted = false;   // asked of the car before this one
      detectToyota();
      if (plan.probe) plog("[probe] car answering on %03lX%s\n", (unsigned long)ecuRx, toyota ? ", gear from 21DA" : "");
    }

    // speed, rpm, airflow every round, one slow value each round; speed and rpm only while the
    // car's own frames don't bring them (half the requests: fewer collisions with other testers)
    const uint32_t t0 = millis();
    bool ok = true;
    if (!fresh(bcSpeedMs, BC_FRESH_MS)) ok = poll(0x0D);
    if (!fresh(bcRpmMs, BC_FRESH_MS)) ok = poll(0x0C) && ok;
    ok = poll(0x10) && ok;
    ok = poll(slowPids[slow % sizeof slowPids]) && ok;
    // ELM: the adapter measures the battery itself when the car has no PID 42
    float v;
    if (elm && !isSupported(0x42) && slow % 8 == 0 && obdelm::volts(v)) store(data.volts, data.voltsMs, v);
    slow++;
    if (toyota && ok && (plan.probe || !fresh(bcShiftMs, BC_FRESH_MS))) toyotaStep();   // 2D0 brings both

    // fault codes: on request only
    if (clearWanted) {
      clearWanted = false;
      if (millis() - clearAskedMs < 3000) clearDtcs();   // asked a moment ago, not before a long wait
      else clearResult = CLEAR_FAILED;
    } else if (dtcWanted && ok) {
      readDtcs();
      dtcWanted = false;   // after it: what was asked meanwhile is answered by this read
    }

    fails = ok ? 0 : fails + 1;
    if (fails >= 5) {   // car stopped answering (engine off?) -> search again
      olog("[obd] car stopped answering\n");
      clearValues();
      live = false;
      continue;
    }
    if (millis() - lastLog > 2000) {
      lastLog = millis();
      logStatus();
      if (!elm) logRxLost();
    }
    at("round pause");
    const uint32_t dt = millis() - t0;
    vTaskDelay(pdMS_TO_TICKS(dt < OBD_ROUND_MS ? OBD_ROUND_MS - dt : 1));
  }
}

// ELM adapter: find it, connect, set it up, talk to the car until it disconnects; again.
static void elmTask() {
  for (;;) {
    if (clearWanted) { clearWanted = false; clearResult = CLEAR_FAILED; }   // no adapter
    setState(OBD_SCANNING);
    at("scan (ELM)");
    if (!obdelm::find()) { vTaskDelay(pdMS_TO_TICKS(OBD_RETRY_MS)); continue; }
    setState(OBD_CONNECTING);
    at("connect (ELM)");
    if (obdelm::connect()) {
      session();
      obdelm::disconnect();
      clearValues();
      olog("[obd] adapter disconnected\n");
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

static void task(void*) {
  if (elm) elmTask();               // never returns
  if (!plan.transmit) listenTask();  // never returns
  session();
}

// Stack in PSRAM (internal RAM is short). The task does no flash access itself; while the
// display pauses for a flash write (no SD card) it is simply not scheduled.
bool begin() {
  const auto psram = [](size_t n) { return (char*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); };
  logRing.init(psram(LOG_BUF), LOG_BUF);
  elm = cfg.obdElm;
  plan = obdproto::canPlan(cfg.canListen, cfg.canLog, cfg.obdProbe, BENCH);
  if (elm) plan.rawLog = plan.selfTest = false;   // the transceiver is unused; the probe works through the adapter
  if (elm && BENCH) plan.probe = cfg.obdProbe;
  if (plan.probe) probeRing.init(psram(PROBE_BUF), PROBE_BUF);
  if (cfg.obdProbe && !plan.probe)
    olog("[obd] obd_probe ignored: %s\n", BENCH ? "can_listen = 1 never asks the car" : "bench firmware only (pio run -e bench)");
  if (cfg.canLog && !plan.rawLog) olog("[obd] can_log ignored: the bus log needs can_listen = 1 and the CAN transceiver\n");
  if (elm) {
    obdelm::begin(olog);
    olog("[obd] OBD through a Bluetooth ELM327 adapter (obd_elm = 1), CAN transceiver unused\n");
  } else {
    if (plan.rawLog) canRing.init(psram(CAN_BUF), CAN_BUF);
    if (!canBegin()) { setState(OBD_CAN_FAILED); return true; }   // its own state on the screen
    canUp = true;
  }
  if (xTaskCreatePinnedToCoreWithCaps(task, "obd", 6144, nullptr, 2, &taskHandle, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS)
    return true;
  taskHandle = nullptr;
  setState(OBD_CAN_FAILED);
  return false;
}

}  // namespace obd
