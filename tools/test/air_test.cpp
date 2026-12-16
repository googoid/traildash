// Air bag pressure: packet (shared/air_link.h) -> pressure and calibration (src/air.cpp).
#include <Arduino.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include "air.h"
#include "config.h"
#include "settings.h"

using pressure::Cal;
using pressure::Channel;
static bool near(float a, float b, float tol = 0.06f) { return fabsf(a - b) <= tol; }

static void checkSensor() {
  Channel c;
  const Cal cal;
  auto settle = [&](float mv) { for (int i = 0; i < 100; i++) c.update(mv, 5000, 0.5f, true); };
  for (auto [mv, psi] : {std::pair{500.f, 0.f}, {2500.f, 50.f}, {4500.f, 100.f}, {321.f, 0.f}, {1300.f, 20.f}}) {
    settle(mv);
    assert(c.status == AIR_OK && near(c.psi(cal), psi));
  }
  // a fault shows at once, from a steady pressure, and recovers without a ramp
  settle(1700);
  c.update(0, 5000, 0.5f, true);
  assert(c.status == AIR_WIRE && c.psi(cal) == 0 && !c.steady());
  c.update(1700, 5000, 0.5f, true);
  assert(c.status == AIR_OK && near(c.psi(cal), 30));
  c.update(5000, 5000, 0.5f, true);
  assert(c.status == AIR_WIRE);
  c.update(4650, 5000, 0.5f, true);
  assert(c.status == AIR_OVER && c.psi(cal) == 0);
  c.update(1700, 0, 0.5f, true);
  assert(c.status == AIR_NO_SUPPLY && c.psi(cal) == 0);
  // output follows the supply: same pressure, same reading. Fixed output: the supply doesn't matter.
  for (float supply : {4700.f, 5000.f, 5300.f}) {
    Channel follows, fixed;
    follows.update(1700 * supply / 5000, supply, 0.5f, true);
    fixed.update(1700, supply, 0.5f, false);
    assert(near(follows.psi(cal), 30) && near(fixed.psi(cal), 30));
  }
  settle(1300);
  c.update(1700, 5000, 0.5f, true);
  assert(c.psi(cal) > 20 && c.psi(cal) < 25 && !c.steady());
}

static uint16_t seq = 0;
static void send(uint16_t l, uint16_t r, uint16_t conn = 7, uint16_t supply = 5000) {
  const uint16_t mv[2] = {l, r};
  uint8_t p[AIR_LINK_SIZE];
  airLinkPack(p, seq++, supply, mv);
  air::onPacket(p, sizeof p, conn);
}
static void settle(uint16_t l, uint16_t r) {
  for (int i = 0; i < 40; i++) { testMs += 500; send(l, r); }
}

static void checkLink() {
  testMs = 10000;
  assert(!air::latest().live && !air::connected());
  seq = 65535;
  send(1380, 0, 7, 4980);
  air::Data d = air::latest();
  assert(d.ok(0) && near(d.psi[0], 22.15f, 0.1f) && d.supplyMv == 4980);   // no ramp from zero
  assert(d.live && !d.ok(1) && d.status[1] == AIR_WIRE);
  assert(air::isAirConn(7) && !air::isAirConn(8) && !air::isAirConn(0xFFFF));
  send(1380, 0);                                  // wraps without a loss
  assert(air::latest().lost == 0);
  seq = 3;
  send(1380, 0);
  assert(air::latest().lost == 2 && air::latest().packets == 3);

  // malformed packets change nothing, and don't claim a connection
  auto rejected = [&](int at, uint8_t v, size_t n = AIR_LINK_SIZE) {
    const uint16_t mv[2] = {1380, 0};
    uint8_t p[AIR_LINK_SIZE];
    airLinkPack(p, 4, 4980, mv);
    if (at >= 0) p[at] = v;
    air::onPacket(p, n, 9);
    assert(air::latest().packets == 3 && air::isAirConn(7));
  };
  rejected(0, 1); rejected(1, 1); rejected(5, 0xFF); rejected(7, 0xFF); rejected(9, 0xFF);
  rejected(-1, 0, AIR_LINK_SIZE - 1); rejected(-1, 0, 0);

  testMs += AIR_STALE_MS - 1;
  assert(air::latest().live);
  testMs += 1;
  assert(!air::latest().live && !air::latest().ok(0));
  send(2500, 0);
  assert(air::latest().live && near(air::latest().psi[0], 50));   // after a gap: the new value at once
  air::onDisconnect(8);                           // someone else
  assert(air::latest().live);
  air::onDisconnect(7);
  assert(!air::latest().live && !air::connected());
  const uint32_t lost = air::latest().lost;
  seq = 0;
  send(1380, 0, 8);                               // restarted XIAO: no bogus loss
  assert(air::latest().live && air::latest().lost == lost);
  testMs = 0xFFFFFF00u;
  send(1380, 0, 8);
  testMs += 0x200;                                // clock wraparound
  assert(air::latest().live);
}

