#pragma once
#include "board.h"
#include <string.h>

namespace board {

constexpr int STRIP_ROWS = 16;   // three strips must fit alongside the BLE controller

// One cache per frame buffer. A failed transfer may have overwritten any
// subset of the dirty rows, so neither the old nor the new hashes are safe.
struct StripCache {
  static constexpr int count = 480 / STRIP_ROWS;
  uint32_t last[count]{};
  bool valid = false;

  template<class Submit>
  int draw(HashFn hash, void* ctx, Submit submit) {
    int dirty[count], nd = 0;
    uint32_t next[count];
    for (int k = 0; k < count; k++) {
      next[k] = hash ? hash(k * STRIP_ROWS, STRIP_ROWS, ctx) : 0;
      if (!hash || !valid || next[k] != last[k]) dirty[nd++] = k;
    }
    valid = false;
    if (!submit(dirty, nd)) return -1;
    if (hash) {
      memcpy(last, next, sizeof last);
      valid = true;
    }
    return nd;
  }
};

}  // namespace board
