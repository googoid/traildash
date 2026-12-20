#include "menu.h"
#include "config.h"

namespace menu {

static constexpr int BTN_W = 300, BTN_H = 60, GAP = 12, GROUP_GAP = 30;

int items(Screen screen, Item out[MAX_ITEMS]) {
  int n = 0;
  auto add = [&](Action a, const char* label, bool global) { out[n++] = {a, label, global, 0, 0, 0, 0}; };
  switch (screen) {
    case SCREEN_SPEED:   add(ACT_RESET_TRIP, "RESET TRIP A", false); break;
    case SCREEN_ENGINE:  add(ACT_RESET_TRIP_B, "RESET TRIP B", false); break;
    case SCREEN_DUAL:
    case SCREEN_PEAKS:   add(ACT_SET_LEVEL, "SET LEVEL", false); add(ACT_RESET_PEAKS, "RESET PEAKS", false); break;
    case SCREEN_COMPARE: add(ACT_RESET_AVERAGE, "RESET AVERAGE", false); break;
    case SCREEN_DTC:     add(ACT_REFRESH_CODES, "REFRESH", false); add(ACT_CLEAR_CODES, "CLEAR CODES", false); break;
    default: break;
  }
  const int own = n;
  add(ACT_PAIRING, "PAIRING", true);
  add(ACT_RESTART, "RESTART", true);

  // one column, centred; a wider gap sets the every-screen buttons apart
  const int height = n * BTN_H + (n - 1) * GAP + (own ? GROUP_GAP - GAP : 0);
  int y = (480 - height) / 2;
  for (int i = 0; i < n; i++) {
    if (i == own && own) y += GROUP_GAP - GAP;
    out[i].x = (480 - BTN_W) / 2; out[i].y = y; out[i].w = BTN_W; out[i].h = BTN_H;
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
        progress_ = (float)(now - t0_) / LONG_PRESS_MS;
        if (progress_ >= 1.f) {
          Item it[MAX_ITEMS];
          items(screen, it);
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
    }
    pressed_ = -1; progress_ = 0;                                   // let go early: nothing happens
  }

  if (open_ && !down_ && now - lastTouch_ >= MENU_TIMEOUT_MS) close();
  return ev;
}

}  // namespace menu
