// Text waiting for the SD task (diagnostics, probe and bus logs), in PSRAM.
//
// Writers append whole lines under the owner's lock; a full buffer drops the line and counts it.
// The one reader copies its share WITHOUT the lock: unread text never moves and writers only
// append behind it, so the lock is held for a few instructions instead of a large PSRAM copy
// with interrupts off. Pure C++ (tools/test/obd_test.cpp).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

class TextRing {
 public:
  void init(char* storage, size_t size) { buf = storage; cap = storage ? size : 0; head = len = 0; }
  bool ready() const { return cap != 0; }

  // Under the lock. Both parts or nothing.
  bool push(const char* a, size_t na, const char* b = nullptr, size_t nb = 0) {
    if (!cap || na + nb > cap - len) { lost++; return false; }
    put(a, na);
    put(b, nb);
    return true;
  }

  // The reader: begin() and end() under the lock, copy() between them without it.
  size_t begin(size_t max) const { return len < max ? len : max; }
  void copy(char* out, size_t n) const {
    const size_t first = n < cap - head ? n : cap - head;
    memcpy(out, buf + head, first);
    memcpy(out + first, buf, n - first);
  }
  void end(size_t n) {
    head = (head + n) % cap;
    len -= n;
  }

  size_t pending() const { return len; }
  uint32_t dropped() const { return lost; }   // lines lost because the reader was behind (or absent)

 private:
  void put(const char* p, size_t n) {
    const size_t at = (head + len) % cap;
    const size_t first = n < cap - at ? n : cap - at;
    memcpy(buf + at, p, first);
    memcpy(buf, p + first, n - first);
    len += n;
  }
  char* buf = nullptr;
  size_t cap = 0, head = 0, len = 0;
  uint32_t lost = 0;
};
