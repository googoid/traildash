#include "ota.h"
#include "sha256.h"
#include <mutex>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

namespace ota {

static std::mutex mutex;
static State st = IDLE;
static Error err = ERR_NONE;
static uint8_t* buf = nullptr;        // PSRAM, `size` bytes
static uint32_t size = 0, received = 0, acked = 0;
static uint8_t want[SHA_LEN];
static uint16_t owner = 0xFFFF;       // the connection sending it
static uint32_t lastRx = 0, lastResend = 0;
static bool moving = false;           // as of the last poll()

static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void wr32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void release() {
#ifdef ESP_PLATFORM
  heap_caps_free(buf);
#else
  free(buf);
#endif
  buf = nullptr;
}

static void fail(Error e) {
  release();
  st = FAILED;
  err = e;
}

static bool busy() { return st == RECEIVING || st == VERIFYING || st == SAVING || st == STAGED; }

bool control(uint16_t conn, bool paired, bool card, const uint8_t* p, size_t n, uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!n) return false;
  switch (p[0]) {
    case OP_BEGIN: {
      if (st == SAVING || st == STAGED) return false;             // too late to start over
      if (busy() && conn != owner) return false;                  // somebody else's: untouched
      release();
      owner = conn;
      size = received = acked = 0;
      st = FAILED;
      if (n != 1 + 4 + SHA_LEN) { err = ERR_REQUEST; return true; }
      if (!paired) { err = ERR_NOT_PAIRED; return true; }
      if (!card) { err = ERR_NO_CARD; return true; }
      if (moving) { err = ERR_MOVING; return true; }
      const uint32_t want_size = rd32(p + 1);
      if (want_size < 1024 || want_size > MAX_SIZE) { err = ERR_SIZE; return true; }
#ifdef ESP_PLATFORM
      buf = (uint8_t*)heap_caps_malloc(want_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
      buf = (uint8_t*)malloc(want_size);
#endif
      if (!buf) { err = ERR_MEMORY; return true; }
      size = want_size;
      memcpy(want, p + 5, SHA_LEN);
      lastRx = now;
      lastResend = now - RESEND_MS;
      st = RECEIVING;
      err = ERR_NONE;
      return true;
    }
    case OP_FINISH:
      if (st != RECEIVING || conn != owner) return false;
      if (received != size) fail(ERR_REQUEST);
      else st = VERIFYING;   // the SD task does the rest
      return true;
    case OP_ABORT:
      if (st == FAILED) { st = IDLE; err = ERR_NONE; return true; }
      if ((st != RECEIVING && st != VERIFYING) || conn != owner) return false;
      fail(ERR_ABORTED);
      return true;
    default:
      return false;
  }
}

Reply data(uint16_t conn, const uint8_t* p, size_t n, uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  if (st != RECEIVING || conn != owner || n <= DATA_HDR) return QUIET;
  const uint32_t off = rd32(p);
  const uint32_t len = (uint32_t)(n - DATA_HDR);
  if (off != received) {
    // Behind: a packet sent twice, nothing to do. Ahead: one in between is missing.
    if (off < received || (uint32_t)(now - lastResend) < RESEND_MS) return QUIET;
    lastResend = now;
    return RESEND;
  }
  if (len > size - received) { fail(ERR_REQUEST); return PROGRESS; }
  memcpy(buf + received, p + DATA_HDR, len);
  received += len;
  lastRx = now;
  if (received - acked < ACK_BYTES && received != size) return QUIET;
  acked = received;
  return PROGRESS;
}

void onDisconnect(uint16_t conn) {
  std::lock_guard<std::mutex> lock(mutex);
  if (conn != owner) return;
  if (st == RECEIVING || st == VERIFYING) fail(ERR_LINK);
  owner = 0xFFFF;
}

size_t status(uint8_t out[STATUS_LEN], bool resend) {
  std::lock_guard<std::mutex> lock(mutex);
  out[0] = VERSION;
  out[1] = st;
  out[2] = err;
  out[3] = resend ? FLAG_RESEND : 0;
  wr32(out + 4, received);
  wr32(out + 8, size);
  return STATUS_LEN;
}

Step poll(uint32_t now, bool isMoving) {
  std::lock_guard<std::mutex> lock(mutex);
  moving = isMoving;
  if (st == RECEIVING && (int32_t)(now - lastRx) > (int32_t)STALL_MS) {
    fail(ERR_STALLED);
    return STEP_CHANGED;
  }
  if (st != VERIFYING) return STEP_NONE;
  // (the lock is held over the checksum: only an abort or a disconnect would wait for it)
  Sha256 sha;
  sha.add(buf, size);
  uint8_t got[SHA_LEN];
  sha.finish(got);
  if (memcmp(got, want, SHA_LEN) != 0) { fail(ERR_CHECKSUM); return STEP_CHANGED; }
  if (buf[0] != 0xE9) { fail(ERR_IMAGE); return STEP_CHANGED; }   // ESP image magic
  if (moving) { fail(ERR_MOVING); return STEP_CHANGED; }
  st = SAVING;   // from here the buffer stays until saved()
  return STEP_SAVE;
}

const uint8_t* image(size_t& n, const uint8_t*& sha) {
  std::lock_guard<std::mutex> lock(mutex);
  n = st == SAVING ? size : 0;
  sha = want;
  return st == SAVING ? buf : nullptr;
}

void saved(bool ok) {
  std::lock_guard<std::mutex> lock(mutex);
  if (st != SAVING) return;
  if (ok) { release(); st = STAGED; }
  else fail(ERR_CARD);
}

State state() {
  std::lock_guard<std::mutex> lock(mutex);
  return st;
}

int percent() {
  std::lock_guard<std::mutex> lock(mutex);
  if (st == VERIFYING || st == SAVING || st == STAGED) return 100;
  if (st != RECEIVING || !size) return -1;
  return (int)((uint64_t)received * 100 / size);
}

}  // namespace ota
