// What a frame shows (ui_state.cpp) and the drive log's rows (drive_log.cpp).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include "config.h"
#include "drive_log.h"
#include "ui_state.h"

static int count(const char* s, char c) {
  int n = 0;
  for (; *s; s++) n += *s == c;
  return n;
}

static void readouts() {
  // whole numbers that only move once the value is clearly past the half
  assert(uistate::holdDeg(10, 10.7f) == 10 && uistate::holdDeg(10, 10.9f) == 11);
  assert(uistate::holdDeg(10, 9.3f) == 10 && uistate::holdDeg(10, 9.1f) == 9);

  UiState st;
  uistate::Inputs in;
  in.dt = 0.02f;
  in.v.pitch = 3.7f;
  in.v.roll = -12.2f;
  in.v.sensorOk = true;
  in.v.screen = SCREEN_DUAL;
  in.v.rpm = 2000;
  in.v.courseDeg = 350;
  uistate::update(st, in);
  assert(st.pitch == 4 && st.roll == -12 && st.screen == SCREEN_DUAL && st.sensorOk);
  assert(st.rpm == 2000 && st.courseDeg == 350);   // the first value is taken as it is

  // the rev needle eases towards a new value, and jumps to "none"
  in.v.rpm = 3000;
  uistate::update(st, in);
  assert(st.rpm > 2000 && st.rpm < 3000);
  for (int i = 0; i < 200; i++) uistate::update(st, in);
  assert(fabsf(st.rpm - 3000) < 1);
  in.v.rpm = -999;
  uistate::update(st, in);
  assert(st.rpm == -999);

  // the heading turns the short way round, through north
  in.v.courseDeg = 10;
  uistate::update(st, in);
  assert(st.courseDeg > 350 && st.courseDeg < 360);
  for (int i = 0; i < 200; i++) uistate::update(st, in);
  assert(fabsf(st.courseDeg - 10) < 0.1f);
  in.v.courseDeg = -1;
  uistate::update(st, in);
  assert(st.courseDeg == -1);

  // average fuel use needs a kilometre first
  in.v.fuelL = 0.2; in.v.fuelKm = 0.5;
  uistate::update(st, in);
  assert(st.avgL100 == -999);
  in.v.fuelL = 5; in.v.fuelKm = 20;
  uistate::update(st, in);
  assert(st.avgL100 == 25);
}

static void messages() {
  UiState st;
  uistate::Inputs in;
  in.nowMs = 10000;
  uistate::update(st, in);
  assert(!st.toast);
  in.toast = "TRIP RESET";
  in.toastAt = 9000;
  uistate::update(st, in);
  assert(!strcmp(st.toast, "TRIP RESET") && fabsf(st.toastAge - 1) < 1e-3f);
  // a start-up failure stays, but lets a newer message through for as long as it shows
  in.bootNote = "BLUETOOTH FAILED";
  uistate::update(st, in);
  assert(!strcmp(st.toast, "TRIP RESET"));
  in.nowMs = 9000 + (uint32_t)(uistate::TOAST_S * 1000) + 1;
  uistate::update(st, in);
  assert(!strcmp(st.toast, "BLUETOOTH FAILED") && st.toastAge == 1);
  in.toast = nullptr;
  uistate::update(st, in);
  assert(!strcmp(st.toast, "BLUETOOTH FAILED"));
}

static void faultCodes() {
  UiState st;
  uistate::Inputs in;
  in.v.screen = SCREEN_DTC;
  in.v.obdState = obd::OBD_NO_ECU;
  uistate::update(st, in);
  assert(st.dtcState == DTC_NO_CAR);
  in.v.obdState = obd::OBD_LIVE;
  uistate::update(st, in);
  assert(st.dtcState == DTC_READING);   // not asked yet
  in.dtcs.ms = 5;
  uistate::update(st, in);
  assert(st.dtcState == DTC_NO_ANSWER);
  in.dtcs.ok = true;
  in.dtcs.mil = 1;
  in.dtcs.stored = 1;
  in.dtcs.storedCode[0] = 0x0171;
  uistate::update(st, in);
  assert(st.dtcState == DTC_READ && st.dtcMil == 1 && st.dtcCount[0] == 1 && st.dtcCount[1] == 0);
  assert(!strcmp(st.dtc[0][0], "P0171"));
  // on another screen the codes are left as they were
  in.v.screen = SCREEN_SPEED;
  in.dtcs = obd::Dtcs();
  uistate::update(st, in);
  assert(st.dtcState == DTC_READ);
}

static void powerStation() {
  UiState st;
  uistate::Inputs in;
  in.nowMs = 100000;
  in.ef.state = ecoflow::EF_LIVE;
  in.ef.live.inW = 300; in.ef.live.outW = 40; in.ef.live.acInW = 300; in.ef.live.dcInW = 0;
  in.ef.live.pdMs = in.nowMs - 1000;
  in.ef.live.emsMs = in.nowMs - 1000;
  in.ef.live.minToFull = 55; in.ef.live.minToEmpty = 600; in.ef.live.chargeLimit = 90;
  uistate::update(st, in);
  assert(st.efInW == 300 && st.efOutW == 40 && st.efAcInW == 300 && st.efLimit == 90);
  assert(st.efMinutes == 55);   // charging: time to full
  in.ef.live.inW = 0;
  uistate::update(st, in);
  assert(st.efMinutes == 600);  // discharging: time to empty
  assert(st.efOut[0] == -1 && st.efOut[1] == -1 && !st.efOutBusy[1]);   // not reported
  in.ef.live.on[efproto::OUT_AC] = 1; in.ef.live.on[efproto::OUT_USB] = 0; in.ef.live.on[efproto::OUT_12V] = 0;
  assert(in.ef.toggle(efproto::OUT_USB, in.nowMs));
  uistate::update(st, in);
  assert(st.efOut[0] == 1 && st.efOut[1] == 1 && st.efOut[2] == 0);
  assert(!st.efOutBusy[0] && st.efOutBusy[1] && !st.efOutBusy[2]);
  in.ef.want[efproto::OUT_USB] = -1;
  // heartbeats that stopped: nothing stale is shown
  in.nowMs += EF_STALE_MS;
  uistate::update(st, in);
  assert(st.efInW == -1 && st.efOutW == -1 && st.efLimit == -1 && st.efMinutes == -1);
  assert(st.efOut[0] == -1 && st.efOut[1] == -1 && st.efOut[2] == -1);
}

