#include "ui.h"
#include "gfx.h"
#include "menu.h"
#include "config.h"
#include "settings.h"
#include <string.h>
#include <initializer_list>
#include <stdio.h>
#include <math.h>

namespace ui {

// ------------------------------------------------------------------ palette
static constexpr uint32_t BG_EDGE = 0x04070B;
static constexpr uint32_t BG_MID  = 0x101923;
static constexpr uint32_t TXT     = 0xEEF4F9;
static constexpr uint32_t DIM     = 0x7D8B99;
static constexpr uint32_t FAINT   = 0x26323F;
static constexpr uint32_t TICK    = 0x8796A5;
static constexpr uint32_t TICK2   = 0x45525F;
static constexpr uint32_t ACCENT  = 0x38D9F5;
static constexpr uint32_t GREEN   = 0x2EE6A6;
static constexpr uint32_t AMBER   = 0xFFB020;
static constexpr uint32_t ORANGE  = 0xFF7A1A;   // gear hold (lever on 4 3 2 L)
static constexpr uint32_t RED     = 0xFF3B5C;
static constexpr uint32_t TIRE    = 0x16191E;
static constexpr uint32_t DARKP   = 0x2A3139;

static constexpr float CX = 240, CY = 240;
static constexpr size_t FB_BYTES = 480 * 480 * 2;

// A screen's static layer, and the same with the red danger glow baked in. Each is drawn
// when first needed (or by buildNext), so the first screen doesn't wait for all of them.
struct Background {
  void (*draw)();                       // draws on top of the base gradient
  uint16_t* normal = nullptr;
  uint16_t* danger = nullptr;
  bool normalReady = false, dangerReady = false;
  uint32_t version = 0;                 // counts invalidations: same address, new content
  void invalidate() { normalReady = dangerReady = false; ++version; }
};
static void drawDual();
static void drawSpeed();
static void drawEngine();
static Background bgPlain{nullptr};     // the base gradient alone; the others start as a copy of it
static Background bgSpeed{drawSpeed}, bgEngine{drawEngine}, bgDual{drawDual};
static Settings frameSettings;
static void (*flushPixels)(void*, size_t);

// ------------------------------------------------------------------ helpers
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline bool has(float v) { return v > -900; }   // OBD value available
static inline float deg2rad(float d) { return d * (float)M_PI / 180.f; }

static uint32_t sevColor(float v, float warn, float danger) {
  v = fabsf(v);
  if (v < warn - 3) return GREEN;
  if (v < warn) return lerpColor(GREEN, AMBER, (v - (warn - 3)) / 3.f);
  if (v < danger - 3) return AMBER;
  if (v < danger) return lerpColor(AMBER, RED, (v - (danger - 3)) / 3.f);
  return RED;
}

// local point (ox,oy) maps to (cx,cy), rotated by deg (clockwise) and scaled by s
static Xf pivotXf(float cx, float cy, float deg, float s, float ox, float oy) {
  Xf x = Xf::rot(cx, cy, deg, s);
  x.tx = cx - x.a * ox - x.c * oy;
  x.ty = cy - x.b * ox - x.d * oy;
  return x;
}

static Paint linX(const Xf& xf, float x0, float y0, uint32_t c0, float x1, float y1, uint32_t c1, float a = 1.f) {
  float X0, Y0, X1, Y1;
  xf.apply(x0, y0, X0, Y0);
  xf.apply(x1, y1, X1, Y1);
  return Paint::linear(X0, Y0, c0, X1, Y1, c1, a);
}

static void circleX(const Xf& xf, float s, float x, float y, float r, const Paint& p) {
  float X, Y; xf.apply(x, y, X, Y);
  gfx.circle(X, Y, r * s, p);
}

static void arcX(const Xf& xf, float deg, float s, float x, float y, float r0, float r1, float a0, float a1, const Paint& p) {
  float X, Y; xf.apply(x, y, X, Y);
  gfx.arc(X, Y, r0 * s, r1 * s, a0 + deg, a1 + deg, p);
}

static void lineX(const Xf& xf, float s, float x0, float y0, float x1, float y1, float w, const Paint& p) {
  float X0, Y0, X1, Y1;
  xf.apply(x0, y0, X0, Y0);
  xf.apply(x1, y1, X1, Y1);
  gfx.line(X0, Y0, X1, Y1, w * s, p);
}

// point on a circle around the screen centre; angle 0 = 12 o'clock, clockwise
static void polar(float r, float deg, float& x, float& y) {
  x = CX + r * sinf(deg2rad(deg));
  y = CY - r * cosf(deg2rad(deg));
}

static void radialLine(float r0, float r1, float deg, float w, const Paint& p) {
  float x0, y0, x1, y1;
  polar(r0, deg, x0, y0);
  polar(r1, deg, x1, y1);
  gfx.line(x0, y0, x1, y1, w, p);
}


static void fmtDeg(char* buf, float v) {
  int d = (int)lroundf(fabsf(v));
  snprintf(buf, 12, "%d°", d);
}

// ------------------------------------------------------------------ vehicles
// Rear view of an off-road SUV. Local coords: ground contact at y=0, y down.
static void drawRearTruck(const Xf& xf, float s, float deg, uint32_t sev) {
  // slope surface under the wheels
  {
    float slab[8] = {-128, 3, 128, 3, 128, 13, -128, 13};
    gfx.poly(slab, 4, linX(xf, 0, 3, scaleColor(sev, 0.55f), 0, 13, BG_MID), &xf);
    lineX(xf, s, -128, 2.5f, 128, 2.5f, 2.5f, Paint(sev));
  }
  // tyres
  for (int side = -1; side <= 1; side += 2) {
    float x0 = side < 0 ? -64 : 38;
    gfx.roundRect(x0, -32, 26, 34, 7, Paint(TIRE), &xf);
    gfx.roundRect(x0 + 3, -29, 20, 28, 5, Paint(0x22272E), &xf);
    for (int k = 0; k < 4; k++)  // tread
      lineX(xf, s, x0 + 5, -25 + k * 7, x0 + 21, -25 + k * 7, 1.6f, Paint(0x30363E));
  }
  // axle + diff
  gfx.rect(-40, -21, 80, 6, Paint(DARKP), &xf);
  circleX(xf, s, 0, -18, 9, Paint(0x343B44));
  // lower body
  gfx.roundRect(-68, -60, 136, 36, 7, linX(xf, 0, -60, 0xE4EAF0, 0, -24, 0x9AA6B2), &xf);
  // bumper
  gfx.roundRect(-70, -31, 140, 9, 3, Paint(0x262C33), &xf);
  // cabin
  {
    float cab[8] = {-60, -59, -49, -100, 49, -100, 60, -59};
    gfx.poly(cab, 4, linX(xf, 0, -100, 0xF4F7FA, 0, -59, 0xC5CED7), &xf);
    float win[8] = {-50, -65, -42, -94, 42, -94, 50, -65};
    gfx.poly(win, 4, linX(xf, 0, -94, 0x30506A, 0, -65, 0x141F2A), &xf);
    float glare[8] = {-30, -94, -18, -94, -34, -65, -46, -65};
    gfx.poly(glare, 4, Paint(0xFFFFFF, 0.10f), &xf);
  }
  // roof rack
  gfx.rect(-46, -107, 92, 5, Paint(DARKP), &xf);
  gfx.rect(-40, -103, 4, 4, Paint(DARKP), &xf);
  gfx.rect(36, -103, 4, 4, Paint(DARKP), &xf);
  // tail lights
  gfx.roundRect(-66, -56, 11, 16, 3, Paint(0xE5173F), &xf);
  gfx.roundRect(55, -56, 11, 16, 3, Paint(0xE5173F), &xf);
  gfx.roundRect(-64, -54, 4, 6, 1.5f, Paint(0xFF8A9E), &xf);
  gfx.roundRect(60, -54, 4, 6, 1.5f, Paint(0xFF8A9E), &xf);
  // spare wheel
  circleX(xf, s, 0, -42, 15, Paint(TIRE));
  circleX(xf, s, 0, -42, 8, linX(xf, 0, -50, 0xA9B4BF, 0, -34, 0x56606B));
  circleX(xf, s, 0, -42, 3, Paint(DARKP));
  (void)deg;
}

// Side view, nose to the right.
static void drawSideTruck(const Xf& xf, float s, float deg, uint32_t sev) {
  {
    float slab[8] = {-138, 3, 138, 3, 138, 13, -138, 13};
    gfx.poly(slab, 4, linX(xf, 0, 3, scaleColor(sev, 0.55f), 0, 13, BG_MID), &xf);
    lineX(xf, s, -138, 2.5f, 138, 2.5f, 2.5f, Paint(sev));
  }
  // spare wheel on the tailgate
  gfx.roundRect(-104, -78, 11, 42, 4, Paint(TIRE), &xf);
  // lower body
  {
    float body[14] = {-94, -22, -96, -62, -40, -64, 50, -66, 88, -60, 95, -46, 93, -22};
    gfx.poly(body, 7, linX(xf, 0, -66, 0xE4EAF0, 0, -22, 0x95A1AD), &xf);
  }
  // cabin + glass
  {
    float cab[8] = {-90, -63, -84, -104, 14, -104, 44, -65};
    gfx.poly(cab, 4, linX(xf, 0, -104, 0xF4F7FA, 0, -63, 0xCDD5DD), &xf);
    float w1[8] = {-80, -69, -76, -98, -34, -98, -34, -69};
    gfx.poly(w1, 4, linX(xf, 0, -98, 0x30506A, 0, -69, 0x141F2A), &xf);
    float w2[8] = {-28, -69, -28, -98, 10, -98, 34, -69};
    gfx.poly(w2, 4, linX(xf, 0, -98, 0x30506A, 0, -69, 0x141F2A), &xf);
    float glare[8] = {-6, -98, 2, -98, -12, -69, -20, -69};
    gfx.poly(glare, 4, Paint(0xFFFFFF, 0.10f), &xf);
    float mirror[8] = {30, -72, 38, -76, 40, -68, 32, -66};
    gfx.poly(mirror, 4, Paint(DARKP), &xf);
  }
  // door seam + handle
  lineX(xf, s, -31, -62, -31, -26, 1.4f, Paint(0x8A96A2));
  gfx.roundRect(-24, -54, 10, 3, 1.5f, Paint(0x6B7682), &xf);
  gfx.roundRect(-74, -54, 10, 3, 1.5f, Paint(0x6B7682), &xf);
  // roof rack
  gfx.rect(-78, -110, 86, 5, Paint(DARKP), &xf);
  // lights + bumpers
  gfx.roundRect(85, -58, 9, 8, 2.5f, Paint(0xFFE7A0), &xf);
  gfx.roundRect(-98, -58, 5, 10, 2, Paint(0xE5173F), &xf);
  gfx.roundRect(84, -34, 16, 10, 3, Paint(0x262C33), &xf);
  gfx.roundRect(-101, -34, 14, 10, 3, Paint(0x262C33), &xf);
  // wheel arches + tyres
  const float wx[2] = {-58, 60};
  for (float x : wx) {
    arcX(xf, deg, s, x, -22, 0, 27, -90, 90, Paint(0x1B2027));
    circleX(xf, s, x, -22, 22, Paint(TIRE));
    circleX(xf, s, x, -22, 13, linX(xf, x, -35, 0xB4BEC8, x, -9, 0x56606B));
    circleX(xf, s, x, -22, 4.5f, Paint(DARKP));
  }
}

// ------------------------------------------------------------------ static layers
static void drawBgBase() {
  Path& p = gfx.path_;
  p.clear(); p.rect(0, 0, 480, 480);
  gfx.fill(p, Paint::radial(CX, CY, 250, BG_MID, BG_EDGE));
}

static void drawScale(float centerDeg, float sign, float warn, float danger) {
  // zone band
  auto band = [&](float a0, float a1, uint32_t c, float alpha) {
    gfx.arc(CX, CY, 222, 228, centerDeg + a0, centerDeg + a1, Paint(c, alpha));
  };
  band(-warn, warn, GREEN, 0.28f);
  band(warn, danger, AMBER, 0.38f);
  band(-danger, -warn, AMBER, 0.38f);
  band(danger, 52, RED, 0.45f);
  band(-52, -danger, RED, 0.45f);
  // ticks + labels
  for (int a = -50; a <= 50; a += 5) {
    float d = centerDeg + a;
    bool major = (a % 10) == 0;
    radialLine(major ? 201 : 209, 217, d, major ? 2.6f : 1.6f, Paint(major ? TICK : TICK2));
    if (major && a != 0) {
      float x, y; polar(188, d, x, y);
      char b[4]; snprintf(b, sizeof b, "%d", abs(a));
      gfx.text(font_tiny, b, x, y + 5, DIM, 0);
    }
  }
  (void)sign;
}

static void drawDual() {
  drawScale(0, 1, frameSettings.rollWarnDeg, frameSettings.rollDangerDeg);
  drawScale(180, 1, frameSettings.pitchWarnDeg, frameSettings.pitchDangerDeg);
  // centre divider
  gfx.line(64, 240, 416, 240, 1.4f, Paint(0x223140));
  float diamond[8] = {240, 235, 245, 240, 240, 245, 235, 240};
  gfx.poly(diamond, 4, Paint(0x2E4152));
  gfx.text(font_small, "ROLL", 70, 228, DIM, -1);
  gfx.text(font_small, "PITCH", 70, 266, DIM, -1);
  // fixed horizon references behind the vehicles
  for (int x = 120; x < 360; x += 14) {
    gfx.line(x, 112 + 40, x + 6, 112 + 40, 1.2f, Paint(0x2A3846));
    gfx.line(x, 370 + 40, x + 6, 370 + 40, 1.2f, Paint(0x2A3846));
  }
}

// speed screen: analog speedometer like the rev gauge on the engine screen (0 lower left, over the
// top to 200 lower right), digital speed above the centre, odometer in a box at the bottom.
static constexpr float SP_A0 = -128, SP_A1 = 128;
static constexpr float SP_MAX = 200;                          // km/h full scale
static constexpr float SP_R0 = 214, SP_R1 = 232;              // speed band, out near the edge
static constexpr float SP_TICK = SP_R0 - 6;                   // outer end of the ticks
static constexpr float SP_LABEL_GAP = 9;              // major tick end to label box
static constexpr float SP_CAR_Y = 118, SP_GPS_Y = 138, SP_SPEED_Y = 250, SP_UNIT_Y = 276;   // status lines: car bus, GPS
static constexpr float SP_SEL_Y = 324;
static constexpr float SP_BOX_W = 270, SP_BOX_H = 54, SP_BOX_Y = 366;   // trip box
static constexpr float SP_COL[3] = {CX - 87, CX + 3, CX + 92};           // trip A | trip B | B fuel
static constexpr float SP_DIV[2] = {CX - 42, CX + 50};                   // column dividers
static float spDeg(float kmh) { return SP_A0 + (SP_A1 - SP_A0) * clampf(kmh / SP_MAX, 0, 1); }

static void drawSpeed() {
  gfx.arc(CX, CY, SP_R0, SP_R1, SP_A0, SP_A1, Paint(0x17212C));
  gfx.arc(CX, CY, SP_R1 + 3, SP_R1 + 5, SP_A0, SP_A1, Paint(0x1C2733));
  for (int v = 0; v <= (int)SP_MAX; v += 5) {
    const bool major = v % 20 == 0, mid = v % 10 == 0;
    if (!mid) { radialLine(SP_TICK - 6, SP_TICK, spDeg(v), 1.2f, Paint(TICK2)); continue; }
    radialLine(SP_TICK - (major ? 20 : 11), SP_TICK, spDeg(v), major ? 2.8f : 1.6f, Paint(major ? TICK : TICK2));
    if (major) {
      // same gap from every tick to its label's box, whatever the label's width
      char b[4]; snprintf(b, sizeof b, "%d", v);
      const float a = deg2rad(spDeg(v)), hw = gfx.textWidth(font_small, b) / 2, hh = 6.5f;
      const float r = SP_TICK - 20 - SP_LABEL_GAP - (fabsf(sinf(a)) * hw + fabsf(cosf(a)) * hh);
      float x, y; polar(r, spDeg(v), x, y);
      gfx.text(font_small, b, x, y + hh, v == 0 ? DIM : 0xB7C3CF, 0);
    }
  }
  gfx.text(font_tiny, "km/h", CX, SP_UNIT_Y, DIM, 0);
  // trip box: A | B + its fuel use
  const float x0 = CX - SP_BOX_W / 2;
  gfx.roundRect(x0 - 1.5f, SP_BOX_Y - 1.5f, SP_BOX_W + 3, SP_BOX_H + 3, 11.5f, Paint(0x2C3A48));
  gfx.roundRect(x0, SP_BOX_Y, SP_BOX_W, SP_BOX_H, 10, Paint::linear(0, SP_BOX_Y, 0x070B10, 0, SP_BOX_Y + SP_BOX_H, 0x0D141B));
  gfx.line(SP_DIV[0], SP_BOX_Y + 10, SP_DIV[0], SP_BOX_Y + SP_BOX_H - 10, 1.2f, Paint(0x2C3A48));
  gfx.line(SP_DIV[1], SP_BOX_Y + 16, SP_DIV[1], SP_BOX_Y + SP_BOX_H - 16, 1.2f, Paint(FAINT));
  gfx.text(font_tiny, "TRIP A km", SP_COL[0], SP_BOX_Y + 19, DIM, 0);
  gfx.text(font_tiny, "TRIP B km", SP_COL[1], SP_BOX_Y + 19, DIM, 0);
  gfx.text(font_tiny, "L/100 km", SP_COL[2], SP_BOX_Y + 19, DIM, 0);
}

// engine screen layout: rev gauge from 0 (lower left) over the top to full scale (lower right)
static constexpr float EN_A0 = -125, EN_A1 = 125;
static constexpr float EN_R0 = 216, EN_R1 = 232;           // gauge band, out near the edge
static constexpr float EN_TICK = EN_R0 - 6;                // outer end of the ticks
static constexpr float EN_STATUS_Y = 118, EN_RPM_Y = 202, EN_RPM_UNIT_Y = 228;
static constexpr float EN_COL_L = 172, EN_COL_R = 308;
static constexpr float EN_ROW1 = 270, EN_ROW2 = 344;        // label baselines (value 44 px lower)
static constexpr float EN_FOOT_Y = 424;
static float rpmDeg(float rpm) { return EN_A0 + (EN_A1 - EN_A0) * clampf(rpm / ENGINE_GAUGE_RPM, 0, 1); }

static void drawEngine() {
  gfx.arc(CX, CY, EN_R0, EN_R1, EN_A0, EN_A1, Paint(0x17212C));
  gfx.arc(CX, CY, EN_R1 - 4, EN_R1, rpmDeg(frameSettings.redlineRpm), EN_A1, Paint(RED, 0.8f));
  for (int r = 0; r <= ENGINE_GAUGE_RPM; r += 250) {
    bool major = r % 1000 == 0, mid = r % 500 == 0;
    if (!mid) { radialLine(EN_TICK - 6, EN_TICK, rpmDeg(r), 1.2f, Paint(TICK2)); continue; }
    uint32_t c = r >= frameSettings.redlineRpm ? RED : (major ? TICK : TICK2);
    radialLine(EN_TICK - (major ? 18 : 10), EN_TICK, rpmDeg(r), major ? 2.6f : 1.6f, Paint(c));
    if (major) {
      float x, y; polar(EN_TICK - 34, rpmDeg(r), x, y);
      char b[4]; snprintf(b, sizeof b, "%d", r / 1000);
      gfx.text(font_small, b, x, y + 6, r >= frameSettings.redlineRpm ? RED : DIM, 0);
    }
  }
  gfx.text(font_tiny, "rpm", CX, EN_RPM_UNIT_Y, DIM, 0);
  gfx.line(120, 246, 360, 246, 1.2f, Paint(FAINT));
  gfx.line(CX, 258, CX, 398, 1.2f, Paint(FAINT));
  gfx.line(150, 326, 330, 326, 1.2f, Paint(FAINT));
  gfx.text(font_tiny, "COOLANT  °C", EN_COL_L, EN_ROW1, DIM, 0);
  gfx.text(font_tiny, "BATTERY  V", EN_COL_R, EN_ROW1, DIM, 0);
  gfx.text(font_tiny, "AVG B  L/100 km", EN_COL_R, EN_ROW2, DIM, 0);
}

static void ensure(Background& b, bool danger) {
  if (!b.normalReady) {
    gfx.setTarget(b.normal);
    if (b.draw) {
      memcpy(b.normal, bgPlain.normal, FB_BYTES);
      b.draw();
    } else {
      drawBgBase();
    }
    if (flushPixels) flushPixels(b.normal, FB_BYTES);
    b.normalReady = true;
  }
  if (danger && !b.dangerReady) {
    memcpy(b.danger, b.normal, FB_BYTES);
    gfx.setTarget(b.danger);
    gfx.glowRing(CX, CY, 239, 30, RED, 0.75f);
    if (flushPixels) flushPixels(b.danger, FB_BYTES);
    b.dangerReady = true;
  }
}

static Background& backgroundFor(Screen s) {
  switch (s) {
    case SCREEN_DUAL:   return bgDual;
    case SCREEN_SPEED:  return bgSpeed;
    case SCREEN_ENGINE: return bgEngine;
    default:            return bgPlain;
  }
}

static void refreshGauges() {
  const Settings next = settings::snapshot();
  const bool angles = next.rollWarnDeg != frameSettings.rollWarnDeg ||
                      next.rollDangerDeg != frameSettings.rollDangerDeg ||
                      next.pitchWarnDeg != frameSettings.pitchWarnDeg ||
                      next.pitchDangerDeg != frameSettings.pitchDangerDeg;
  const bool rpm = next.redlineRpm != frameSettings.redlineRpm;
  frameSettings = next;
  if (angles) bgDual.invalidate();
  if (rpm) bgEngine.invalidate();
}

bool begin(void* (*alloc)(size_t), void (*flush)(void*, size_t)) {
  for (Background* b : {&bgPlain, &bgSpeed, &bgEngine, &bgDual}) {
    b->normal = (uint16_t*)alloc(FB_BYTES);
    b->danger = (uint16_t*)alloc(FB_BYTES);
    if (!b->normal || !b->danger) return false;
    b->invalidate();
  }
  flushPixels = flush;
  frameSettings = settings::snapshot();
  gfx.resetClip();
  ensure(bgPlain, false);
  return true;
}

bool buildNext() {
  Background* const all[] = {&bgSpeed, &bgEngine, &bgDual, &bgPlain};
  for (bool danger : {false, true})   // the plain versions first: a swipe needs those
    for (Background* b : all)
      if (danger ? !b->dangerReady : !b->normalReady) {
        gfx.resetClip();
        ensure(*b, danger);
        return true;
      }
  return false;
}

bool inDanger(const UiState& s) {
  if (!s.sensorOk) return false;
  return fabsf(s.roll) >= frameSettings.rollDangerDeg || fabsf(s.pitch) >= frameSettings.pitchDangerDeg;
}

// ------------------------------------------------------------------ screens
static void pointer(float deg, uint32_t c) {
  float tri[6] = {0, -199, -9, -231, 9, -231};
  Xf xf = Xf::rot(CX, CY, deg);
  gfx.poly(tri, 3, Paint(c), &xf);
  float hl[6] = {0, -205, -3, -226, 3, -226};
  gfx.poly(hl, 3, Paint(0xFFFFFF, 0.35f), &xf);
}

static void peakMark(float deg) {
  float tri[6] = {0, -219, -5, -230, 5, -230};
  Xf xf = Xf::rot(CX, CY, deg);
  gfx.poly(tri, 3, Paint(0xC8D2DC, 0.55f), &xf);
}

// No tilt sensor: level vehicles in grey, no pointers or numbers, a clear note.
static void renderNoSensor() {
  gfx.setClip(0, 0, 480, 236);
  { const float sc = 0.80f; Xf xf = pivotXf(CX, 112, 0, sc, 0, -50); drawRearTruck(xf, sc, 0, FAINT); }
  gfx.setClip(0, 244, 480, 480);
  { const float sc = 0.72f; Xf xf = pivotXf(CX, 370, 0, sc, 0, -52); drawSideTruck(xf, sc, 0, FAINT); }
  gfx.resetClip();
  gfx.text(font_huge, "--", CX, 230, DIM, 0);
  gfx.text(font_huge, "--", CX, 318, DIM, 0);
  gfx.text(font_small, "NO", 410, 228, AMBER, 1);
  gfx.text(font_small, "SENSOR", 410, 266, AMBER, 1);
}

static void renderDual(const UiState& s) {
  if (!s.sensorOk) { renderNoSensor(); return; }
  const float roll = clampf(s.roll, -52, 52), pitch = clampf(s.pitch, -52, 52);
  uint32_t rc = sevColor(s.roll, frameSettings.rollWarnDeg, frameSettings.rollDangerDeg);
  uint32_t pc = sevColor(s.pitch, frameSettings.pitchWarnDeg, frameSettings.pitchDangerDeg);

  // ---- ROLL (top) ----
  gfx.arc(CX, CY, 222, 228, fminf(0, roll), fmaxf(0, roll), Paint(rc));
  if (s.peakRollR > 0.5f) peakMark(clampf(s.peakRollR, 0, 52));
  if (s.peakRollL > 0.5f) peakMark(-clampf(s.peakRollL, 0, 52));
  pointer(roll, rc);

  gfx.setClip(0, 0, 480, 236);
  {
    const float sc = 0.80f;
    Xf xf = pivotXf(CX, 112, s.roll, sc, 0, -50);
    drawRearTruck(xf, sc, s.roll, rc);
  }
  gfx.resetClip();

  // ---- PITCH (bottom) ----  nose-up => vehicle turns counter-clockwise
  gfx.arc(CX, CY, 222, 228, 180 - fmaxf(0, pitch), 180 - fminf(0, pitch), Paint(pc));
  if (s.peakPitchUp > 0.5f) peakMark(180 - clampf(s.peakPitchUp, 0, 52));
  if (s.peakPitchDn > 0.5f) peakMark(180 + clampf(s.peakPitchDn, 0, 52));
  pointer(180 - pitch, pc);

  gfx.setClip(0, 244, 480, 480);
  {
    const float sc = 0.72f;
    Xf xf = pivotXf(CX, 370, -s.pitch, sc, 0, -52);
    drawSideTruck(xf, sc, -s.pitch, pc);
  }
  gfx.resetClip();

  // ---- numbers ----
  char b[12];
  fmtDeg(b, s.roll);
  gfx.text(font_huge, b, CX + 10, 230, fabsf(s.roll) >= frameSettings.rollWarnDeg ? rc : TXT, 0);
  fmtDeg(b, s.pitch);
  gfx.text(font_huge, b, CX + 10, 318, fabsf(s.pitch) >= frameSettings.pitchWarnDeg ? pc : TXT, 0);

  const char* rdir = s.roll > 0.5f ? "RIGHT" : (s.roll < -0.5f ? "LEFT" : "LEVEL");
  const char* pdir = s.pitch > 0.5f ? "UP" : (s.pitch < -0.5f ? "DOWN" : "LEVEL");
  gfx.text(font_small, rdir, 410, 228, DIM, 1);
  gfx.text(font_small, pdir, 410, 266, DIM, 1);
  // little direction arrows next to the words
  if (s.roll > 0.5f || s.roll < -0.5f) {
    float x = 410 - gfx.textWidth(font_small, rdir) - 12, y = 222;
    float sgn = s.roll > 0 ? 1.f : -1.f;
    float tri[6] = {x + 5 * sgn, y, x - 4 * sgn, y - 6, x - 4 * sgn, y + 6};
    gfx.poly(tri, 3, Paint(rc));
  }
  if (s.pitch > 0.5f || s.pitch < -0.5f) {
    float x = 410 - gfx.textWidth(font_small, pdir) - 12, y = 260;
    float sgn = s.pitch > 0 ? -1.f : 1.f;
    float tri[6] = {x, y + 5 * sgn, x - 6, y - 4 * sgn, x + 6, y - 4 * sgn};
    gfx.poly(tri, 3, Paint(pc));
  }
}

static void peakCell(float cx, float cy, const char* label, float v, float warn, float danger, int dir) {
  uint32_t c = v >= warn ? sevColor(v, warn, danger) : TXT;
  gfx.text(font_tiny, label, cx, cy - 34, DIM, 0);
  char b[12]; fmtDeg(b, v);
  gfx.text(font_big, b, cx + 6, cy + 20, c, 0);
  // severity bar
  float frac = clampf(v / (danger * 1.25f), 0, 1);
  gfx.roundRect(cx - 44, cy + 32, 88, 5, 2.5f, Paint(0x1E2935));
  if (frac > 0.02f) gfx.roundRect(cx - 44, cy + 32, 88 * frac, 5, 2.5f, Paint(sevColor(v, warn, danger)));
  (void)dir;
}

static void renderPeaks(const UiState& s) {
  gfx.text(font_small, "PEAK ANGLES", CX, 96, ACCENT, 0);
  gfx.line(170, 108, 310, 108, 1.2f, Paint(ACCENT, 0.35f));
  gfx.line(CX, 140, CX, 380, 1.2f, Paint(FAINT));
  gfx.line(110, 260, 370, 260, 1.2f, Paint(FAINT));
  peakCell(165, 200, "ROLL LEFT", s.peakRollL, frameSettings.rollWarnDeg, frameSettings.rollDangerDeg, -1);
  peakCell(315, 200, "ROLL RIGHT", s.peakRollR, frameSettings.rollWarnDeg, frameSettings.rollDangerDeg, 1);
  peakCell(165, 320, "NOSE UP", s.peakPitchUp, frameSettings.pitchWarnDeg, frameSettings.pitchDangerDeg, -1);
  peakCell(315, 320, "NOSE DOWN", s.peakPitchDn, frameSettings.pitchWarnDeg, frameSettings.pitchDangerDeg, 1);
  gfx.text(font_tiny, s.levelSet ? "LEVEL REFERENCE SET" : "LEVEL NOT SET", CX, 432,
           s.levelSet ? 0x4E5D6B : AMBER, 0);
}

// Trip distance, centred at x: whole km large, the tenth smaller and dimmer (odometer style).
// Tenths are dropped from 10000 km on.
static void tripText(float x, float y, float km) {
  char w[12], f[4] = "";
  if (km < 9999.95f) {
    const long t = lroundf(km * 10.f);
    snprintf(w, sizeof w, "%ld", t / 10);
    snprintf(f, sizeof f, ".%ld", t % 10);
  } else snprintf(w, sizeof w, "%ld", (long)km);
  const float ww = gfx.textWidth(font_med, w), wf = f[0] ? gfx.textWidth(font_small, f) + 1 : 0;
  const float x0 = x - (ww + wf) / 2;
  gfx.text(font_med, w, x0, y, TXT, -1);
  if (f[0]) gfx.text(font_small, f, x0 + ww + 1, y, DIM, -1);
}

// A dot and a short text, centred as one.
static void statusLine(float y, const char* st, uint32_t dot, uint32_t text) {
  const float tw = gfx.textWidth(font_tiny, st);
  gfx.circle(CX - tw / 2 - 9, y - 5, 3.5f, Paint(dot));
  gfx.text(font_tiny, st, CX + 5, y, text, 0);
}

// Speedometer: speed band + max mark, digital speed, selector / gear, trip box.
static void renderSpeed(const UiState& s) {
  char b[48];

  // ---- the two speed sources, each on its own line: the car's bus, then the phone's GPS.
  // The car's speed is shown whenever it is there; a missing phone is only a fault without it.
  {
    const bool car = s.nav == NAV_OBD;
    if (car) statusLine(SP_CAR_Y, "OBD", GREEN, DIM);
    else statusLine(SP_CAR_Y, s.obdNote ? s.obdNote : "NO CAR SPEED", AMBER, AMBER);
    constexpr uint32_t QUIET = 0x4E5D6B;   // there, or missing, but not what the speed depends on
    if (s.gps == NAV_LIVE) statusLine(SP_GPS_Y, "GPS", GREEN, car ? QUIET : DIM);
    else statusLine(SP_GPS_Y, s.gps == NAV_NO_FIX ? "NO GPS FIX" : "NO PHONE", car ? QUIET : AMBER, car ? QUIET : AMBER);
  }

  // ---- max speed: notch in the band (max >= speed, so it sits on the unlit part) ----
  if (s.maxKmh > 1) {
    float tri[6] = {0, -(SP_R0 + 3), -5, -(SP_R1 - 1), 5, -(SP_R1 - 1)};
    Xf xf = Xf::rot(CX, CY, spDeg(s.maxKmh));
    gfx.poly(tri, 3, Paint(0xC8D2DC, 0.7f), &xf);
  }

  // ---- speed band + pointer + digits ----
  if (s.speedKmh >= 0) {
    const float d = spDeg(s.speedKmh);
    if (s.speedKmh >= 1) gfx.arc(CX, CY, SP_R0, SP_R1, SP_A0, d, Paint(ACCENT));
    radialLine(SP_R0 - 8, SP_R1 + 4, d, 3.f, Paint(TXT));
    snprintf(b, sizeof b, "%d", (int)lroundf(s.speedKmh));
    gfx.text(font_giant, b, CX, SP_SPEED_Y, TXT, 0);
  } else {
    gfx.text(font_giant, "--", CX, SP_SPEED_Y, FAINT, 0);
  }

  // ---- selector: R N D, active one lit (R red, N green, D accent); the gear follows D.
  // A hold position lights the D slot orange with the lever range: D4 D3 D2 DL. ----
  {
    const char sel = s.selector;
    const bool hold = sel == '4' || sel == '3' || sel == '2' || sel == 'L';
    char d[3] = {'D', 0, 0};
    if (hold) d[1] = sel;
    else if (sel == 'D' && s.gear >= 1 && s.gear <= 9) d[1] = (char)('0' + s.gear);
    const char* item[3] = {"R", "N", d};
    const char key[3] = {'R', 'N', 'D'};
    float w[3], tot = 0;
    for (int i = 0; i < 3; i++) { w[i] = gfx.textWidth(font_med, item[i]); tot += w[i]; }
    const float gap = 22;
    float x = CX - (tot + 2 * gap) / 2;
    for (int i = 0; i < 3; i++) {
      const bool on = sel == key[i] || (i == 2 && hold);
      const uint32_t c = key[i] == 'R' ? RED : key[i] == 'N' ? GREEN : hold ? ORANGE : ACCENT;
      if (on) gfx.roundRect(x - 9, SP_SEL_Y - 25, w[i] + 18, 32, 7, Paint(c, 0.16f));
      gfx.text(font_med, item[i], x, SP_SEL_Y, on ? c : 0x34414E, -1);
      x += w[i] + gap;
    }
  }

  // ---- trip box: trip A, trip B and its average fuel use ----
  {
    const float y = SP_BOX_Y + SP_BOX_H - 9;
    char v[16];
    tripText(SP_COL[0], y, s.tripKm);
    tripText(SP_COL[1], y, s.tripBKm);
    if (has(s.avgL100)) snprintf(v, sizeof v, "%.1f", s.avgL100);
    gfx.text(font_med, has(s.avgL100) ? v : "--", SP_COL[2], y, has(s.avgL100) ? TXT : FAINT, 0);
  }
}

// Rev gauge, rpm, coolant, battery, fuel use.

static void engineCell(float cx, float labelY, const char* label, const char* value, uint32_t c) {
  if (label) gfx.text(font_tiny, label, cx, labelY, DIM, 0);
  gfx.text(font_big, value, cx, labelY + 44, c, 0);
}

// obd::State in words
static const char* obdStateNote(uint8_t state) {
  static const char* const note[] = {"CAN FAILED", "CAN BUS ERROR", "OBD STARTING", "IGNITION OFF?", "OBD", "CAN LISTEN",
                                     "FINDING ADAPTER", "OBD CONNECTING"};
  constexpr int NOTES = sizeof note / sizeof note[0];
  return note[state < NOTES ? state : 0];
}

static void renderEngine(const UiState& s) {
  const bool live = s.obdState == 4 || (s.obdState == 5 && has(s.rpm));   // 5: listen-only, rpm from the car's frames
  char b[24];

  // ---- status ----
  statusLine(EN_STATUS_Y, obdStateNote(s.obdState), live ? GREEN : AMBER, live ? DIM : AMBER);

  // ---- rev gauge + number ----
  if (has(s.rpm)) {
    const float red = frameSettings.redlineRpm;
    uint32_t c = s.rpm >= red ? RED : s.rpm >= red - 500 ? AMBER : ACCENT;
    float d = rpmDeg(s.rpm);
    if (s.rpm > 20) gfx.arc(CX, CY, EN_R0, EN_R1, EN_A0, d, Paint(c));
    radialLine(EN_R0 - 6, EN_R1 + 4, d, 3.f, Paint(TXT));
    snprintf(b, sizeof b, "%d", (int)(lroundf(s.rpm / 10.f) * 10));
    gfx.text(font_huge, b, CX, EN_RPM_Y, s.rpm >= red - 500 ? c : TXT, 0);
  } else {
    gfx.text(font_huge, "--", CX, EN_RPM_Y, FAINT, 0);
  }

  // ---- coolant ----
  if (has(s.coolantC)) {
    uint32_t c = s.coolantC >= COOLANT_DANGER_C ? RED : s.coolantC >= COOLANT_HOT_C ? AMBER
               : s.coolantC < COOLANT_COLD_C ? ACCENT : TXT;
    snprintf(b, sizeof b, "%d", (int)lroundf(s.coolantC));
    engineCell(EN_COL_L, EN_ROW1, nullptr, b, c);
  } else engineCell(EN_COL_L, EN_ROW1, nullptr, "--", FAINT);

  // ---- battery: not charging (engine running) or flat ----
  if (has(s.volts)) {
    bool running = has(s.rpm) && s.rpm > 400;
    // adapter voltage (ATRV) reads ~0.3 V under the battery: 12.8-13.0 at idle is normal charging
    uint32_t c = s.volts < 11.0f || s.volts > 15.2f ? RED
               : running && s.volts < 12.5f ? AMBER : !running && s.volts < 11.6f ? AMBER : TXT;
    snprintf(b, sizeof b, "%.1f", s.volts);
    engineCell(EN_COL_R, EN_ROW1, nullptr, b, c);
  } else engineCell(EN_COL_R, EN_ROW1, nullptr, "--", FAINT);

  // ---- fuel: L/100 km while moving, L/h standing ----
  if (has(s.fuelL100)) {
    snprintf(b, sizeof b, s.fuelL100 < 100 ? "%.1f" : "%.0f", s.fuelL100);
    engineCell(EN_COL_L, EN_ROW2, "NOW  L/100 km", b, TXT);
  } else if (has(s.fuelLph)) {
    snprintf(b, sizeof b, "%.1f", s.fuelLph);
    engineCell(EN_COL_L, EN_ROW2, "NOW  L/h", b, TXT);
  } else engineCell(EN_COL_L, EN_ROW2, "NOW  L/100 km", "--", FAINT);
  if (has(s.avgL100)) {
    snprintf(b, sizeof b, "%.1f", s.avgL100);
    engineCell(EN_COL_R, EN_ROW2, nullptr, b, TXT);
  } else engineCell(EN_COL_R, EN_ROW2, nullptr, "--", FAINT);

  // ---- intake + load ----
  if (has(s.intakeC) || has(s.loadPct)) {
    char i[12] = "--", l[12] = "--";
    if (has(s.intakeC)) snprintf(i, sizeof i, "%d°C", (int)lroundf(s.intakeC));
    if (has(s.loadPct)) snprintf(l, sizeof l, "%d%%", (int)lroundf(s.loadPct));
    snprintf(b, sizeof b, "INTAKE %s   LOAD %s", i, l);
    gfx.text(font_tiny, b, CX, EN_FOOT_Y, DIM, 0);
  }
}

// Car (OBD) speed next to GPS speed: shows the speedometer / tyre-size error.
static void renderCompare(const UiState& s) {
  char b[40];
  gfx.text(font_small, "SPEED CHECK", CX, 92, ACCENT, 0);
  gfx.line(170, 104, 310, 104, 1.2f, Paint(ACCENT, 0.35f));
  gfx.line(CX, 130, CX, 272, 1.2f, Paint(FAINT));
  gfx.line(110, 292, 370, 292, 1.2f, Paint(FAINT));

  const float col[2] = {162, 318};
  char carLabel[28] = "CAR  (OBD)";
  if (fabsf(s.speedCorrPct) >= 0.05f) snprintf(carLabel, sizeof carLabel, "CAR  (OBD %+.1f%%)", s.speedCorrPct);
  const char* label[2] = {carLabel, "GPS  (PHONE)"};
  const float v[2] = {s.obdKmh, s.gpsKmh};
  for (int i = 0; i < 2; i++) {
    gfx.text(font_tiny, label[i], col[i], 150, DIM, 0);
    if (v[i] >= 0) {
      snprintf(b, sizeof b, "%d", (int)lroundf(v[i]));
      gfx.text(font_huge, b, col[i], 248, TXT, 0);
    } else {
      gfx.text(font_huge, "--", col[i], 248, FAINT, 0);
    }
    gfx.text(font_tiny, "km/h", col[i], 272, DIM, 0);
  }

  // now
  gfx.text(font_tiny, "CAR MINUS GPS NOW", CX, 318, DIM, 0);
  if (s.obdKmh >= 0 && s.gpsKmh >= 0) {
    float d = s.obdKmh - s.gpsKmh;
    if (s.gpsKmh >= 5) snprintf(b, sizeof b, "%+.0f km/h    %+.1f%%", d, d / s.gpsKmh * 100.f);
    else snprintf(b, sizeof b, "%+.0f km/h", d);
    gfx.text(font_med, b, CX, 350, TXT, 0);
  } else {
    gfx.text(font_med, "- -", CX, 350, FAINT, 0);
  }

  // average over the distance compared
  if (s.cmpPct > -900) {
    snprintf(b, sizeof b, "AVERAGE OVER %.1f km", s.cmpKm);
    gfx.text(font_tiny, b, CX, 380, DIM, 0);
    float p = s.cmpPct;
    if (fabsf(p) < 0.5f) snprintf(b, sizeof b, "CAR READS RIGHT");
    else snprintf(b, sizeof b, "CAR READS %.1f%% %s", fabsf(p), p > 0 ? "HIGH" : "LOW");
    gfx.text(font_med, b, CX, 410, fabsf(p) < 2.f ? GREEN : AMBER, 0);
    if (fabsf(p) >= 0.5f && s.cmpSuggestPct > -900) {   // the value to enter in the phone app
      snprintf(b, sizeof b, "SET SPEED CORRECTION %+.1f %%", s.cmpSuggestPct);
      gfx.text(font_tiny, b, CX, 434, TXT, 0);
    }
  } else {
    gfx.text(font_tiny, "AVERAGE", CX, 384, DIM, 0);
    snprintf(b, sizeof b, "needs both above %d km/h", (int)CMP_MIN_KMH);
    gfx.text(font_tiny, b, CX, 410, 0x4E5D6B, 0);
  }
}

// EcoFlow Delta 2: charge level as a ring round the edge, charging / output power below.
static constexpr float PW_A0 = -135, PW_A1 = 135, PW_R0 = 216, PW_R1 = 230;
static float pwDeg(float pct) { return PW_A0 + (PW_A1 - PW_A0) * clampf(pct / 100.f, 0, 1); }

static void fmtMinutes(char* b, size_t n, int m) {
  if (m >= 60) snprintf(b, n, "%d h %02d min", m / 60, m % 60);
  else snprintf(b, n, "%d min", m);
}

static void renderPower(const UiState& s) {
  char b[48], t[24];
  const bool live = s.efState == 3 && s.efSoc >= 0;
  const bool level = s.efSoc >= 0;   // live, or from the advertisement (no power then)
  const bool charging = live && s.efInW > 0 && s.efInW >= s.efOutW;

  gfx.text(font_small, "DELTA 2", CX, 92, ACCENT, 0);
  gfx.line(190, 104, 290, 104, 1.2f, Paint(ACCENT, 0.35f));

  // ring: track, 25 % ticks, level, charge limit
  gfx.arc(CX, CY, PW_R0, PW_R1, PW_A0, PW_A1, Paint(0x17212C));
  for (int p = 25; p < 100; p += 25) radialLine(PW_R0 - 10, PW_R0 - 3, pwDeg(p), 1.6f, Paint(TICK2));
  uint32_t lc = !level ? FAINT : charging ? GREEN : s.efSoc < 10 ? RED : s.efSoc < 20 ? AMBER : ACCENT;
  if (level && s.efSoc > 0.5f) gfx.arc(CX, CY, PW_R0, PW_R1, PW_A0, pwDeg(s.efSoc), Paint(lc));
  if (live && s.efLimit > 0 && s.efLimit < 100) radialLine(PW_R0 - 6, PW_R1 + 4, pwDeg(s.efLimit), 2.4f, Paint(TXT));
  gfx.text(font_tiny, "0", CX - 112, 412, DIM, 0);
  gfx.text(font_tiny, "100", CX + 112, 412, DIM, 0);

  // charge level
  if (level) snprintf(b, sizeof b, "%d", (int)lroundf(s.efSoc));
  else snprintf(b, sizeof b, "--");
  const float w = gfx.textWidth(font_giant, b), x = CX - 12;
  gfx.text(font_giant, b, x, 236, level ? TXT : FAINT, 0);
  gfx.text(font_big, "%", x + w / 2 + 4, 236, level ? DIM : FAINT, -1);

  // status line, with the time to full / empty (or a hint) under it; texts stay under 27 chars
  uint32_t sc = DIM;
  const char* status = "NO DATA";
  const char* hint = s.efNote;
  switch (s.efState) {
    case 0:
      if (level) status = "LEVEL ONLY";
      else { status = "LOOKING FOR DELTA 2"; if (!hint) hint = "close the EcoFlow app"; }
      break;
    case 1:  status = "CONNECTING"; break;
    case 2:  status = "CONNECTED"; break;
    case 4:  status = "NOT CONNECTED"; sc = AMBER; break;
    default:
      if (!live) break;
      if (charging) {
        sc = GREEN;
        if (s.efLimit > 0 && s.efSoc >= s.efLimit - 0.5f) status = "CHARGED TO LIMIT";
        else {
          status = "CHARGING";
          if (s.efMinutes > 0) { fmtMinutes(t, sizeof t, s.efMinutes); snprintf(b, sizeof b, "full in %s", t); hint = b; }
        }
      } else if (s.efOutW > 0) {
        status = "DISCHARGING";
        sc = s.efSoc < 20 ? lc : TXT;
        if (s.efMinutes > 0) { fmtMinutes(t, sizeof t, s.efMinutes); snprintf(b, sizeof b, "%s left", t); hint = b; }
      } else status = s.efInW < 0 && s.efOutW < 0 ? "LEVEL ONLY" : "IDLE";
  }
  gfx.text(font_small, status, CX, 274, sc, 0);
  if (hint) gfx.text(font_tiny, hint, CX, 296, live ? DIM : 0x7A8896, 0);

  // power in | out
  gfx.line(CX, 312, CX, 392, 1.2f, Paint(FAINT));
  const float col[2] = {CX - 78, CX + 78};
  const char* label[2] = {"INPUT", "OUTPUT"};
  const int v[2] = {live ? s.efInW : -1, live ? s.efOutW : -1};
  for (int i = 0; i < 2; i++) {
    gfx.text(font_tiny, label[i], col[i], 326, DIM, 0);
    if (v[i] >= 0) snprintf(b, sizeof b, "%d", v[i]);
    else snprintf(b, sizeof b, "--");
    const uint32_t c = v[i] < 0 ? FAINT : i == 0 && v[i] > 0 ? GREEN : TXT;
    gfx.text(font_big, b, col[i], 374, c, 0);
    gfx.text(font_tiny, "W", col[i], 392, DIM, 0);
  }

  // where the charge comes from, and the limit
  const char* from = nullptr;
  if (live && s.efInW > 0 && s.efAcInW >= 0 && s.efDcInW >= 0)
    from = s.efAcInW > 0 && s.efDcInW > 0 ? "AC + CAR/SOLAR" : s.efAcInW > 0 ? "FROM AC" : s.efDcInW > 0 ? "FROM CAR/SOLAR" : nullptr;
  char lim[16] = "";
  if (live && s.efLimit > 0 && s.efLimit < 100) snprintf(lim, sizeof lim, "LIMIT %d%%", s.efLimit);
  if (from && lim[0]) {
    const float gap = 18, w1 = gfx.textWidth(font_tiny, from), w2 = gfx.textWidth(font_tiny, lim);
    const float x0 = CX - (w1 + gap + w2) / 2;
    gfx.text(font_tiny, from, x0, 426, DIM, -1);
    gfx.text(font_tiny, lim, x0 + w1 + gap, 426, DIM, -1);
  } else if (from || lim[0]) {
    gfx.text(font_tiny, from ? from : lim, CX, 426, DIM, 0);
  }
}

// Air bag pressures, left and right.
static void airCell(float cx, const char* label, uint8_t state, float psi) {
  const float low = frameSettings.airLowPsi, high = frameSettings.airHighPsi;
  const bool ok = state == AIRCELL_OK;
  const char* note = "IN RANGE";
  uint32_t c = GREEN;
  if (ok) {
    if (psi < low)                        { c = RED; note = "TOO LOW"; }
    else if (psi > high)                  { c = RED; note = "TOO HIGH"; }
    else if (psi <= low + AIR_NEAR_PSI)   { c = AMBER; note = "LOW"; }
    else if (psi >= high - AIR_NEAR_PSI)  { c = AMBER; note = "HIGH"; }
  } else {
    c = state == AIRCELL_OVER ? RED : AMBER;
    note = state == AIRCELL_WIRE ? "CHECK WIRE" : state == AIRCELL_NO_SUPPLY ? "NO SUPPLY"
         : state == AIRCELL_OVER ? "OVER RANGE" : "NO SENSOR";
  }
  char b[8] = "--";
  if (ok) snprintf(b, sizeof b, "%d", (int)lroundf(psi));
  gfx.text(font_small, label, cx, 158, DIM, 0);
  gfx.text(font_huge, b, cx, 250, !ok ? FAINT : c == GREEN ? TXT : c, 0);
  gfx.text(font_tiny, "PSI", cx, 274, DIM, 0);

  // bar from 0 to a little above the high limit, with a tick at each limit
  constexpr float W = 136, Y = 296;
  const float x0 = cx - W / 2, full = high * 1.25f;
  gfx.roundRect(x0, Y, W, 10, 5, Paint(0x1E2935));
  const float w = W * clampf(psi / full, 0, 1);
  if (ok && w > 1) gfx.roundRect(x0, Y, fmaxf(w, 10), 10, 5, Paint(c));
  for (float limit : {low, high}) {
    const float x = x0 + W * clampf(limit / full, 0, 1);
    gfx.line(x, Y - 5, x, Y + 15, 1.6f, Paint(TICK));
  }
  gfx.text(font_small, note, cx, 340, c, 0);
}

static void renderAir(const UiState& s) {
  gfx.text(font_small, "AIR BAGS", CX, 92, ACCENT, 0);
  gfx.line(190, 104, 290, 104, 1.2f, Paint(ACCENT, 0.35f));
  gfx.line(CX, 146, CX, 346, 1.2f, Paint(FAINT));
  airCell(CX - 92, "LEFT", s.airCell[0], s.airPsi[0]);
  airCell(CX + 92, "RIGHT", s.airCell[1], s.airPsi[1]);
  char b[32];
  snprintf(b, sizeof b, "LIMITS %g - %g PSI", frameSettings.airLowPsi, frameSettings.airHighPsi);
  gfx.text(font_tiny, b, CX, 396, DIM, 0);
}

// Fault codes (OBD): the warning lamp, the stored codes, the pending ones.

static void renderDtc(const UiState& s) {
  gfx.text(font_small, "FAULT CODES", CX, 92, ACCENT, 0);
  gfx.line(170, 104, 310, 104, 1.2f, Paint(ACCENT, 0.35f));

  const bool live = s.obdState == 4;
  if (!live || s.dtcState != DTC_READ) {
    const char* st = !live ? obdStateNote(s.obdState) : s.dtcState == DTC_NO_ANSWER ? "CODES NOT READABLE" : "READING";
    const bool wait = live && s.dtcState != DTC_NO_ANSWER;
    statusLine(134, st, wait ? ACCENT : AMBER, wait ? DIM : AMBER);
    gfx.text(font_big, "--", CX, 262, FAINT, 0);
    const char* hint = s.obdState == 3 ? "read with the ignition on" : !live ? nullptr
                     : wait ? "asking the engine computer" : "the car doesn't answer the request";
    if (hint) gfx.text(font_tiny, hint, CX, 300, 0x4E5D6B, 0);
    return;
  }
  if (s.dtcMil > 0) statusLine(134, "CHECK ENGINE LAMP ON", RED, RED);
  else if (s.dtcMil == 0) statusLine(134, "CHECK ENGINE LAMP OFF", GREEN, DIM);
  else statusLine(134, "OBD", GREEN, DIM);

  if (!s.dtcCount[0] && !s.dtcCount[1]) {
    gfx.text(font_big, "NO CODES", CX, 262, GREEN, 0);
    gfx.text(font_tiny, "nothing stored or pending", CX, 300, DIM, 0);
  } else {
    // one block per kind: a label, then its codes in rows - large while there are only a few
    int shown[2], total = 0;
    for (int k = 0; k < 2; k++) { shown[k] = s.dtcCount[k] < DTC_SHOWN ? s.dtcCount[k] : DTC_SHOWN; total += shown[k]; }
    const bool large = total <= 4;
    const Font& font = large ? font_big : font_med;
    const int perRow = large ? 2 : 3;
    const float colW = large ? 154 : 104, rowH = large ? 56 : 38, labelH = 26, gap = 14;
    float h = 0;
    for (int k = 0; k < 2; k++)
      if (shown[k]) h += (h > 0 ? gap : 0) + labelH + rowH * ((shown[k] + perRow - 1) / perRow);
    float y = 264 - h / 2;
    for (int k = 0; k < 2; k++) {
      if (!shown[k]) continue;
      char b[40];
      if (s.dtcCount[k] > shown[k]) snprintf(b, sizeof b, "%s  %d  (FIRST %d)", k ? "PENDING" : "STORED", s.dtcCount[k], shown[k]);
      else snprintf(b, sizeof b, "%s  %d", k ? "PENDING" : "STORED", s.dtcCount[k]);
      gfx.text(font_tiny, b, CX, y + 15, DIM, 0);
      y += labelH;
      for (int i = 0; i < shown[k]; i++) {
        const int row = i / perRow, inRow = shown[k] - row * perRow < perRow ? shown[k] - row * perRow : perRow;
        const float x = CX + (i % perRow - (inRow - 1) * 0.5f) * colW;
        gfx.text(font, s.dtc[k][i], x, y + row * rowH + rowH - (large ? 12 : 10), k ? 0xB7C3CF : AMBER, 0);
      }
      y += rowH * ((shown[k] + perRow - 1) / perRow) + gap;
    }
  }
}

// Display diagnostics: single-pixel lines, per-channel ramps, AA shapes.
static void renderTestPattern() {
  gfx.rect(0, 0, 480, 480, Paint(0x000000));
  // 1-px horizontal lines: left block on EVEN rows only, right block on ODD rows only
  for (int y = 70; y < 110; y += 2) gfx.rect(110, y, 125, 1, Paint(0xFFFFFF));
  for (int y = 71; y < 111; y += 2) gfx.rect(245, y, 125, 1, Paint(0xFFFFFF));
  // 32-step ramps: R, G, B, grey
  const uint32_t base[4] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF};
  for (int r = 0; r < 4; r++)
    for (int i = 0; i < 32; i++) {
      float k = i / 31.f;
      gfx.rect(80 + i * 10, 125 + r * 34, 10, 28, Paint(scaleColor(base[r], k)));
    }
  // antialiased shapes
  gfx.circle(170, 340, 40, Paint(0xFFFFFF));
  gfx.ring(290, 340, 30, 33, Paint(0xFFFFFF));
  gfx.line(340, 300, 420, 380, 2.f, Paint(0xFFFFFF));
  gfx.text(font_med, "TEST", CX, 420, 0xFFFFFF, 0);
  gfx.text(font_tiny, "EVEN rows | ODD rows", CX, 62, 0xFFFFFF, 0);
  // edge rulers: 1-px marks every 2 px from each screen edge; RED every 10 px, GREEN at the edge pixel itself
  for (int k = 0; k <= 40; k += 2) {
    uint32_t c = k == 0 ? 0x00FF00 : (k % 10 == 0 ? 0xFF0000 : 0xFFFFFF);
    float len = (k % 10 == 0) ? 60 : 30;
    gfx.rect(k, CY - len / 2, 1, len, Paint(c));            // left
    gfx.rect(479 - k, CY - len / 2, 1, len, Paint(c));      // right
    gfx.rect(CX - len / 2, k, len, 1, Paint(c));            // top
    gfx.rect(CX - len / 2, 479 - k, len, 1, Paint(c));      // bottom
  }
  gfx.ring(CX, CY, 238, 240, Paint(0x00A0FF));               // full-size circle touching all 4 edges
}

