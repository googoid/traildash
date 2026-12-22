// Taps, the action menu and its hold-to-fill buttons (menu.cpp).
#include "menu.h"
#include "config.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

using menu::Event;

struct Finger {
  menu::Gestures g;
  uint32_t now = 1000;
  Screen screen = SCREEN_SPEED;
  // hold at x, y for ms (20 ms ticks); the first event that comes out
  Event hold(int x, int y, uint32_t ms) {
    Event first;
    for (uint32_t end = now + ms; now <= end; now += 20) {
      const Event e = g.update(true, x, y, now, screen);
      if (e.type && !first.type) first = e;
    }
    return first;
  }
  Event lift(uint32_t ms = 20) {
    Event first;
    for (uint32_t end = now + ms; now <= end; now += 20) {
      const Event e = g.update(false, 0, 0, now, screen);
      if (e.type && !first.type) first = e;
    }
    return first;
  }
  void openMenu() {
    assert(hold(240, 30, MENU_HOLD_MS + 40).type == Event::NONE && g.open());
    assert(lift().type == Event::NONE && g.open());   // lifting the finger that opened it keeps it open
  }
};

static menu::Item item(Screen s, int i) {
  menu::Item it[menu::MAX_ITEMS];
  assert(i < menu::items(s, it));
  return it[i];
}

