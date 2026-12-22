// Touch gestures and the action menu — pure C++ (no Arduino): tested on a PC, and ui.cpp
// draws the buttons from the same layout the touches are matched against.
//
//  Tap left / right half   previous / next screen
//  Hold                    opens the menu: the screen's own actions, then the ones every screen has
//  In the menu             hold a button until it has filled = do it; tap beside the buttons = close.
//                          Switches (Item::tap) work with a tap, and the menu stays open to show the result
#pragma once
#include "ui.h"

namespace menu {

enum Action : uint8_t {
  ACT_NONE = 0,
  ACT_RESET_TRIP, ACT_RESET_TRIP_B, ACT_RESET_AVERAGE, ACT_SET_LEVEL, ACT_RESET_PEAKS,
  ACT_REFRESH_CODES, ACT_CLEAR_CODES,
  ACT_AC, ACT_USB, ACT_12V,   // the power station's outputs, in efproto::Output order
  ACT_PAIRING, ACT_RESTART,   // on every screen
};

struct Item {
  Action action;
  const char* label;
  bool global;           // on every screen
  int16_t x, y, w, h;    // the button
  bool tap;              // a switch: a tap is enough
};
constexpr int MAX_ITEMS = 5;

// The buttons of a screen's menu, top to bottom (switches side by side in one row); returns how many.
int items(Screen screen, Item out[MAX_ITEMS]);
// Which button is at x, y: its index, or -1 for free space.
int hit(Screen screen, int x, int y);

struct Event {
  enum Type : uint8_t { NONE = 0, PREV, NEXT, ACTION } type = NONE;
  Action action = ACT_NONE;
};

class Gestures {
 public:
  // Call every control tick. x, y: where the finger is (ignored while up).
  Event update(bool isDown, int x, int y, uint32_t now, Screen screen);
  // The touch controller lost track of the finger: nothing more comes from this touch.
  void cancel() { down_ = false; pressed_ = -1; progress_ = 0; }

  bool open() const { return open_; }
  int pressed() const { return pressed_; }        // button being held, -1 = none
  float progress() const { return progress_; }    // how far it has filled, 0..1

 private:
  void close() { open_ = false; pressed_ = -1; progress_ = 0; }
  bool down_ = false, open_ = false;
  bool spent_ = false;      // this touch has done its job (or was called off): its release means nothing
  int pressed_ = -1;
  float progress_ = 0;
  uint32_t t0_ = 0, lastTouch_ = 0;
  int x0_ = 0;
  Screen screen_ = SCREEN_SPEED;   // the screen the menu was opened on
};

}  // namespace menu