static void airBags() {
  UiState st;
  uistate::Inputs in;
  uistate::update(st, in);
  assert(st.airCell[0] == AIRCELL_NO_SENSOR && st.airCell[1] == AIRCELL_NO_SENSOR);
  in.air.live = true;
  in.air.status[0] = AIR_OK; in.air.psi[0] = 24.6f;
  in.air.status[1] = AIR_WIRE;
  uistate::update(st, in);
  assert(st.airCell[0] == AIRCELL_OK && st.airPsi[0] == 25 && st.airCell[1] == AIRCELL_WIRE);
  in.air.psi[0] = 24.4f;   // inside the hysteresis: the number stays
  uistate::update(st, in);
  assert(st.airPsi[0] == 25);
  // back from a fault: the fresh value at once, no hysteresis from the one shown before it
  in.air.status[0] = AIR_OVER;
  uistate::update(st, in);
  assert(st.airCell[0] == AIRCELL_OVER);
  in.air.status[0] = AIR_OK;
  uistate::update(st, in);
  assert(st.airPsi[0] == 24);
  in.air.status[1] = AIR_NO_SUPPLY;
  uistate::update(st, in);
  assert(st.airCell[1] == AIRCELL_NO_SUPPLY);
}

static void driveLog() {
  char head[256], line[256];
  const size_t hn = drivelog::header(head, sizeof head);
  assert(hn == strlen(head) && head[hn - 1] == '\n');
  // the file format: analysis scripts and old logs depend on these names and their order
  assert(!strcmp(head, "t_s,pitch,roll,speed_kmh,speed_src,course,rpm,coolant_c,intake_c,load_pct,throttle_pct,"
                       "obd_volts,maf_gs,fuel_lph,gear,selector,trip_a_km,trip_b_km,air_left_psi,air_right_psi\n"));

  drivelog::Row r;
  r.nowMs = 12300;
  size_t n = drivelog::row(line, sizeof line, r);   // nothing known: only the time and the trips
  assert(n == strlen(line) && count(line, ',') == count(head, ','));
  assert(!strcmp(line, "12.3,,,,,,,,,,,,,,,,0.000,0.000,,\n"));

  r.v.sensorOk = true; r.v.pitch = 3.25f; r.v.roll = -1.5f;
  r.v.speedKmh = 62.4f; r.v.nav = NAV_OBD; r.v.courseDeg = 48;
  r.v.fuelLph = 9.5f; r.v.gear = 4; r.v.selector = 'D';
  r.v.tripKm = 12.3456; r.v.tripBKm = 345.6;
  r.obd.state = obd::OBD_LIVE;
  r.obd.rpm = 1850; r.obd.rpmMs = 12000;
  r.obd.coolantC = 88; r.obd.coolantMs = 8000;
  r.obd.intakeC = 31; r.obd.intakeMs = 8000;
  r.obd.loadPct = 42; r.obd.loadMs = 8000;
  r.obd.throttlePct = 17; r.obd.throttleMs = 8000;
  r.obd.volts = 13.9f; r.obd.voltsMs = 1000;
  r.obd.mafGs = 14.25f; r.obd.mafMs = 12000;
  r.air.live = true;
  r.air.status[0] = AIR_OK; r.air.psi[0] = 28.7f;
  r.air.status[1] = AIR_WIRE; r.air.psi[1] = 99;
  drivelog::row(line, sizeof line, r);
  assert(!strcmp(line, "12.3,3.2,-1.5,62,obd,48,1850,88,31,42,17,13.9,14.25,9.50,4,D,12.346,345.600,28.7,\n"));
  assert(count(line, ',') == count(head, ','));

  // readings that got old leave their cells empty, each by its own limit
  r.nowMs = 15500;   // rpm and airflow are 3.5 s old now (limit 3 s), the slow values still count
  r.v.nav = NAV_LIVE;
  drivelog::row(line, sizeof line, r);
  assert(!strcmp(line, "15.5,3.2,-1.5,62,gps,48,,88,31,42,17,13.9,,9.50,4,D,12.346,345.600,28.7,\n"));
  r.obd.state = obd::OBD_NO_ECU;   // the car is gone: none of its values
  drivelog::row(line, sizeof line, r);
  assert(!strcmp(line, "15.5,3.2,-1.5,62,gps,48,,,,,,,,9.50,4,D,12.346,345.600,28.7,\n"));

  // a buffer that is too small is cut, never overrun
  char small[20];
  n = drivelog::row(small, sizeof small, r);
  assert(n == sizeof small - 1 && strlen(small) == n && !strncmp(small, line, n));
  n = drivelog::header(small, 1);
  assert(n == 0 && !small[0]);
}

int main() {
  readouts();
  messages();
  faultCodes();
  powerStation();
  airBags();
  driveLog();
  puts("frame state and drive log tests passed");
}