// ------------------------------------------------------------------ overlays
// a row along the bottom edge, left to right in screen order (tap the right half = next).
// Not on the inclinometer screen: its pitch pointer sits right there whenever the car is level.
static void pageDots(const UiState& s) {
  if (s.screen == SCREEN_DUAL) return;
  for (int i = 0; i < SCREEN_COUNT; i++) {
    float x = CX + (i - (SCREEN_COUNT - 1) * 0.5f) * 14;
    if (i == s.screen) gfx.circle(x, 463, 4.2f, Paint(ACCENT));
    else gfx.circle(x, 463, 3, Paint(0x3A4756));
  }
}

// Switch: lit while the output is on, half lit until the unit confirms it.
static void switchButton(const UiState& s, const menu::Item& b, bool pressed) {
  const int out = b.action - menu::ACT_AC;
  const int on = s.efOut[out];
  const bool busy = s.efOutBusy[out];
  const bool lit = on == 1 && !busy;
  const uint32_t fill = lit ? ACCENT : busy && on == 1 ? scaleColor(ACCENT, 0.4f) : 0x1D2A37;
  const uint32_t text = lit ? 0x03060A : on < 0 ? DIM : TXT;
  const int x = b.x + b.w / 2;
  if (pressed) gfx.roundRect(b.x - 3, b.y - 3, b.w + 6, b.h + 6, 25, Paint(TXT));
  gfx.roundRect(b.x, b.y, b.w, b.h, 22, Paint(fill));
  gfx.text(font_med, b.label, x, b.y + 42, text, 0);
  gfx.text(font_tiny, busy ? "..." : on < 0 ? "--" : on ? "ON" : "OFF", x, b.y + 66, lit ? 0x03060A : DIM, 0);
}

