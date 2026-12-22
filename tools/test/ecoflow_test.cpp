// Host test for src/ecoflow_proto.h: real Delta 2 frames (nielsole/ecoflow-bt-reverse-engineering,
// states2/all-off*.md) and command frames (anton-ptashnik/ecoflow-api-py).
//   tools/test/run.sh
#include "ecoflow.h"
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include <string>
#include <math.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static std::vector<uint8_t> hex(const char* s) {
  std::vector<uint8_t> v;
  while (*s) { while (*s == ' ') s++; if (!*s) break; v.push_back((uint8_t)strtol(std::string(s, 2).c_str(), nullptr, 16)); s += 2; }
  return v;
}

// feed bytes in chunks of `chunk`, collect valid frames
static int feed(const std::vector<uint8_t>& in, size_t chunk, efproto::State& st, int* ems = nullptr, int* other = nullptr) {
  uint8_t buf[1024]; size_t n = 0; int frames = 0;
  for (size_t i = 0; i < in.size(); i += chunk) {
    size_t k = std::min(chunk, in.size() - i);
    memcpy(buf + n, in.data() + i, k); n += k;
    for (;;) {
      efproto::Frame f; bool ok;
      size_t used = efproto::take(buf, n, f, ok);
      if (!used) break;
      if (ok) {
        frames++;
        efproto::Kind kd = efproto::apply(f, st, 100);
        if (kd == efproto::EMS && ems) (*ems)++;
        if (kd == efproto::NONE && other) (*other)++;
      }
      memmove(buf, buf + used, n - used); n -= used;
    }
  }
  return frames;
}

