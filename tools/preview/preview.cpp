// Host-side preview: renders UI screens to BMP files so the design can be
// checked without flashing.
//
//   tools/preview/build.sh   -> writes preview/*.bmp (+ .png on macOS)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <chrono>
#include "ui.h"
#include "strip_cache.h"

static void writeBmp(const std::string& path, const uint16_t* fb) {
  const int W = 480, H = 480, rowBytes = W * 3;
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) { perror(path.c_str()); exit(1); }
  uint32_t fileSize = 54 + rowBytes * H;
  uint8_t hdr[54] = {'B', 'M'};
  auto put32 = [&](int off, uint32_t v) { memcpy(hdr + off, &v, 4); };
  auto put16 = [&](int off, uint16_t v) { memcpy(hdr + off, &v, 2); };
  put32(2, fileSize); put32(10, 54); put32(14, 40); put32(18, W); put32(22, (uint32_t)-H);
  put16(26, 1); put16(28, 24); put32(34, rowBytes * H);
  fwrite(hdr, 1, 54, f);
  for (int y = 0; y < H; y++) {
    for (int x = 0; x < W; x++) {
      uint16_t p = fb[y * W + x];
      // mask outside the round panel
      float dx = x + 0.5f - 240, dy = y + 0.5f - 240;
      bool in = dx * dx + dy * dy <= 240.f * 240.f;
      uint8_t r = ((p >> 11) & 31) * 255 / 31, g = ((p >> 5) & 63) * 255 / 63, b = (p & 31) * 255 / 31;
      uint8_t px[3] = {in ? b : (uint8_t)18, in ? g : (uint8_t)18, in ? r : (uint8_t)18};
      fwrite(px, 1, 3, f);
    }
  }
  bool failed = ferror(f);
  if (fclose(f) != 0 || failed) { fprintf(stderr, "Could not write %s\n", path.c_str()); exit(1); }
}

