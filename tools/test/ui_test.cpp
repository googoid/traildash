#include "settings.h"
#include "ui.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>

constexpr int pixels = 480 * 480;
static uint16_t backgrounds[8][pixels];
static int allocations, flushes;

static void boot() {
  allocations = flushes = 0;
  assert(ui::begin([](size_t n) -> void* {
    assert(n == sizeof backgrounds[0] && allocations < 8);
    return backgrounds[allocations++];
  }, [](void*, size_t n) {
    assert(n == sizeof backgrounds[0]);
    ++flushes;
  }));
  assert(flushes == 8);
}

static auto hashes(const UiState& s) {
  ui::prepare(s);
  std::array<uint32_t, 30> result;
  for (int i = 0; i < 30; ++i) result[i] = ui::stripHash(i * 16, 16, s);
  return result;
}

static auto frame(const UiState& s) {
  std::vector<uint16_t> fb(pixels);
  ui::renderFull(fb.data(), s);
  return fb;
}

static void checkUpdate(Screen screen, const char* edit) {
  UiState normal, danger, other;
  normal.screen = danger.screen = screen;
  danger.roll = 45;
  other.screen = screen == SCREEN_DUAL ? SCREEN_ENGINE : SCREEN_DUAL;
  const auto old = hashes(normal), oldDanger = hashes(danger), unchanged = hashes(other);
  double odo;
  assert(settings::updateFromPhone(edit, odo));
  const auto live = frame(normal), liveDanger = frame(danger);
  const auto updated = hashes(normal), updatedDanger = hashes(danger);
  const int flushed = flushes;
  assert(hashes(other) == unchanged);
  boot();
  assert(live == frame(normal) && liveDanger == frame(danger));
  assert(flushed == 10);  // only the affected pair, once
  for (int i = 0; i < 30; ++i) {
    assert(old[i] != updated[i]);
    assert(oldDanger[i] != updatedDanger[i]);
  }
}

int main() {
  boot();
  checkUpdate(SCREEN_DUAL, "roll_warn=11\nroll_danger=19");
  checkUpdate(SCREEN_DUAL, "pitch_warn=14\npitch_danger=22");
  checkUpdate(SCREEN_ENGINE, "redline=3500");
  assert(settings::update("backlight=40"));
  UiState s;
  s.roll = 17;
  ui::prepare(s);
  const auto* bg = ui::background(s);
  assert(flushes == 8);
  assert(settings::update("roll_warn=10\nroll_danger=16"));
  assert(ui::background(s) == bg);  // keep this frame consistent through the last strip
  ui::prepare(s);
  assert(ui::background(s) != bg);
  puts("UI tests passed");
}
