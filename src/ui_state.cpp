#include "ui_state.h"
#include <math.h>
#include "config.h"
#include "obd_proto.h"
#include "trip.h"

namespace uistate {

float holdDeg(float shown, float v) {
  return fabsf(v - shown) > 0.5f + DISPLAY_HYST_DEG ? roundf(v) : shown;
}

static void faultCodes(UiState& st, const obd::Dtcs& d) {
  static_assert(DTC_SHOWN <= obd::DTC_MAX, "the screen lists more codes than obd keeps");
  st.dtcState = st.obdState != obd::OBD_LIVE ? DTC_NO_CAR : !d.ms ? DTC_READING : d.ok ? DTC_READ : DTC_NO_ANSWER;
  st.dtcMil = d.mil;
  st.dtcCount[0] = d.stored;
  st.dtcCount[1] = d.pending;
  for (int i = 0; i < DTC_SHOWN; i++) {
    obdproto::dtcText(d.storedCode[i], st.dtc[0][i]);
    obdproto::dtcText(d.pendingCode[i], st.dtc[1][i]);
  }
}

// EcoFlow Delta 2 (power screen): values older than EF_STALE_MS are not shown.
static void powerStation(UiState& st, const ecoflow::Data& e, uint32_t nowMs) {
  const auto& live = e.live;
  const bool pd = live.inW >= 0 && nowMs - live.pdMs < EF_STALE_MS;
  const bool ems = nowMs - live.emsMs < EF_STALE_MS;
  st.efState = e.state;
  st.efNote = e.note;
  st.efSoc = e.charge(nowMs);
  st.efInW = pd ? live.inW : -1;
  st.efOutW = pd ? live.outW : -1;
  st.efAcInW = pd ? live.acInW : -1;
  st.efDcInW = pd ? live.dcInW : -1;
  st.efLimit = ems ? live.chargeLimit : -1;
  for (int i = 0; i < efproto::OUTPUTS; i++) {
    st.efOutBusy[i] = e.want[i] >= 0;
    st.efOut[i] = st.efOutBusy[i] ? e.want[i] : (int8_t)e.output((efproto::Output)i, nowMs);
  }
  const bool charging = pd && live.inW > 0 && live.inW >= live.outW;
  st.efMinutes = !ems ? -1 : charging ? live.minToFull : live.minToEmpty;
}

static void airBags(UiState& st, const air::Data& d) {
  for (int i = 0; i < AIR_LINK_CHANNELS; i++) {
    const uint8_t cell = !d.live ? AIRCELL_NO_SENSOR
                       : d.status[i] == AIR_OK ? AIRCELL_OK
                       : d.status[i] == AIR_WIRE ? AIRCELL_WIRE
                       : d.status[i] == AIR_OVER ? AIRCELL_OVER : AIRCELL_NO_SUPPLY;
    if (cell == AIRCELL_OK)   // no hysteresis from a value that was not shown
      st.airPsi[i] = st.airCell[i] == AIRCELL_OK ? holdDeg(st.airPsi[i], d.psi[i]) : roundf(d.psi[i]);
    st.airCell[i] = cell;
  }
}

void update(UiState& st, const Inputs& in) {
  const Vehicle& v = in.v;
  // smoothing is done in the tilt filter; only the readout hysteresis here
  st.pitch = holdDeg(st.pitch, v.pitch);
  st.roll = holdDeg(st.roll, v.roll);
  st.peakRollL = v.peakRollL; st.peakRollR = v.peakRollR;
  st.peakPitchUp = v.peakPitchUp; st.peakPitchDn = v.peakPitchDn;
  st.screen = (Screen)v.screen;
  st.menuOpen = v.menuOpen;
  st.menuPressed = v.menuPressed;
  st.holdProgress = v.holdProgress;
  st.leveling = v.leveling;
  st.levelSet = v.levelSet;
  st.sensorOk = v.sensorOk;
  st.updatePct = (int8_t)in.updatePct;
  st.toast = in.toast;
  st.toastAge = (in.nowMs - in.toastAt) * 1e-3f;
  if (in.bootNote && (!st.toast || st.toastAge >= TOAST_S)) {
    st.toast = in.bootNote;   // a start-up failure stays on the screen between the other messages
    st.toastAge = 1.f;
  }
  st.t = in.t;
  st.adapt = v.adapt;
  st.fps = in.fps;
  st.debug = in.debug;
  st.testPattern = in.testPattern;
  st.nav = v.nav;
  st.gps = v.gps;
  st.obdNote = v.obdNote;
  st.speedKmh = v.speedKmh;
  st.maxKmh = v.maxKmh;
  st.tripKm = v.tripKm;
  st.tripBKm = v.tripBKm;
  st.obdState = v.obdState;
  st.gear = v.gear;
  st.selector = v.selector;
  // rpm arrives a few times a second: ease towards it so the rev needle sweeps
  if (v.rpm < -900 || st.rpm < -900) st.rpm = v.rpm;
  else st.rpm += (v.rpm - st.rpm) * fminf(1.f, in.dt / 0.15f);
  st.coolantC = v.coolantC; st.volts = v.volts;
  st.intakeC = v.intakeC; st.loadPct = v.loadPct;
  st.fuelLph = v.fuelLph; st.fuelL100 = v.fuelL100;
  st.avgL100 = v.fuelKm >= 1. ? v.fuelL / v.fuelKm * 100. : -999;
  st.obdKmh = v.obdKmh; st.gpsKmh = v.gpsKmh;
  st.cmpKm = v.cmpGpsKm;
  st.speedCorrPct = in.speedCorrPct;
  if (!trip::comparison(v.totals(), st.speedCorrPct, st.cmpPct, st.cmpSuggestPct)) st.cmpPct = st.cmpSuggestPct = -999;
  if (st.screen == SCREEN_DTC) faultCodes(st, in.dtcs);
  powerStation(st, in.ef, in.nowMs);
  airBags(st, in.air);
  // heading: ease along the shortest way round, so the compass ring turns smoothly
  if (v.courseDeg < 0) st.courseDeg = -1;
  else if (st.courseDeg < 0) st.courseDeg = v.courseDeg;
  else {
    const float d = fmodf(v.courseDeg - st.courseDeg + 540.f, 360.f) - 180.f;
    float c = st.courseDeg + d * fminf(1.f, in.dt / 0.25f);
    if (fabsf(d) < 0.05f) c = v.courseDeg;
    st.courseDeg = fmodf(c + 360.f, 360.f);
  }
}

}  // namespace uistate