int main(int argc, char** argv) {
  const char* outDir = argc > 1 ? argv[1] : "preview";
  static uint16_t fb[480 * 480];
  if (!ui::begin(malloc, nullptr)) return 1;

  struct Shot { const char* name; UiState s; };
  auto mk = [](Screen sc, float p, float r) { UiState s; s.screen = sc; s.pitch = p; s.roll = r; s.t = 1.0f;
    s.peakRollL = 14; s.peakRollR = 27; s.peakPitchUp = 31; s.peakPitchDn = 12; return s; };
  Shot shots[] = {
    {"dual_mild",    mk(SCREEN_DUAL, 8.3f, -6.4f)},
    {"dual_warn",    mk(SCREEN_DUAL, 17.f, 23.6f)},
    {"dual_danger",  mk(SCREEN_DUAL, -38.f, 31.f)},
    {"peaks",        mk(SCREEN_PEAKS, 0, 0)},
    {"menu_dual",       mk(SCREEN_DUAL, 2.f, 1.f)},
    {"toast",        mk(SCREEN_DUAL, 0.f, 0.f)},
    {"speed",        mk(SCREEN_SPEED, 2.f, 1.f)},
    {"speed_nophone",mk(SCREEN_SPEED, 2.f, 1.f)},
    {"menu_speed",   mk(SCREEN_SPEED, 2.f, 1.f)},
    {"speed_obd",    mk(SCREEN_SPEED, 2.f, 1.f)},
    {"speed_obd_wait", mk(SCREEN_SPEED, 2.f, 1.f)},
    {"dual_nosensor", mk(SCREEN_DUAL, 0.f, 0.f)},
    {"engine",        mk(SCREEN_ENGINE, 0.f, 0.f)},
    {"engine_idle",   mk(SCREEN_ENGINE, 0.f, 0.f)},
    {"engine_hot",    mk(SCREEN_ENGINE, 0.f, 0.f)},
    {"engine_off",    mk(SCREEN_ENGINE, 0.f, 0.f)},
    {"compare",       mk(SCREEN_COMPARE, 0.f, 0.f)},
    {"compare_start", mk(SCREEN_COMPARE, 0.f, 0.f)},
    {"menu_engine",   mk(SCREEN_ENGINE, 0.f, 0.f)},
    {"speed_fast",    mk(SCREEN_SPEED, 0.f, 0.f)},
    {"speed_longtrip", mk(SCREEN_SPEED, 0.f, 0.f)},
    {"power_charging", mk(SCREEN_POWER, 0.f, 0.f)},
    {"power_discharging", mk(SCREEN_POWER, 0.f, 0.f)},
    {"power_low",     mk(SCREEN_POWER, 0.f, 0.f)},
    {"power_search",  mk(SCREEN_POWER, 0.f, 0.f)},
    {"power_levelonly", mk(SCREEN_POWER, 0.f, 0.f)},
    {"power_failed",  mk(SCREEN_POWER, 0.f, 0.f)},
    {"power_unreadable", mk(SCREEN_POWER, 0.f, 0.f)},
    {"testpattern", {}},
    {"air",           mk(SCREEN_AIR, 0.f, 0.f)},
    {"air_limits",    mk(SCREEN_AIR, 0.f, 0.f)},
    {"air_near",      mk(SCREEN_AIR, 0.f, 0.f)},
    {"air_fault",     mk(SCREEN_AIR, 0.f, 0.f)},
    {"air_over",      mk(SCREEN_AIR, 0.f, 0.f)},
    {"air_nosensor",  mk(SCREEN_AIR, 0.f, 0.f)},
    {"dtc_none",      mk(SCREEN_DTC, 0.f, 0.f)},
    {"dtc_codes",     mk(SCREEN_DTC, 0.f, 0.f)},
    {"dtc_many",      mk(SCREEN_DTC, 0.f, 0.f)},
    {"menu_dtc",      mk(SCREEN_DTC, 0.f, 0.f)},
    {"dtc_off",       mk(SCREEN_DTC, 0.f, 0.f)},
    {"dtc_reading",   mk(SCREEN_DTC, 0.f, 0.f)},
    {"menu_power",    mk(SCREEN_POWER, 0.f, 0.f)},
    {"menu_power_off", mk(SCREEN_POWER, 0.f, 0.f)},
    {"update",        mk(SCREEN_SPEED, 0.f, 0.f)},
  };
  {   // the power station's switches: AC on, USB being turned on, 12 V off under the finger; and not connected
    UiState& e = shots[41].s;
    e.efState = 3; e.efSoc = 64; e.efInW = 0; e.efOutW = 58; e.menuOpen = true; e.menuPressed = 2;
    e.efOut[0] = 1; e.efOut[1] = 1; e.efOutBusy[1] = true; e.efOut[2] = 0;
    shots[42].s.menuOpen = true;
  }
  {   // firmware update coming in from the phone
    UiState& e = shots[sizeof shots / sizeof shots[0] - 1].s;
    e.nav = NAV_OBD; e.speedKmh = 0; e.selector = 'N'; e.tripKm = 48.6f; e.tripBKm = 612.7f; e.updatePct = 42;
  }
  auto dtc = [&](int i, int mil, std::initializer_list<const char*> stored, int nStored,
                 std::initializer_list<const char*> pending, int nPending) {
    UiState& e = shots[i].s;
    e.obdState = 4; e.dtcState = DTC_READ; e.dtcMil = (int8_t)mil;
    e.dtcCount[0] = (uint8_t)nStored; e.dtcCount[1] = (uint8_t)nPending;
    int k = 0;
    for (const char* c : stored) snprintf(e.dtc[0][k++], 6, "%s", c);
    k = 0;
    for (const char* c : pending) snprintf(e.dtc[1][k++], 6, "%s", c);
  };
  dtc(35, 0, {}, 0, {}, 0);
  dtc(36, 1, {"P0171", "P0300"}, 2, {"P0420"}, 1);
  dtc(37, 1, {"P0171", "P0174", "P0300", "P0301", "P0303", "P0420"}, 9, {"P0442", "C1201"}, 2);
  dtc(38, 1, {"P0171"}, 1, {}, 0);
  shots[38].s.menuOpen = true; shots[38].s.menuPressed = 1; shots[38].s.holdProgress = 0.5f;
  shots[39].s.obdState = 3;
  shots[40].s.obdState = 4; shots[40].s.dtcState = DTC_READING;
  {   // charging from the car while driving, 1 h 25 to full
    UiState& e = shots[21].s;
    e.efState = 3; e.efSoc = 64; e.efInW = 312; e.efOutW = 35; e.efAcInW = 0; e.efDcInW = 312; e.efMinutes = 85; e.efLimit = 90;
  }
  {   // fridge running at camp
    UiState& e = shots[22].s;
    e.efState = 3; e.efSoc = 47.6f; e.efInW = 0; e.efOutW = 58; e.efAcInW = 0; e.efDcInW = 0; e.efMinutes = 1010; e.efLimit = 100;
  }
  {
    UiState& e = shots[23].s;
    e.efState = 3; e.efSoc = 8; e.efInW = 0; e.efOutW = 420; e.efMinutes = 9; e.efLimit = 100;
  }
  shots[24].s.efState = 0;
  shots[25].s.efState = 0; shots[25].s.efSoc = 97; shots[25].s.efNote = "ecoflow_user not set";
  shots[26].s.efState = 4; shots[26].s.efSoc = 97; shots[26].s.efNote = "login: wrong ecoflow_user";
  shots[27].s.efState = 4; shots[27].s.efNote = "no data from the unit";
  shots[28].s.testPattern = true;
  auto air = [&](int i, uint8_t l, float lp, uint8_t r, float rp) {
    UiState& e = shots[i].s;
    e.airCell[0] = l; e.airPsi[0] = lp; e.airCell[1] = r; e.airPsi[1] = rp;
  };
  air(29, AIRCELL_OK, 22, AIRCELL_OK, 24);
  air(30, AIRCELL_OK, 3, AIRCELL_OK, 41);
  air(31, AIRCELL_OK, 7, AIRCELL_OK, 33);
  air(32, AIRCELL_WIRE, 0, AIRCELL_NO_SUPPLY, 0);
  air(33, AIRCELL_OVER, 0, AIRCELL_OK, 100);
  {   // both trips in the thousands
    UiState& e = shots[20].s;
    e.nav = NAV_OBD; e.speedKmh = 98; e.maxKmh = 164; e.tripKm = 1846.3f; e.tripBKm = 8752.9f; e.avgL100 = 15.8f;
    e.rpm = 2200; e.gear = 4; e.selector = 'D';
  }
  {   // highway, 3 digits
    UiState& e = shots[19].s;
    e.nav = NAV_OBD; e.speedKmh = 143; e.maxKmh = 158; e.tripKm = 212.4f; e.tripBKm = 612.7f; e.avgL100 = 14.6f;
    e.rpm = 2900; e.gear = 5; e.selector = 'D';
  }
  shots[18].s.obdState = 4; shots[18].s.rpm = 760; shots[18].s.menuOpen = true; shots[18].s.menuPressed = 2; shots[18].s.holdProgress = 0.55f;
  shots[16].s.obdKmh = 103; shots[16].s.gpsKmh = 98.6f; shots[16].s.cmpKm = 37.2f; shots[16].s.cmpPct = 4.3f; shots[16].s.cmpSuggestPct = -4.1f;
  shots[17].s.obdKmh = 12; shots[17].s.gpsKmh = -1;
  {   // cruising, warm
    UiState& e = shots[12].s;
    e.obdState = 4; e.rpm = 2140; e.coolantC = 88; e.volts = 14.1f; e.intakeC = 31; e.loadPct = 42;
    e.fuelLph = 11.8f; e.fuelL100 = 13.4f; e.avgL100 = 15.2f;
  }
  {   // cold idle, standing: L/h
    UiState& e = shots[13].s;
    e.obdState = 4; e.rpm = 780; e.coolantC = 44; e.volts = 12.9f; e.intakeC = 30; e.loadPct = 28;
    e.fuelLph = 1.6f;
  }
  {   // near redline, overheating, not charging
    UiState& e = shots[14].s;
    e.obdState = 4; e.rpm = 4870; e.coolantC = 108; e.volts = 12.4f; e.intakeC = 45; e.loadPct = 91;
    e.fuelLph = 38.f; e.fuelL100 = 41.5f; e.avgL100 = 16.0f;
  }
  shots[15].s.obdState = 3;
  shots[11].s.sensorOk = false;
  shots[4].s.menuOpen = true; shots[4].s.menuPressed = 1; shots[4].s.holdProgress = 0.62f;
  shots[5].s.toast = "LEVEL SET"; shots[5].s.toastAge = 1.0f;
  for (int i = 6; i <= 8; i++) { shots[i].s.maxKmh = 112; shots[i].s.tripKm = 48.6f; }
  shots[6].s.nav = NAV_LIVE; shots[6].s.speedKmh = 87.4f; shots[6].s.courseDeg = 47.f;
  for (int i : {6, 8, 9, 10}) shots[i].s.gps = NAV_LIVE;          // phone with a fix; 9: the car's speed is shown anyway
  for (int i : {6, 7, 8}) shots[i].s.obdNote = "OBD NO ANSWER";   // no car speed: the bus line says why
  for (int i = 9; i <= 10; i++) { shots[i].s.maxKmh = 112; shots[i].s.tripKm = 48.6f; }
  for (int i = 6; i <= 10; i++) { shots[i].s.tripBKm = 2318.4f; shots[i].s.avgL100 = 15.2f; }
  shots[9].s.tripBKm = 612.7f;
  shots[9].s.nav = NAV_OBD; shots[9].s.speedKmh = 64; shots[9].s.courseDeg = 47.f; shots[9].s.rpm = 2350; shots[9].s.gear = 3; shots[9].s.selector = 'D';
  shots[10].s.nav = NAV_LIVE; shots[10].s.speedKmh = 63; shots[10].s.courseDeg = 47.f; shots[10].s.obdNote = "OBD NO ANSWER";
  shots[8].s.nav = NAV_LIVE; shots[8].s.speedKmh = 0; shots[8].s.courseDeg = 312.f; shots[8].s.menuOpen = true; shots[8].s.selector = 'N';

  for (auto& sh : shots) {
    auto t0 = std::chrono::high_resolution_clock::now();
    // Match the firmware's strip boundaries on every screen.
    ui::prepare(sh.s);
    const uint16_t* bg = ui::background(sh.s);
    static uint16_t strip[480 * board::STRIP_ROWS];
    for (int y0 = 0; y0 < 480; y0 += board::STRIP_ROWS) {
      if (bg) memcpy(strip, bg + y0 * 480, sizeof strip);
      ui::renderStrip(strip, y0, board::STRIP_ROWS, sh.s);
      memcpy(fb + y0 * 480, strip, sizeof strip);
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    printf("%-12s %.2f ms (host)\n", sh.name, std::chrono::duration<double, std::milli>(t1 - t0).count());
    writeBmp(std::string(outDir) + "/" + sh.name + ".bmp", fb);
  }
  return 0;
}
