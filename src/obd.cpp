#include "obd.h"
#include "config.h"
#include "settings.h"
#include <Arduino.h>
#include <driver/twai.h>
#include <soc/twai_struct.h>
#include <stdarg.h>
#include <string.h>

namespace obd {

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static Data data;

// ------------------------------------------------------------------ diagnostics log
// Everything about the connection goes to Serial and into a buffer that the SD task
// appends to /incl/obd.txt, so a test drive without a laptop can be read afterwards.
static constexpr size_t LOG_BUF = 4096;
static char* logBuf = nullptr;   // PSRAM (internal RAM is short), allocated in begin()
static size_t logLen = 0;   // guarded by mux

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
  if (logBuf && logLen + t + n < LOG_BUF) {   // full: drop (the SD task empties it every few seconds)
    memcpy(logBuf + logLen, ts, t);
    memcpy(logBuf + logLen + t, line, n);
    logLen += t + n;
  }
  portEXIT_CRITICAL(&mux);
}

size_t takeLog(char* out, size_t size) {
  portENTER_CRITICAL(&mux);
  size_t n = logLen < size ? logLen : size;
  if (n) memcpy(out, logBuf, n);
  memmove(logBuf, logBuf + n, logLen - n);
  logLen -= n;
  portEXIT_CRITICAL(&mux);
  return n;
}

static void setState(State s) {
  portENTER_CRITICAL(&mux);
  data.state = s;
  portEXIT_CRITICAL(&mux);
}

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