int main() {
  // every screen: its own actions first, then pairing and restart; all inside the round panel
  for (int s = 0; s < SCREEN_COUNT; s++) {
    menu::Item it[menu::MAX_ITEMS];
    const int n = menu::items((Screen)s, it);
    assert(n >= 2 && n <= menu::MAX_ITEMS);
    assert(it[n - 2].action == menu::ACT_PAIRING && it[n - 1].action == menu::ACT_RESTART);
    for (int i = 0; i < n; i++) {
      assert(it[i].global == (i >= n - 2));
      assert(menu::hit((Screen)s, it[i].x + it[i].w / 2, it[i].y + it[i].h / 2) == i);
      for (int cx : {it[i].x + 0, it[i].x + it[i].w})
        for (int cy : {it[i].y + 0, it[i].y + it[i].h})
          assert((cx - 240) * (cx - 240) + (cy - 240) * (cy - 240) < 236 * 236);
      if (i) assert(it[i].y >= it[i - 1].y + it[i - 1].h ||
                    (it[i].tap && it[i - 1].tap && it[i].y == it[i - 1].y && it[i].x >= it[i - 1].x + it[i - 1].w));
      assert(it[i].tap == (it[i].action >= menu::ACT_AC && it[i].action <= menu::ACT_12V));
    }
    assert(menu::hit((Screen)s, 240, 20) == -1 && menu::hit((Screen)s, 20, 240) == -1);
  }
  assert(item(SCREEN_SPEED, 0).action == menu::ACT_RESET_TRIP);
  assert(item(SCREEN_ENGINE, 0).action == menu::ACT_RESET_TRIP_B);
  assert(item(SCREEN_COMPARE, 0).action == menu::ACT_RESET_AVERAGE);
  assert(item(SCREEN_DTC, 0).action == menu::ACT_REFRESH_CODES && item(SCREEN_DTC, 1).action == menu::ACT_CLEAR_CODES);
  for (Screen s : {SCREEN_DUAL, SCREEN_PEAKS})
    assert(item(s, 0).action == menu::ACT_SET_LEVEL && item(s, 1).action == menu::ACT_RESET_PEAKS);
  assert(item(SCREEN_POWER, 0).action == menu::ACT_AC && item(SCREEN_POWER, 1).action == menu::ACT_USB &&
         item(SCREEN_POWER, 2).action == menu::ACT_12V);
  assert(item(SCREEN_AIR, 0).global);

  {   // taps: sides of the display, at once on release; a sideways drag is still just a tap
    Finger f;
    f.hold(400, 240, 100);
    assert(f.lift().type == Event::NEXT);
    f.hold(100, 240, 100);
    assert(f.lift().type == Event::PREV);
    f.hold(239, 240, 60);
    assert(f.lift().type == Event::PREV);
    assert(f.g.update(true, 100, 240, f.now, f.screen).type == Event::NONE);
    f.now += 20;
    f.hold(400, 240, 100);   // started on the left
    assert(f.lift().type == Event::PREV && !f.g.open());
  }
  {   // hold opens the menu; that touch does nothing else, however long it lasts
    Finger f;
    const menu::Item b = item(SCREEN_SPEED, 0);
    assert(f.hold(b.x + 50, b.y + 30, MENU_HOLD_MS - 40).type == Event::NONE && !f.g.open());
    assert(f.hold(b.x + 50, b.y + 30, 5000).type == Event::NONE && f.g.open() && f.g.pressed() == -1);
    assert(f.lift().type == Event::NONE && f.g.open());
    // a button held to the end: fills, fires once, closes
    assert(f.hold(b.x + 50, b.y + 30, LONG_PRESS_MS / 2).type == Event::NONE);
    assert(f.g.pressed() == 0 && f.g.progress() > 0.45f && f.g.progress() < 0.55f);
    const Event e = f.hold(b.x + 50, b.y + 30, LONG_PRESS_MS / 2 + 40);
    assert(e.type == Event::ACTION && e.action == menu::ACT_RESET_TRIP);
    assert(!f.g.open() && f.g.pressed() == -1 && f.g.progress() == 0);
    assert(f.hold(b.x + 50, b.y + 30, 3000).type == Event::NONE && !f.g.open());   // still the same touch
    assert(f.lift().type == Event::NONE);
  }
  {   // let go early: nothing, the menu stays; the global buttons work too
    Finger f;
    f.screen = SCREEN_DUAL;
    f.openMenu();
    const menu::Item b = item(SCREEN_DUAL, 3);
    assert(f.hold(b.x + 150, b.y + 30, LONG_PRESS_MS - 200).type == Event::NONE && f.g.pressed() == 3);
    assert(f.lift().type == Event::NONE && f.g.open() && f.g.pressed() == -1 && f.g.progress() == 0);
    const Event e = f.hold(b.x + 150, b.y + 30, LONG_PRESS_MS + 40);
    assert(e.type == Event::ACTION && e.action == menu::ACT_RESTART && !f.g.open());
  }
  {   // slid off the button: called off, and coming back doesn't resume; the menu stays
    Finger f;
    f.openMenu();
    const menu::Item b = item(SCREEN_SPEED, 1);
    f.hold(b.x + 150, b.y + 30, 1000);
    assert(f.g.pressed() == 1);
    f.hold(240, 20, 100);
    assert(f.g.pressed() == -1 && f.g.progress() == 0);
    assert(f.hold(b.x + 150, b.y + 30, 3000).type == Event::NONE);
    assert(f.lift().type == Event::NONE && f.g.open());
  }
  {   // a switch: a tap does it, once, on release; the menu stays open for the next one
    Finger f;
    f.screen = SCREEN_POWER;
    const menu::Item ac = item(SCREEN_POWER, 0), v12 = item(SCREEN_POWER, 2), pair = item(SCREEN_POWER, 3);
    // the touch that opens the menu doesn't press the switch under it
    assert(f.hold(ac.x + 40, ac.y + 40, MENU_HOLD_MS + 400).type == Event::NONE);
    assert(f.lift().type == Event::NONE && f.g.open());
    for (const menu::Item& b : {ac, v12, ac}) {
      assert(f.hold(b.x + 40, b.y + 40, 60).type == Event::NONE && f.g.pressed() >= 0);
      const Event e = f.lift();
      assert(e.type == Event::ACTION && e.action == b.action && f.g.open() && f.g.pressed() == -1);
      assert(f.lift(200).type == Event::NONE);
    }
    // held long: still one action, no filling
    assert(f.hold(ac.x + 40, ac.y + 40, LONG_PRESS_MS * 2).type == Event::NONE && f.g.progress() == 0);
    assert(f.lift().type == Event::ACTION);
    // slid off, to the next switch: nothing
    f.hold(ac.x + 40, ac.y + 40, 60);
    f.hold(v12.x + 40, v12.y + 40, 60);
    assert(f.lift().type == Event::NONE && f.g.open());
    // a touch the controller lost: nothing
    f.hold(ac.x + 40, ac.y + 40, 60);
    f.g.cancel();
    assert(f.lift().type == Event::NONE);
    // the others there still have to be held
    f.hold(pair.x + 40, pair.y + 30, 100);
    assert(f.lift().type == Event::NONE && f.g.open());
  }
  {   // tap beside the buttons closes; it doesn't change the screen
    Finger f;
    f.openMenu();
    f.hold(400, 30, 100);
    assert(f.g.open());
    assert(f.lift().type == Event::NONE && !f.g.open());
    f.hold(400, 30, 100);
    assert(f.lift().type == Event::NEXT);
  }
  {   // a touch the controller lost: no tap, no action
    Finger f;
    f.hold(400, 240, 100);
    f.g.cancel();
    assert(f.lift().type == Event::NONE);
    f.openMenu();
    const menu::Item b = item(SCREEN_SPEED, 0);
    f.hold(b.x + 50, b.y + 30, 1000);
    f.g.cancel();
    assert(f.lift().type == Event::NONE && f.g.open() && f.g.progress() == 0);
  }
  {   // left alone, or the screen changed under it: closes
    Finger f;
    f.openMenu();
    assert(f.lift(MENU_TIMEOUT_MS - 200).type == Event::NONE && f.g.open());
    f.lift(400);
    assert(!f.g.open());
    f.openMenu();
    f.screen = SCREEN_DTC;
    f.lift();
    assert(!f.g.open());
  }
  puts("menu ok");
}
