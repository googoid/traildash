#include "air.h"
#include "config.h"
#include "settings.h"
#include <Arduino.h>
#include <stdio.h>
#include <string.h>

namespace air {

static constexpr uint16_t NO_CONN = 0xFFFF;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static pressure::Channel ch[AIR_LINK_CHANNELS];   // these four guarded by mux
static uint16_t supplyMv = 0;
static uint32_t packets = 0, lost = 0;
static uint32_t rxMs = 0;
static uint16_t nextSeq = 0;
static volatile uint16_t conn = NO_CONN;
static const char* volatile notice = nullptr;
static volatile uint8_t phoneResult = CAL_NONE;

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

void onPacket(const uint8_t* p, size_t n, uint16_t c) {
  if (n != AIR_LINK_SIZE || p[0] != AIR_LINK_VERSION || p[1] != AIR_LINK_CHANNELS) return;
  for (size_t at = 4; at < AIR_LINK_SIZE; at += 2)
    if (rd16(p + at) > AIR_LINK_MAX_MV) return;
  const uint16_t seq = rd16(p + 2);
  const bool ratiometric = settings::snapshot().airRatiometric;
  const uint32_t now = millis();
  portENTER_CRITICAL(&mux);
  const bool newConn = conn != c;
  if (!newConn) {
    const uint16_t gap = (uint16_t)(seq - nextSeq);
    if (gap < 0x8000) lost += gap;
  }
  const uint32_t age = now - rxMs;
  conn = c;
  nextSeq = seq + 1;
  supplyMv = rd16(p + 4);
  for (int i = 0; i < AIR_LINK_CHANNELS; i++) {
    if (newConn || age >= AIR_STALE_MS) ch[i] = {};   // start from the new value, no ramp from an old one
    ch[i].update(rd16(p + AIR_LINK_HDR + 2 * i), supplyMv, age * 1e-3f, ratiometric);
  }
  packets++;
  rxMs = now;
  portEXIT_CRITICAL(&mux);
  if (newConn) Serial.printf("[air] sensor connected (handle %u)\n", c);
}

void onDisconnect(uint16_t c) {
  portENTER_CRITICAL(&mux);
  const bool ours = conn != NO_CONN && c == conn;
  if (ours) conn = NO_CONN;
  portEXIT_CRITICAL(&mux);
  if (ours) Serial.println("[air] sensor disconnected");
}

bool isAirConn(uint16_t c) { return c != NO_CONN && c == conn; }
bool connected() { return conn != NO_CONN; }

static pressure::Cal calOf(const Settings& s, int i) { return {s.airZeroMv[i], s.airGain[i]}; }

static Data read(const Settings& s) {
  Data d;
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < AIR_LINK_CHANNELS; i++) {
    d.status[i] = ch[i].status;
    d.steady[i] = ch[i].steady();
    d.psi[i] = ch[i].psi(calOf(s, i));
    d.mv[i] = ch[i].mv;
  }
  d.supplyMv = supplyMv;
  d.packets = packets;
  d.lost = lost;
  d.live = conn != NO_CONN && millis() - rxMs < AIR_STALE_MS;
  portEXIT_CRITICAL(&mux);
  return d;
}

Data latest() { return read(settings::snapshot()); }

// ------------------------------------------------------------------ calibration
static const char* const SIDE[AIR_LINK_CHANNELS] = {"left", "right"};

static CalResult finish(CalResult r, int side, const char* left, const char* right) {
  notice = r == CAL_OK ? (side ? right : left)
         : r == CAL_NO_READING ? "NO READING"
         : r == CAL_UNSTEADY ? "NOT STEADY, WAIT"
         : r == CAL_OUT_OF_RANGE ? "TOO FAR OFF" : "NOT CHANGED";
  return r;
}

static CalResult store(int side, float zeroMv, float gain) {
  char text[64];
  snprintf(text, sizeof text, "air_zero_%s=%.1f\nair_gain_%s=%.4f\n", SIDE[side], zeroMv, SIDE[side], gain);
  if (!settings::update(text)) return CAL_OUT_OF_RANGE;
  Serial.printf("[air] %s calibrated: zero %.1f mV, gain %.4f\n", SIDE[side], zeroMv, gain);
  return CAL_OK;
}

