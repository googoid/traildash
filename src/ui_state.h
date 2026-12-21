// What a frame shows, worked out from what the tasks know: the vehicle state, the fault codes,
// the power station, the air bags, the message over the screen. The render task gathers the
// inputs and calls update() once per frame; the UiState is kept between frames, because the
// readouts have hysteresis and the needles ease towards their values.
// Pure C++ (no Arduino): tools/test/ui_state_test.cpp runs it on the PC.
#pragma once
#include <stdint.h>
#include "air.h"
#include "ecoflow.h"
#include "obd.h"
#include "ui.h"
#include "vehicle.h"

namespace uistate {

constexpr float TOAST_S = 2.6f;   // how long ui.cpp shows a message

struct Inputs {
  Vehicle v;                    // one tick's values for the whole frame
  float dt = 0;                 // seconds since the frame before
  uint32_t nowMs = 0;           // millis()
  float t = 0;                  // seconds since the render task started (animations)
  const char* toast = nullptr;  // the message over the screen, and when it was set (millis)
  uint32_t toastAt = 0;
  const char* bootNote = nullptr;   // a start-up failure: stays between the other messages
  int updatePct = -1;           // firmware update coming in, -1 = none
  float fps = 0;
  bool debug = false, testPattern = false;
  float speedCorrPct = 0;       // the speed_correction setting
  obd::Dtcs dtcs;               // only read on the fault code screen
  ecoflow::Data ef;
  air::Data air;
};

// Whole-number readout with hysteresis: the shown value only moves once the measured one is
// clearly past the rounding boundary, so the number never flickers.
float holdDeg(float shown, float v);

void update(UiState& st, const Inputs& in);

}  // namespace uistate
