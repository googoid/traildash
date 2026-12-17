#include "settings.h"
#include "strip_cache.h"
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
  assert(flushes == 1);   // power-up waits for the base gradient only
}

static void buildAll() {
  while (ui::buildNext()) {}
  assert(flushes == 8);
}

static auto hashes(const UiState& s) {
  ui::prepare(s);
  std::array<uint32_t, board::StripCache::count> result;
  for (int i = 0; i < board::StripCache::count; ++i)
    result[i] = ui::stripHash(i * board::STRIP_ROWS, board::STRIP_ROWS, s);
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
  assert(!ui::buildNext());
  const int flushed = flushes;
  assert(hashes(other) == unchanged);
  boot();   // drawn on demand, in another order: same pixels
  assert(live == frame(normal) && liveDanger == frame(danger));
  assert(flushed == 10);  // only the affected pair, once
  for (int i = 0; i < board::StripCache::count; ++i) {
    assert(old[i] != updated[i]);
    assert(oldDanger[i] != updatedDanger[i]);
  }
  buildAll();
}

static void checkFrameRetry() {
  board::StripCache buffers[2];
  uint32_t values[board::StripCache::count]{};
  auto hash = [](int y, int rows, void* ctx) { return static_cast<uint32_t*>(ctx)[y / rows]; };
  auto success = [](const int*, int) { return true; };
  auto fail = [](const int* dirty, int count) {
    assert(count == 2 && dirty[0] == 2 && dirty[1] == 9);
    return false;  // the first changed strip may already have been copied
  };
  for (auto& buffer : buffers) {
    assert(buffer.draw(hash, values, success) == board::StripCache::count);
    assert(buffer.draw(hash, values, success) == 0);
  }
  values[2] = values[9] = 1;
  assert(buffers[0].draw(hash, values, fail) == -1);
  assert(buffers[0].draw(hash, values, success) == board::StripCache::count);
  assert(buffers[1].draw(hash, values, fail) == -1);
  values[2] = values[9] = 0;  // revert before the retry, old hashes are unsafe too
  assert(buffers[1].draw(hash, values, success) == board::StripCache::count);
  assert(buffers[0].draw(hash, values, success) == 2);
  assert(buffers[0].draw(nullptr, nullptr, success) == board::StripCache::count);
  assert(buffers[0].draw(hash, values, success) == board::StripCache::count);
}

int main() {
  checkFrameRetry();
  boot();
  UiState first;
  first.screen = SCREEN_SPEED;
  ui::prepare(first);
  assert(flushes == 2);    // the first frame draws only its own background
  buildAll();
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