int main() {
  using namespace efproto;
  // command frames: CRC-8 header + CRC-16
  const char* cmds[] = {
    "aa 02 07 00 de 0d 00 00 00 00 00 00 21 05 20 42 01 ff ff ff ff ff ff 6b 11",
    "aa 02 07 00 de 0d 00 00 00 00 00 00 21 05 20 42 00 ff ff ff ff ff ff 7b d1",
    "aa 02 01 00 a0 0d 00 00 00 00 00 00 21 05 20 51 01 32 c2",
    "aa 02 01 00 a0 0d 00 00 00 00 00 00 21 02 20 22 00 d7 46",
  };
  for (auto c : cmds) { State st; CHECK(feed(hex(c), 999, st) == 1); }

  // EMS (src 3, 0x20/0x02) + BMS (0x20/0x32) heartbeats from a real unit, three captures
  const char* ems[] = {
    "aa 02 2e 00 cd 2c 00 00 00 00 00 00 03 21 20 02 01 01 01 3f d8 00 00 a8 61 00 00 00 52 01 47 01 00 33 17 00 00 33 17 00 00 01 c1 a3 8d 42 03 00 00 01 01 8b cc 00 00 5b d4 00 00 00 03 5b 90 ea",
    "aa 02 2e 00 cd 2c 00 00 00 00 00 00 03 21 20 02 01 01 01 3f d8 00 00 a8 61 00 00 00 52 01 47 01 00 33 17 00 00 33 17 00 00 01 c1 a3 8d 42 03 00 00 01 01 86 cc 00 00 56 d4 00 00 00 03 5b 77 86",
    "aa 02 2e 00 cd 2c 00 00 00 00 00 00 03 21 20 02 01 01 01 3f d8 00 00 a8 61 00 00 00 52 01 47 01 00 33 17 00 00 33 17 00 00 01 c1 a3 8d 42 03 00 00 01 01 8c cc 00 00 5c d4 00 00 00 03 5b fc 5e",
  };
  const char* bms2 = "aa 02 45 00 af 2e 00 00 00 00 00 00 03 21 20 32 00 01 02 00 00 00 00 3b 01 0b 02 47 70 d0 00 00 bd ff ff ff 13 01 20 4e 00 00 11 34 00 00 85 49 00 00 03 00 00 00 00 07 0d 06 0d 13 13 13 13 00 00 20 4e 00 00 4f a5 8d 42 00 00 00 00 00 00 00 00 00 00 00 00 d5 de";
  for (auto e : ems) {
    State st; int nE = 0;
    CHECK(feed(hex(e), 20, st, &nE) == 1);   // 20-byte notifications (default MTU)
    CHECK(nE == 1);
    CHECK(fabsf(st.emsSoc.percent - 70.82f) < 0.01f);
    CHECK(st.chargeLimit == 82);
    CHECK(st.minToFull == -1 && st.minToEmpty == -1);   // 5939 = no estimate (all off)
    CHECK(st.inW < 0);   // PD not seen
  }
  {   // stream: garbage, EMS, BMS, half a frame, EMS again — byte by byte
    std::vector<uint8_t> s = hex("13 37 aa 00 42");
    auto a = hex(ems[1]), b = hex(bms2), c = hex(ems[2]);
    s.insert(s.end(), a.begin(), a.end());
    s.insert(s.end(), b.begin(), b.end());
    s.insert(s.end(), a.begin(), a.begin() + 30);
    s.insert(s.end(), c.begin(), c.end());
    State st; int nE = 0, nO = 0;
    int fr = feed(s, 1, st, &nE, &nO);
    CHECK(fr == 3); CHECK(nE == 2); CHECK(nO == 1);
  }
  {   // corrupt CRC: dropped
    auto a = hex(ems[0]); a[30] ^= 1;
    State st; CHECK(feed(a, 64, st) == 0); CHECK(st.emsSoc.percent < 0);
  }
  {   // synthetic PD heartbeat, length 0x85, XORed with seq[0] = 0x5A
    std::vector<uint8_t> p(0x85, 0);
    p[14] = 64; p[15] = 35; p[16] = 0; p[17] = 0x2C; p[18] = 0x01;   // 64 %, out 35 W, in 300 W
    p[112] = 0; p[116] = 0x2C; p[117] = 0x01;                         // AC 0, DC 300
    std::vector<uint8_t> f = {0xAA, 2, 0x85, 0, 0, 0x2C, 0x5A, 0, 0, 0, 0, 0, 0x02, 0x21, 0x20, 0x02};
    f[4] = crc8(f.data(), 4);
    for (auto x : p) f.push_back(x ^ 0x5A);
    uint16_t c = crc16(f.data(), f.size());
    f.push_back(c & 0xFF); f.push_back(c >> 8);
    State st; CHECK(feed(f, 20, st) == 1);
    CHECK(st.pdSoc.percent == 64 && st.outW == 35 && st.inW == 300 && st.acInW == 0 && st.dcInW == 300);
  }
  {   // advertisement: company B5B5, version, serial, status, product, ..., caps @22
    std::vector<uint8_t> m = {0xB5, 0xB5, 0x02};
    for (char ch : std::string("R331ZEB4ZE123456")) m.push_back(ch);
    m.insert(m.end(), {0x80, 0x0D, 0, 0, 0, 0x39});
    Advert a = parseAdvert(m.data(), m.size());
    CHECK(a.ok && isDelta2(a.sn) && std::string(a.sn) == "R331ZEB4ZE123456" && a.encType == 7);
    m.resize(2 + 19);
    a = parseAdvert(m.data(), m.size());
    CHECK(a.ok && a.encType == -1);
  }
  {   // building frames: must match the app's AC-on command byte for byte
    const uint8_t pl[7] = {0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    uint8_t out[64];
    size_t n = buildPacket(out, 0x21, 0x05, 0x20, 0x42, pl, 7);
    auto want = hex(cmds[0]);
    CHECK(n == want.size() && !memcmp(out, want.data(), n));
    n = buildPacket(out, 0x21, 0x35, 0x35, 0x89, nullptr, 0);   // auth status request
    State st; CHECK(n == 18 && feed(std::vector<uint8_t>(out, out + n), 5, st) == 1);
  }
  {   // EncPacket round trip, split and with garbage in front
    const uint8_t pl[3] = {0x01, 0x00, 0x42};
    uint8_t enc[32];
    size_t n = buildEnc(enc, 0, pl, 3);
    CHECK(n == 11 && enc[2] == 0x00 && enc[4] == 5);
    std::vector<uint8_t> s = {0x5A, 0x01, 0x02};
    s.insert(s.end(), enc, enc + n);
    size_t pos = 0; int got = 0;
    while (pos < s.size()) {
      uint8_t type; const uint8_t* p; uint16_t len; bool ok;
      size_t used = takeEnc(s.data() + pos, s.size() - pos, type, p, len, ok);
      if (!used) break;
      if (ok) { got++; CHECK(type == 0 && len == 3 && !memcmp(p, pl, 3)); }
      pos += used;
    }
    CHECK(got == 1);
    uint8_t type; const uint8_t* p; uint16_t len; bool ok;
    CHECK(takeEnc(enc, n - 1, type, p, len, ok) == 0);   // incomplete: wait
  }
  {   // key table position: seed {0x0F, 0xFF} is the last that fits a 65280-byte table
    const uint8_t a[2] = {0x0F, 0xFF}, b[2] = {0x10, 0xFF}, c[2] = {0x00, 0x01};
    CHECK(keyPos(a, 65280) == 65264);
    CHECK(keyPos(b, 65280) == -1);
    CHECK(keyPos(c, 65280) == 0);
  }
  {   // the real Delta 2 advertisement (serial anonymised): 97 %, encryption type 7
    std::vector<uint8_t> m = {0xB5, 0xB5, 0x13};
    for (char ch : std::string("R331ZEB4ZE000000")) m.push_back(ch);
    m.insert(m.end(), {0x61, 0x00, 0x01, 0x00, 0x00, 0x3e, 0x3b});
    Advert a = parseAdvert(m.data(), m.size());
    CHECK(a.ok && a.soc == 97 && a.encType == 7 && isDelta2(a.sn));
    // Serial present, charge missing. The next byte belongs to another field.
    a = parseAdvert(m.data(), 2 + 17);
    CHECK(a.ok && a.soc == -1 && a.encType == -1 && isDelta2(a.sn));
    CHECK(!parseAdvert(m.data(), 2 + 16).ok);
    CHECK(parseAdvert(m.data(), 2 + 18).soc == 97);
  }
  {   // real heartbeats after login (Delta 2, encrypted firmware): EMS float wins over the PD's whole percent
    const char* emsHex = "01 01 01 4f d8 00 00 40 1f 00 00 00 50 02 61 01 00 33 17 00 00 33 17 00 00 01 a6 d4 c2 42 03 03 "
                         "00 02 03 34 cc 00 00 04 d4 00 00 0a 00 64 02 00 00 00 00 00 00 03 01";
    auto e = hex(emsHex);
    std::vector<uint8_t> pd(147, 0);
    pd[0] = 0x50; pd[14] = 0x61;
    ecoflow::Data unit;
    auto& st = unit.live;
    Advert a{true, "R331ZEB4ZE000000", 7, 93};
    CHECK(unit.observe(a, 0) && unit.charge(0) == 93);
    a.soc = -1;
    CHECK(unit.observe(a, 99) && unit.advertised.ms == 0);
    unit.state = ecoflow::EF_LIVE;
    Frame fe{2, 0x03, 0x21, 0x20, 0x02, e.data(), (uint16_t)e.size()};
    Frame fp{2, 0x02, 0x21, 0x20, 0x02, pd.data(), (uint16_t)pd.size()};
    CHECK(apply(fe, st, 100) == EMS && apply(fp, st, 200) == PD);
    CHECK(fabsf(unit.charge(200) - 97.42f) < 0.01f && st.chargeLimit == 80 && st.inW == 0 && st.outW == 0);
    pd[14] = 96;
    // A quick reconnect must discard even an unexpired EMS reading.
    auto reconnected = unit;
    reconnected.endSession(nullptr);
    CHECK(reconnected.charge(300) == 93 && reconnected.live.inW == -1);
    reconnected.state = ecoflow::EF_LIVE;
    CHECK(apply(fp, reconnected.live, 400) == PD);
    CHECK(reconnected.charge(400) == 96 && reconnected.live.chargeLimit == -1);
    CHECK(apply(fp, st, 5000) == PD);
    CHECK(fabsf(unit.charge(5099) - 97.42f) < 0.01f);
    CHECK(unit.charge(5100) == 96);  // PD kept arriving after EMS stopped
    fe.len = 25;
    CHECK(apply(fe, st, 5200) == EMS && st.emsMs == 5200 && unit.charge(5200) == 96);
    fe.len = 30;
    memset(e.data() + 26, 0xff, 4);  // NaN
    CHECK(apply(fe, st, 5500) == EMS && st.emsSoc.ms == 100);
    pd[14] = 255;
    fp.len = 19;
    CHECK(apply(fp, st, 9900) == PD && st.pdSoc.ms == 5000 && st.acInW == -1);
    CHECK(unit.charge(9999) == 96 && unit.charge(10000) == 93);
    CHECK(unit.charge(120000) == -1);

    Advert other{true, "R331ZEB4ZE000001", 7, -1};
    CHECK(!unit.observe(other, 120100) && !strcmp(unit.sn, a.sn));
    unit.endSession("no data from the unit");
    CHECK(unit.state == ecoflow::EF_FAILED && st.inW == -1 && st.chargeLimit == -1);
    CHECK(st.emsSoc.percent < 0 && st.pdSoc.percent < 0);
    CHECK(unit.observe(other, 120200) && unit.advertised.percent < 0 && !unit.note);
    pd[14] = 0;
    CHECK(apply(fp, st, UINT32_MAX - 999) == PD);
    CHECK(unit.charge(3999) == 0 && unit.charge(4000) == -1);
    unit.endSession(nullptr);
    CHECK(unit.state == ecoflow::EF_SEARCHING && st.inW < 0 && unit.charge(0) == -1);
  }
  {   // switch commands: byte for byte what the app sends (cmds above)
    struct { Output o; bool on; int cmd; } t[] = {{OUT_AC, true, 0}, {OUT_AC, false, 1}, {OUT_12V, true, 2}, {OUT_USB, false, 3}};
    for (auto& c : t) {
      const SwitchCmd s = switchOutput(c.o, c.on);
      uint8_t out[64];
      const size_t n = buildPacket(out, 0x21, s.dst, s.cmdSet, s.cmdId, s.payload, s.len);
      auto want = hex(cmds[c.cmd]);
      CHECK(n == want.size() && !memcmp(out, want.data(), n));
    }
  }
  {   // outputs: what the unit reports, and switching them
    std::vector<uint8_t> pd(147, 0), inv(67, 0);
    pd[24] = 1;
    Frame fp{2, 0x02, 0x21, 0x20, 0x02, pd.data(), (uint16_t)pd.size()};
    Frame fi{2, 0x04, 0x21, 0x20, 0x02, inv.data(), (uint16_t)inv.size()};
    ecoflow::Data u;
    CHECK(!u.toggle(OUT_AC, 100) && u.want[OUT_AC] == -1);   // not connected
    u.state = ecoflow::EF_LIVE;
    CHECK(!u.toggle(OUT_AC, 100));                           // no heartbeat yet
    CHECK(apply(fp, u.live, 1000) == PD);
    CHECK(u.output(OUT_USB, 1000) == 1 && u.output(OUT_12V, 1000) == 0 && u.output(OUT_AC, 1000) == 0);
    CHECK(u.toggle(OUT_USB, 1000) && u.want[OUT_USB] == 0 && !u.sent[OUT_USB]);
    u.sent[OUT_USB] = true;
    CHECK(u.toggle(OUT_USB, 1100) && u.want[OUT_USB] == 0 && u.sent[OUT_USB]);   // a second tap: still the same one
    u.settle(1200);
    CHECK(u.want[OUT_USB] == 0);      // not done yet
    pd[24] = 0;
    apply(fp, u.live, 1500);
    u.settle(1500);
    CHECK(u.want[OUT_USB] == -1 && u.output(OUT_USB, 1500) == 0);
    // AC: the inverter's word counts while it is fresh, else the PD's
    inv[45] = 1;
    CHECK(u.toggle(OUT_AC, 1600) && u.want[OUT_AC] == 1);
    CHECK(apply(fi, u.live, 1700) == INV);
    u.settle(1700);
    CHECK(u.want[OUT_AC] == -1 && u.output(OUT_AC, 1700) == 1);
    apply(fp, u.live, 1700 + EF_STALE_MS);
    CHECK(u.output(OUT_AC, 1700 + EF_STALE_MS) == 0);
    // the unit doesn't obey: given up; a lost link forgets it
    uint32_t t = 10000;
    apply(fp, u.live, t);
    CHECK(u.toggle(OUT_12V, t));
    u.settle(t + EF_SWITCH_MS - 1);
    CHECK(u.want[OUT_12V] == 1);
    u.settle(t + EF_SWITCH_MS);
    CHECK(u.want[OUT_12V] == -1);
    CHECK(u.toggle(OUT_12V, t));
    u.endSession(nullptr);
    CHECK(u.want[OUT_12V] == -1 && u.output(OUT_12V, t) == -1);
    fi.len = 45;
    CHECK(apply(fi, u.live, t) == NONE);   // too short
  }
  printf(fails ? "%d FAILED\n" : "all passed\n", fails);
  return fails ? 1 : 0;
}