// The screen dimmed, with its buttons (menu.h). The held button fills from the left. Pairing is red and restart amber, the screen's own buttons plain.
static void actionMenu(const UiState& s) {
  gfx.rect(0, 0, 480, 480, Paint(0x03060A, 0.88f));
  menu::Item it[menu::MAX_ITEMS];
  const int n = menu::items(s.screen, it);
  for (int i = 0; i < n; i++) {
    const menu::Item& b = it[i];
    if (b.tap) { switchButton(s, b, i == s.menuPressed); continue; }
    const float r = b.h / 2.f;
    const int textY = b.y + b.h / 2 + 9;
    const uint32_t c = b.action == menu::ACT_PAIRING ? RED : b.action == menu::ACT_RESTART ? AMBER : ACCENT;
    if (b.global) {   // tinted, with an outline
      gfx.roundRect(b.x, b.y, b.w, b.h, r, Paint(scaleColor(c, 0.14f)));
      gfx.path_.clear();
      gfx.path_.roundRect(b.x, b.y, b.w, b.h, r);
      gfx.path_.roundRect(b.x + 2, b.y + 2, b.w - 4, b.h - 4, r - 2);
      gfx.fill(gfx.path_, Paint(c, 0.75f));
      gfx.text(font_med, b.label, CX, textY, c, 0);
    } else {
      gfx.roundRect(b.x, b.y, b.w, b.h, r, Paint(0x1D2A37));
      gfx.text(font_med, b.label, CX, textY, TXT, 0);
    }
    if (i == s.menuPressed && s.holdProgress > 0) {
      gfx.setClip(b.x, b.y, b.x + (int)lroundf(b.w * clampf(s.holdProgress, 0, 1)), b.y + b.h);
      gfx.roundRect(b.x, b.y, b.w, b.h, r, Paint(c));
      gfx.text(font_med, b.label, CX, textY, 0x03060A, 0);
      gfx.resetClip();
    }
  }
  gfx.text(font_tiny, it[0].tap ? "tap a switch, hold others" : "hold a button to use it", CX, 428, DIM, 0);
}