static bool sideOk(int side) { return side >= 0 && side < AIR_LINK_CHANNELS; }

static CalResult readingFor(const Data& d, int side) {
  return !d.ok(side) ? CAL_NO_READING : !d.steady[side] ? CAL_UNSTEADY : CAL_OK;
}

CalResult setZero(int side) {
  if (!sideOk(side)) return CAL_BAD_COMMAND;
  const Settings s = settings::snapshot();
  const Data d = read(s);
  CalResult r = readingFor(d, side);
  if (r == CAL_OK) r = pressure::validZero(d.mv[side]) ? store(side, d.mv[side], s.airGain[side]) : CAL_OUT_OF_RANGE;
  return finish(r, side, "LEFT ZERO SET", "RIGHT ZERO SET");
}

CalResult setGauge(int side, float psi) {
  if (!sideOk(side)) return CAL_BAD_COMMAND;
  const Settings s = settings::snapshot();
  const Data d = read(s);
  CalResult r = readingFor(d, side);
  if (r == CAL_OK) {
    const float gain = pressure::gainFor(d.mv[side], s.airZeroMv[side], psi);
    const bool ok = psi >= pressure::GAUGE_MIN_PSI && psi <= pressure::GAUGE_MAX_PSI && pressure::validGain(gain);
    r = ok ? store(side, s.airZeroMv[side], gain) : CAL_OUT_OF_RANGE;
  }
  return finish(r, side, "LEFT MATCHED", "RIGHT MATCHED");
}

CalResult resetCal(int side) {
  if (!sideOk(side)) return CAL_BAD_COMMAND;
  return finish(store(side, pressure::ZERO_MV, 1), side, "LEFT CAL RESET", "RIGHT CAL RESET");
}

const char* takeNotice() { return __atomic_exchange_n(&notice, (const char*)nullptr, __ATOMIC_ACQ_REL); }

// ------------------------------------------------------------------ phone app
size_t formatStatus(char* out, size_t size) {
  static const char* const STATUS[] = {"ok", "wire", "no_supply", "over"};
  static const char* const RESULT[] = {"none", "ok", "no_reading", "unsteady", "out_of_range", "bad_command"};
  const Settings s = settings::snapshot();
  const Data d = read(s);
  size_t len = 0;
  auto add = [&](int n) { len = n < 0 || len + n >= size ? size : len + n; };
  add(snprintf(out, size, "live=%d\nsupply=%u\nresult=%s\n", d.live, d.supplyMv, RESULT[phoneResult]));
  for (int i = 0; i < AIR_LINK_CHANNELS && len < size; i++)
    add(snprintf(out + len, size - len, "%s=%s\n%s_psi=%.1f\n%s_mv=%.0f\n%s_steady=%d\n%s_zero=%.1f\n%s_gain=%.4f\n",
                 SIDE[i], STATUS[d.status[i]], SIDE[i], d.psi[i], SIDE[i], d.mv[i], SIDE[i], d.ok(i) && d.steady[i],
                 SIDE[i], s.airZeroMv[i], SIDE[i], s.airGain[i]));
  return len < size ? len : 0;
}

void phoneCommand(const char* text) {
  char verb[8], side[8], extra;
  float psi = 0;
  CalResult r = CAL_BAD_COMMAND;
  const int n = sscanf(text, "%7[a-z]=%7[a-z]:%f%c", verb, side, &psi, &extra);
  if (n >= 2) {
    const int i = !strcmp(side, SIDE[0]) ? 0 : !strcmp(side, SIDE[1]) ? 1 : -1;
    const bool bare = n == 2 && strlen(text) == strlen(verb) + 1 + strlen(side);
    if (bare && !strcmp(verb, "zero")) r = setZero(i);
    else if (bare && !strcmp(verb, "reset")) r = resetCal(i);
    else if (n == 3 && !strcmp(verb, "gauge")) r = setGauge(i, psi);
  }
  phoneResult = r;
}

}  // namespace air