static std::string notice() { const char* n = air::takeNotice(); return n ? n : ""; }

static void checkCalibration() {
  cfg = Settings{};
  settle(321, 1300);
  assert(air::setZero(0) == air::CAL_OK && notice() == "LEFT ZERO SET" && notice() == "");
  assert(near(cfg.airZeroMv[0], 321, 0.2f) && cfg.airZeroMv[1] == 500 && near(air::latest().psi[0], 0));
  const uint32_t rev = settings::revision();
  assert(rev > 0);                                              // so it gets saved to the card
  assert(air::setZero(1) == air::CAL_OUT_OF_RANGE && notice() == "TOO FAR OFF");   // 20 psi in the bag
  settle(321, 700);
  assert(air::setZero(1) == air::CAL_OUT_OF_RANGE);             // 5 psi, the lowest normal pressure
  testMs += 500; send(321, 800);
  assert(air::setZero(1) == air::CAL_UNSTEADY);
  testMs += 500; send(321, 0);
  assert(air::setZero(1) == air::CAL_NO_READING && air::setGauge(1, 30) == air::CAL_NO_READING);
  assert(air::setZero(2) == air::CAL_BAD_COMMAND && air::setZero(-1) == air::CAL_BAD_COMMAND);

  settle(1480, 1700);                                           // left 29 psi above its own zero
  for (float bad : {0.f, 9.f, 20.f, 60.f, 101.f, -5.f, NAN, INFINITY})
    assert(air::setGauge(0, bad) == air::CAL_OUT_OF_RANGE && cfg.airGain[0] == 1);
  assert(settings::revision() == rev);
  assert(air::setGauge(0, 30) == air::CAL_OK && near(air::latest().psi[0], 30) && cfg.airGain[1] == 1);
  settle(321, 1700);
  assert(air::setGauge(0, 10) == air::CAL_OUT_OF_RANGE && near(air::latest().psi[0], 0));   // divides by ~0
  testMs += AIR_STALE_MS;
  assert(air::setZero(0) == air::CAL_NO_READING && air::resetCal(0) == air::CAL_OK);        // reset needs no sensor
  assert(cfg.airZeroMv[0] == 500 && cfg.airGain[0] == 1);
}

static bool has(const char* line) {
  char text[384] = "\n";
  const size_t n = air::formatStatus(text + 1, sizeof text - 1);
  assert(n && n == strlen(text + 1));
  return strstr(text, (std::string("\n") + line + "\n").c_str());
}

static void checkPhone() {
  cfg = Settings{};
  settle(540, 1660);
  air::phoneCommand("zero=left");
  assert(has("result=ok") && has("left_zero=540.0") && has("left_psi=0.0") && has("left=ok") && has("live=1"));
  air::phoneCommand("gauge=right:30");
  assert(has("result=ok") && has("right_psi=30.0") && has("right_steady=1"));
  air::phoneCommand("zero=right");
  assert(has("result=out_of_range") && has("right_zero=500.0"));
  for (const char* bad : {"", "zero", "zero=", "zero=both", "zero=left:3", "zero=left ", "gauge=left", "gauge=left:",
                          "gauge=left:30x", "erase=left", "zero=lefttttttttttt"}) {
    air::phoneCommand("reset=right");
    assert(has("result=ok"));
    air::phoneCommand(bad);
    assert(has("result=bad_command") && has("left_zero=540.0"));
  }
  air::phoneCommand("gauge=left:nan");
  assert(!has("result=ok") && has("left_gain=1.0000"));
  char tiny[20];
  assert(air::formatStatus(tiny, sizeof tiny) == 0);
  notice();
}

int main() {
  checkSensor();
  checkLink();
  checkCalibration();
  checkPhone();
  puts("air pressure tests passed");
}