static void overlays(const UiState& s) {
  if (inDanger(s)) {   // soft glow is baked into the background; pulse a thin rim on top
    float a = 0.5f + 0.5f * sinf(s.t * 9.f);
    gfx.ring(CX, CY, 232, 241, Paint(RED, 0.25f + 0.6f * a));
  }
  pageDots(s);

  if (s.menuOpen) {
    actionMenu(s);
  } else if (s.leveling) {
    gfx.circle(CX, CY, 150, Paint(0x03060A, 0.86f));
    gfx.ring(CX, CY, 150, 151.5f, Paint(ACCENT, 0.35f));
    float a0 = fmodf(s.t * 360.f, 360.f);
    gfx.arc(CX, CY, 130, 136, a0, a0 + 90, Paint(ACCENT));
    gfx.text(font_med, "LEVELING", CX, 238, TXT, 0);
    gfx.text(font_tiny, "keep the car still", CX, 264, DIM, 0);
  }

  if (s.updatePct >= 0 && !s.menuOpen) {   // firmware update from the phone (ota.h)
    char pct[8];
    snprintf(pct, sizeof pct, "%d%%", s.updatePct);
    gfx.circle(CX, CY, 150, Paint(0x03060A, 0.86f));
    gfx.ring(CX, CY, 150, 151.5f, Paint(ACCENT, 0.35f));
    gfx.ring(CX, CY, 130, 136, Paint(TXT, 0.10f));
    if (s.updatePct > 0) gfx.arc(CX, CY, 130, 136, 0, 3.6f * s.updatePct, Paint(ACCENT));
    gfx.text(font_med, s.updatePct < 100 ? "UPDATE" : "INSTALLING", CX, 216, TXT, 0);
    gfx.text(font_med, pct, CX, 262, TXT, 0);
    gfx.text(font_tiny, s.updatePct < 100 ? "keep the ignition on" : "restarting", CX, 292, DIM, 0);
  }

  if (s.toast && s.toastAge < 2.6f) {
    float a = clampf(s.toastAge / 0.15f, 0, 1) * clampf((2.6f - s.toastAge) / 0.35f, 0, 1);
    float w = gfx.textWidth(font_med, s.toast) + 56;
    gfx.roundRect(CX - w / 2, 300, w, 54, 27, Paint(0x0B1118, 0.92f * a));
    gfx.text(font_med, s.toast, CX, 336, TXT, 0, a);
  }

  if (s.debug) {
    char b[32]; snprintf(b, sizeof b, "%.0f fps  adapt %.2f", s.fps, s.adapt);
    gfx.text(font_tiny, b, CX, 470, DIM, 0);
  }
}