void printStatus() {
  twai_status_info_t s = {};
  esp_err_t e = twai_get_status_info(&s);
  Serial.printf("[obd] state %d, task at \"%s\" for %lu ms; CAN %s: ctrl state %d, tx err %lu, rx err %lu, "
                "bus errors %lu, arb lost %lu, tx failed %lu, rx queued %lu, rx missed %lu\n",
                (int)latest().state, where, (unsigned long)(millis() - whereMs), esp_err_to_name(e), (int)s.state,
                (unsigned long)s.tx_error_counter, (unsigned long)s.rx_error_counter, (unsigned long)s.bus_error_count,
                (unsigned long)s.arb_lost_count, (unsigned long)s.tx_failed_count, (unsigned long)s.msgs_to_rx,
                (unsigned long)s.rx_missed_count);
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
static constexpr uint32_t ID_FUNCTIONAL = 0x7DF, ID_REPLY_MIN = 0x7E8, ID_REPLY_MAX = 0x7EF;

static bool canBegin() {
  const bool listen = cfg.canListen;
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX,
                                                        listen ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL);
  g.tx_queue_len = listen ? 0 : 2;
  g.rx_queue_len = listen ? 64 : 16;   // listen: the whole bus, ~530 frames/s on the 4Runner
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  // single filter, standard frame: ID in bits 31..21; mask bit 1 = don't care (low 3 ID bits, RTR, data)
  twai_filter_config_t f = {ID_REPLY_MIN << 21, (0x7u << 21) | 0x1FFFFF, true};
  if (listen) f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  esp_err_t e = twai_driver_install(&g, &t, &f);
  if (e == ESP_OK) e = twai_start();
  olog("[obd] CAN 500k%s on TX %d / RX %d: %s\n", listen ? " listen-only" : "", PIN_CAN_TX, PIN_CAN_RX,
       esp_err_to_name(e));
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

static void drain() {
  twai_message_t m;
  while (twai_receive(&m, 0) == ESP_OK) {}
}

static bool sendFrame(uint32_t id, const uint8_t* d, int n) {
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = 8;   // always 8, padded: some ECUs ignore shorter frames
  // Single shot: no automatic resend. Without the car (nobody ACKs) the controller would
  // otherwise repeat the frame endlessly, an error interrupt storm that starves the touch I2C.
  // A lost request is simply asked again next round.
  m.ss = 1;
  memcpy(m.data, d, n);
  if (twai_transmit(&m, pdMS_TO_TICKS(20)) == ESP_OK) return true;
  twai_clear_transmit_queue();   // nobody ACKs (bus unpowered): don't let frames pile up
  return false;
}

// Our frames failing on a bus that has traffic means the car's ECUs can't read them (bad stub,
// wiring, transceiver): each attempt is an error frame on the car's bus (ABS/VSC live there too).
// After TX_FAIL_LIMIT failures in a row, transmit nothing for TX_BACKOFF_MS.
static constexpr int TX_FAIL_LIMIT = 5;
static constexpr uint32_t TX_BACKOFF_MS = 30000;
static int txFailsInRow = 0;
static uint32_t lastTxFailed = 0;
static void countTx() {
  twai_status_info_t s;
  if (twai_get_status_info(&s) != ESP_OK) return;
  if (s.tx_failed_count != lastTxFailed) txFailsInRow += (int)(s.tx_failed_count - lastTxFailed);
  else if (s.msgs_to_tx == 0) txFailsInRow = 0;
  lastTxFailed = s.tx_failed_count;
}

static uint32_t ecuRx = 0;   // the engine computer's reply ID once found (7E8 normally), 0 = not yet

// One request (single frame, up to 7 bytes) -> the reply payload (SID + 0x40 ...) in `out`.
// Multi-frame replies (ISO-TP first frame + consecutive frames) are put together; flow
// control goes back to the replying ECU. Returns the payload length, 0 = no (complete) answer.
static int request(const uint8_t* req, int n, uint8_t* out, int cap, uint32_t timeoutMs = OBD_REPLY_TIMEOUT_MS) {
  at("request");
  uint8_t f[8] = {(uint8_t)n};
  memcpy(f + 1, req, n);
  drain();
  if (!sendFrame(ecuRx ? ecuRx - 8 : ID_FUNCTIONAL, f, 8)) return 0;
  const uint8_t sid = req[0] + 0x40;
  uint32_t t0 = millis(), wait = timeoutMs;
  int total = 0, got = 0;
  uint8_t seq = 0;
  uint32_t from = 0;
  twai_message_t m;
  for (;;) {
    const uint32_t el = millis() - t0;
    if (el >= wait || twai_receive(&m, pdMS_TO_TICKS(wait - el)) != ESP_OK) break;
    if (m.extd || m.rtr || m.data_length_code < 2) continue;
    if (ecuRx ? m.identifier != ecuRx : (m.identifier < ID_REPLY_MIN || m.identifier > ID_REPLY_MAX)) continue;
    if (from && m.identifier != from) continue;   // mid multi-frame: only that ECU
    const uint8_t* d = m.data;
    const uint8_t pci = d[0] >> 4;
    if (!total && pci == 0) {   // single frame
      int len = d[0] & 0x0F;
      if (len < 1 || len > 7) continue;
      if (d[1] == 0x7F && d[2] == req[0]) {   // negative response
        if (d[3] == 0x78) { t0 = millis(); wait = 5000; continue; }   // "response pending"
        return 0;
      }
      if (d[1] != sid || (n >= 2 && d[2] != req[1])) continue;   // someone else's reply
      len = len < cap ? len : cap;
      memcpy(out, d + 1, len);
      if (!ecuRx) ecuRx = m.identifier;
      return len;
    }
    if (!total && pci == 1) {   // first frame: 12-bit length, 6 data bytes
      total = (d[0] & 0x0F) << 8 | d[1];
      if (total < 7 || d[2] != sid || (n >= 2 && d[3] != req[1])) { total = 0; continue; }
      from = m.identifier;
      got = 0;
      for (int i = 2; i < 8; i++) if (got < cap) out[got++] = d[i]; else got++;
      static const uint8_t fc[8] = {0x30, 0x00, 0x00};   // continue, no block limit, no gap
      if (!sendFrame(from - 8, fc, 8)) return 0;
      seq = 1;
      t0 = millis(); wait = OBD_REPLY_TIMEOUT_MS;
      continue;
    }
    if (total && pci == 2) {   // consecutive frame
      if ((d[0] & 0x0F) != (seq & 0x0F)) return 0;   // lost a frame
      seq++;
      for (int i = 1; i < 8 && got < total; i++) { if (got < cap) out[got] = d[i]; got++; }
      if (got >= total) {
        if (!ecuRx) ecuRx = from;
        return total < cap ? total : cap;
      }
      t0 = millis();
    }
  }
  return 0;
}

// ------------------------------------------------------------------ mode 01
static uint8_t supported[12];   // bitmap of mode-01 PIDs 0x01..0x60 (bit for PID p at [(p-1)/8])
static bool isSupported(uint8_t pid) {
  if (pid == 0) return true;
  uint8_t i = pid - 1;
  return i < 96 && (supported[i / 8] & (0x80 >> (i % 8)));
}

// 0100: does anything answer, and which ECU is the engine? Functional request: every OBD ECU
// may reply. Listen for the whole window and prefer 7E8 (the engine by convention).
static bool discover(bool verbose) {
  at("discover");
  uint8_t f[8] = {2, 0x01, 0x00};
  ecuRx = 0;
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
  uint8_t bits[4];
  twai_message_t m;
  while (millis() - t0 < OBD_REPLY_TIMEOUT_MS) {
    if (twai_receive(&m, pdMS_TO_TICKS(10)) != ESP_OK) continue;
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
  olog("[obd] engine ECU %03lX, supported PIDs:%s\n", (unsigned long)ecuRx, list);
  return true;
}

static void store(float& v, uint32_t& ms, float x) {
  portENTER_CRITICAL(&mux);
  v = x; ms = millis();
  portEXIT_CRITICAL(&mux);
}

// Read one PID; false on no answer (an unsupported PID counts as fine).
static bool poll(uint8_t pid) {
  if (!isSupported(pid)) return true;
  const uint8_t q[2] = {0x01, pid};
  uint8_t b[8];
  const int need = (pid == 0x0C || pid == 0x10 || pid == 0x42) ? 4 : 3;
  if (request(q, 2, b, sizeof b) < need) return false;
  const uint8_t A = b[2], B = b[3];
  switch (pid) {
    case 0x0D: store(data.speedKmh, data.speedMs, A); break;
    case 0x0C: store(data.rpm, data.rpmMs, (A * 256 + B) / 4.f); break;
    case 0x05: store(data.coolantC, data.coolantMs, A - 40.f); break;
    case 0x0F: store(data.intakeC, data.intakeMs, A - 40.f); break;
    case 0x04: store(data.loadPct, data.loadMs, A * 100.f / 255.f); break;
    case 0x11: store(data.throttlePct, data.throttleMs, A * 100.f / 255.f); break;
    case 0x10: store(data.mafGs, data.mafMs, (A * 256 + B) / 100.f); break;
    case 0x42: store(data.volts, data.voltsMs, (A * 256 + B) / 1000.f); break;
  }
  return true;
}

// ------------------------------------------------------------------ Toyota data blocks
// A 2005 Toyota gives the gear only through its own mode-21 "data blocks" (21 xx) of the engine
// ECU (7E0 -> 7E8), which also runs the gearbox: block 21DA byte A = current gear (1..5, found
// by probing). The selector comes from blocks 21E6 and 21D9 (see toyotaStep). With cfg.obdProbe,
// these blocks are logged to probe.txt whenever they change, with speed, rpm, throttle, gear
// and selector.
static constexpr size_t PROBE_BUF = 16384;
static char* probeBuf = nullptr;   // PSRAM; guarded by mux
static size_t probeLen = 0;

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
  if (probeBuf && probeLen + t + n < PROBE_BUF) {
    memcpy(probeBuf + probeLen, ts, t);
    memcpy(probeBuf + probeLen + t, line, n);
    probeLen += t + n;
  }
  portEXIT_CRITICAL(&mux);
}

size_t takeProbe(char* out, size_t size) {
  portENTER_CRITICAL(&mux);
  size_t n = probeLen < size ? probeLen : size;
  if (n) memcpy(out, probeBuf, n);
  memmove(probeBuf, probeBuf + n, probeLen - n);
  probeLen -= n;
  portEXIT_CRITICAL(&mux);
  return n;
}

static bool toyota = false;    // engine ECU (7E8) answers 21DA

// One data block: reply payload "61 lid A B C ..." in b, length returned (0 = no answer).
static int readBlock(uint8_t lid, uint8_t* b, int cap) {
  const uint8_t q[2] = {0x21, lid};
  return request(q, 2, b, cap);
}

// 21DA byte A -> gear (1..5)
static bool readGear(uint8_t* b, int cap, int* len) {
  *len = readBlock(0xDA, b, cap);
  if (*len < 3) return false;
  portENTER_CRITICAL(&mux);
  data.gear = b[2]; data.gearMs = millis();
  portEXIT_CRITICAL(&mux);
  return true;
}

static void detectToyota() {
  uint8_t b[64];
  int n;
  toyota = ecuRx == ID_REPLY_MIN && (readGear(b, sizeof b, &n) || readGear(b, sizeof b, &n));
  if (toyota) olog("[obd] Toyota gear (21DA) available\n");
}

// Selector (found by moving the lever through P R N D 4 3 2 L, parked, engine running):
//   21E6 byte A bit 0x10 set -> P or N (neutral start switch; the ECU has no separate P input,
//                               no block tells P from N). Bit 0x04 is the brake pedal.
//   21D9 bytes C, D (multi-frame; frame 1 holds the gearbox temperature):
//     R 04 00   D 00 04   4 00 06   3 00 01   2 02 00   L 03 00
static uint32_t hashDA = 0, hashE6 = 0, hashD9 = 0;

// 21D9 bytes C, D -> 'R' 'D' '4' '3' '2' 'L', 0 = no lever switch closed (between positions)
static char rangeFromD9(uint8_t c, uint8_t d) {
  if (c == 0x04) return 'R';
  if (c == 0x03) return 'L';
  if (c == 0x02) return '2';
  if (d & 0x02) return '4';
  if (d & 0x04) return 'D';
  if (d & 0x01) return '3';
  return 0;
}

static void logBlock(uint8_t lid, uint32_t& hash, const uint8_t* b, int n) {
  if (!cfg.obdProbe) return;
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
  uint8_t b[64];
  int n;
  if (readGear(b, sizeof b, &n)) logBlock(0xDA, hashDA, b, n);
  n = readBlock(0xE6, b, sizeof b);
  if (n < 3) return;
  logBlock(0xE6, hashE6, b, n);
  char sel = 'N';
  if (!(b[2] & 0x10)) {
    n = readBlock(0xD9, b, sizeof b);
    if (n < 6) return;
    logBlock(0xD9, hashD9, b, n);
    sel = rangeFromD9(b[4], b[5]);   // 61 D9 A B C D
    if (!sel) return;   // lever between positions: keep the last one
  }
  portENTER_CRITICAL(&mux);
  data.selector = sel; data.selectorMs = millis();
  portEXIT_CRITICAL(&mux);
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
void requestSelfTest() { testWanted = true; }

static void selfTest() {
  at("selfTest");
  if (cfg.canListen) {   // the loopback test transmits: not on the car's bus while asked to stay silent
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
  lastTxFailed = 0;   // fresh driver, fresh counters
  txFailsInRow = 0;
}

// Listen-only: the controller sends nothing at all, not even ACKs. Counts the car's own frames
// (any ID) and receive errors: traffic + no errors = bus alive and wired right; errors = CAN-H /
// CAN-L swapped or a bad contact; nothing at all = bus asleep (ignition off) or not connected.
static volatile bool sniffWanted = false;
void requestSniff() { sniffWanted = true; }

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
  lastTxFailed = 0;   // fresh driver, fresh counters
  txFailsInRow = 0;
}

// ------------------------------------------------------------------ listen-only bus log
// cfg.canListen: the controller never transmits. Every frame whose ID is new or whose data changed
// is logged to /incl/can.txt as "seconds ID len data" (unchanged repeats are only counted), with a
// summary in obd.txt every 10 s. Meant for finding the car's own speed / rpm frames.
static constexpr size_t CAN_BUF = 64 * 1024;
static char* canBuf = nullptr;   // PSRAM, allocated in begin() when listening
static size_t canLen = 0;        // guarded by mux
static uint32_t canDropped = 0;  // lines lost because the SD task was behind (or no card)

size_t takeCan(char* out, size_t size) {
  portENTER_CRITICAL(&mux);
  size_t n = canLen < size ? canLen : size;
  if (n) {
    memcpy(out, canBuf, n);
    memmove(canBuf, canBuf + n, canLen - n);
    canLen -= n;
  }
  portEXIT_CRITICAL(&mux);
  return n;
}

static void canLine(const char* line, int n) {
  portENTER_CRITICAL(&mux);
  if (canBuf && canLen + n <= CAN_BUF) { memcpy(canBuf + canLen, line, n); canLen += n; }
  else canDropped++;
  portEXIT_CRITICAL(&mux);
}

static void listenTask() {
  constexpr int MAXID = 96;
  struct Seen { uint32_t id, count; uint8_t len, data[8]; };
  Seen* seen = (Seen*)heap_caps_malloc(MAXID * sizeof(Seen), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);   // internal RAM is short
  if (!seen) { olog("[obd] listen: no memory\n"); setState(OBD_CAN_FAILED); for (;;) vTaskDelay(portMAX_DELAY); }
  int nIds = 0;
  uint32_t frames = 0, logged = 0, overflowIds = 0, t10 = millis();
  {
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
    if (millis() - t10 >= 10000) {
      const float dt = (millis() - t10) * 1e-3f;
      t10 = millis();
      twai_get_status_info(&s);
      olog("[obd] listen: %.0f frames/s, %d IDs, %.0f logged/s; rx errors %lu, bus errors %lu, rx missed %lu, "
           "SD lines dropped %lu%s\n", frames / dt, nIds, logged / dt, (unsigned long)s.rx_error_counter,
           (unsigned long)s.bus_error_count, (unsigned long)s.rx_missed_count, (unsigned long)canDropped,
           frames ? "" : " - bus silent: ignition off, or CAN-H / CAN-L not connected");
      frames = logged = 0;
      if (overflowIds) { olog("[obd] listen: %lu frames of IDs beyond the first %d\n", (unsigned long)overflowIds, MAXID); overflowIds = 0; }
    }
  }
}

// ------------------------------------------------------------------ task
static void task(void*) {
  if (cfg.canListen) listenTask();   // never returns

  bool live = false;
  int fails = 0;
  int attempts = 0;   // searches without an answer (logged first and every 20th)
  uint32_t lastLog = 0;
  int slow = 0;
  static const uint8_t slowPids[] = {0x05, 0x0F, 0x04, 0x11, 0x42};

  for (;;) {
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
    countTx();
    if (txFailsInRow >= TX_FAIL_LIMIT) {
      olog("[obd] %d sends in a row failed - transmitting nothing for %lu s (CAN wiring / stub?)\n", txFailsInRow,
           (unsigned long)(TX_BACKOFF_MS / 1000));
      setState(OBD_BUS_ERROR);
      live = false;
      txFailsInRow = 0;
      for (uint32_t t = 0; t < TX_BACKOFF_MS / 100 && !testWanted && !sniffWanted; t++) vTaskDelay(pdMS_TO_TICKS(100));
      twai_status_info_t s;
      if (twai_get_status_info(&s) == ESP_OK) lastTxFailed = s.tx_failed_count;
      continue;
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
      setState(OBD_LIVE);
      detectToyota();
      if (cfg.obdProbe) plog("[probe] car answering on %03lX%s\n", (unsigned long)ecuRx, toyota ? ", gear from 21DA" : "");
    }

    // speed, rpm, airflow every round, one slow value each round
    const uint32_t t0 = millis();
    bool ok = poll(0x0D);
    ok = poll(0x0C) && ok;
    ok = poll(0x10) && ok;
    ok = poll(slowPids[slow++ % sizeof slowPids]) && ok;
    if (toyota && ok) toyotaStep();

    fails = ok ? 0 : fails + 1;
    if (fails >= 5) {   // car stopped answering (engine off?) -> search again
      olog("[obd] car stopped answering\n");
      live = false;
      continue;
    }
    if (millis() - lastLog > 2000) { lastLog = millis(); logStatus(); }
    at("round pause");
    const uint32_t dt = millis() - t0;
    vTaskDelay(pdMS_TO_TICKS(dt < OBD_ROUND_MS ? OBD_ROUND_MS - dt : 1));
  }
}

// Stack in PSRAM (internal RAM is short). The task does no flash access itself; while the
// display pauses for a flash write (no SD card) it is simply not scheduled.
void begin() {
  logBuf = (char*)heap_caps_malloc(LOG_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (cfg.obdProbe) probeBuf = (char*)heap_caps_malloc(PROBE_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (cfg.canListen) canBuf = (char*)heap_caps_malloc(CAN_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!canBegin()) { setState(OBD_CAN_FAILED); return; }
  xTaskCreatePinnedToCoreWithCaps(task, "obd", 6144, nullptr, 2, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

}  // namespace obd
