#include "menu.h"
#include "config.h"

namespace menu {

static constexpr int BTN_W = 300, BTN_H = 60, GAP = 12, GROUP_GAP = 30;
static constexpr int SWITCH_H = 84;   // switches share one row, BTN_W wide together

int items(Screen screen, Item out[MAX_ITEMS]) {
  int n = 0;
  auto add = [&](Action a, const char* label, bool global, bool tap = false) { out[n++] = {a, label, global, 0, 0, 0, 0, tap}; };
  switch (screen) {
    case SCREEN_SPEED:   add(ACT_RESET_TRIP, "RESET TRIP A", false); break;
    case SCREEN_ENGINE:  add(ACT_RESET_TRIP_B, "RESET TRIP B", false); break;
    case SCREEN_DUAL:
    case SCREEN_PEAKS:   add(ACT_SET_LEVEL, "SET LEVEL", false); add(ACT_RESET_PEAKS, "RESET PEAKS", false); break;
    case SCREEN_COMPARE: add(ACT_RESET_AVERAGE, "RESET AVERAGE", false); break;
    case SCREEN_DTC:     add(ACT_REFRESH_CODES, "REFRESH", false); add(ACT_CLEAR_CODES, "CLEAR CODES", false); break;
    case SCREEN_POWER:   add(ACT_AC, "AC", false, true); add(ACT_USB, "USB", false, true); add(ACT_12V, "12 V", false, true); break;
    default: break;
  }
  const int own = n;
  add(ACT_PAIRING, "PAIRING", true);
  add(ACT_RESTART, "RESTART", true);

  // one column, centred; a wider gap sets the every-screen buttons apart
  int taps = 0;
  while (taps < own && out[taps].tap) taps++;   // they come first
  const int rows = n - taps;
  const int height = (taps ? SWITCH_H + GAP : 0) + rows * BTN_H + (rows - 1) * GAP + (own ? GROUP_GAP - GAP : 0);
  int y = (480 - height) / 2;
  for (int i = 0; i < n; i++) {
    if (i == own && own) y += GROUP_GAP - GAP;
    out[i].x = (480 - BTN_W) / 2; out[i].y = y; out[i].w = BTN_W; out[i].h = BTN_H;
    if (i < taps) {
      out[i].w = (BTN_W - (taps - 1) * GAP) / taps; out[i].h = SWITCH_H;
      out[i].x += i * (out[i].w + GAP);
      if (i == taps - 1) y += SWITCH_H + GAP;
      continue;
    }
    y += BTN_H + GAP;
  }
  return n;
}

int hit(Screen screen, int x, int y) {
  Item it[MAX_ITEMS];
  const int n = items(screen, it);
  for (int i = 0; i < n; i++)   // half the gap around a button still counts: no dead stripes between them
    if (x >= it[i].x - GAP / 2 && x < it[i].x + it[i].w + GAP / 2 &&
        y >= it[i].y - GAP / 2 && y < it[i].y + it[i].h + GAP / 2) return i;
  return -1;
}

Event Gestures::update(bool isDown, int x, int y, uint32_t now, Screen screen) {
  Event ev;
  if (open_ && screen != screen_) close();   // the screen changed under it (phone app, console)

  if (isDown) {
    if (!down_) {
      down_ = true; spent_ = false; t0_ = now; x0_ = x;
      pressed_ = open_ ? hit(screen, x, y) : -1;
    }
    lastTouch_ = now;
    if (!open_) {
      if (!spent_ && now - t0_ >= MENU_HOLD_MS) {   // the finger must lift before it can press a button
        open_ = true; spent_ = true; screen_ = screen;
      }
    } else if (pressed_ >= 0) {
      if (hit(screen, x, y) != pressed_) {          // slid off: called off, the menu stays
        pressed_ = -1; progress_ = 0; spent_ = true;
      } else {
        Item it[MAX_ITEMS];
        items(screen, it);
        progress_ = it[pressed_].tap ? 0 : (float)(now - t0_) / LONG_PRESS_MS;
        if (progress_ >= 1.f) {
          ev.type = Event::ACTION;
          ev.action = it[pressed_].action;
          close();
          spent_ = true;
        }
      }
    }
  } else if (down_) {
    down_ = false;
    if (!spent_) {
      if (!open_) ev.type = x0_ < 240 ? Event::PREV : Event::NEXT;   // the release report has no position
      else if (pressed_ < 0) close();                               // tap on free space
      else {
        Item it[MAX_ITEMS];
        items(screen, it);
        if (it[pressed_].tap) { ev.type = Event::ACTION; ev.action = it[pressed_].action; }
      }
    }
    pressed_ = -1; progress_ = 0;                                   // a hold button let go early: nothing happens
  }

  if (open_ && !down_ && now - lastTouch_ >= MENU_TIMEOUT_MS) close();
  return ev;
}

}  // namespace menu