const uint16_t* background(const UiState& s) {
  const Background& b = backgroundFor(s.screen);
  return inDanger(s) ? b.danger : b.normal;
}

void prepare(const UiState& s) {
  gfx.resetClip();
  refreshGauges();
  if (!s.testPattern) ensure(backgroundFor(s.screen), inDanger(s));
  gfx.beginRecord();
  if (s.testPattern) {
    renderTestPattern();
  } else {
    switch (s.screen) {
      case SCREEN_DUAL:    renderDual(s); break;
      case SCREEN_PEAKS:   renderPeaks(s); break;
      case SCREEN_SPEED:   renderSpeed(s); break;
      case SCREEN_ENGINE:  renderEngine(s); break;
      case SCREEN_COMPARE: renderCompare(s); break;
      case SCREEN_POWER:   renderPower(s); break;
      case SCREEN_AIR:     renderAir(s); break;
      case SCREEN_DTC:     renderDtc(s); break;
      default: break;
    }
    overlays(s);
  }
  gfx.endRecord();
}

uint32_t stripHash(int y0, int rows, const UiState& s) {
  uint32_t h = gfx.hashBand(y0, y0 + rows);
  uintptr_t bg = (uintptr_t)background(s);
  h = (h ^ (uint32_t)bg) * 16777619u;
  h = (h ^ (uint32_t)s.screen) * 16777619u;
  // Background addresses stay the same when rebuilt in place. Both frame
  // buffers must miss their old hashes when this screen is next drawn.
  h = (h ^ backgroundFor(s.screen).version) * 16777619u;
  return h;
}

void renderStrip(uint16_t* buf, int y0, int rows, const UiState&) {
  gfx.setTarget(buf, y0, rows);
  gfx.resetClip();
  gfx.playback(buf, y0, rows);
}

void renderFull(uint16_t* fb, const UiState& s) {
  prepare(s);
  const uint16_t* bg = background(s);
  if (bg) memcpy(fb, bg, FB_BYTES);
  renderStrip(fb, 0, 480, s);
}

}  // namespace ui
