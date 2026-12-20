// Firmware update (src/ota.cpp): the phone's requests, lost and repeated packets, the checksum,
// and the image staged on the card (src/storage.cpp).
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>
#include <unistd.h>
#include "ota.h"
#include "sha256.h"
#include "storage.h"

using namespace ota;

static std::vector<uint8_t> image(size_t n) {
  std::vector<uint8_t> v(n);
  for (size_t i = 0; i < n; i++) v[i] = (uint8_t)(i * 31 + (i >> 8));
  v[0] = 0xE9;
  return v;
}
static void shaOf(const std::vector<uint8_t>& v, uint8_t out[SHA_LEN]) {
  Sha256 s;
  s.add(v.data(), v.size());
  s.finish(out);
}
static bool begin(uint16_t conn, const std::vector<uint8_t>& v, uint32_t now, bool paired = true, bool card = true) {
  uint8_t m[1 + 4 + SHA_LEN] = {OP_BEGIN};
  for (int i = 0; i < 4; i++) m[1 + i] = (uint8_t)(v.size() >> (8 * i));
  shaOf(v, m + 5);
  return control(conn, paired, card, m, sizeof m, now);
}
static bool op(uint16_t conn, uint8_t code, uint32_t now) { return control(conn, true, true, &code, 1, now); }
static Reply send(uint16_t conn, const std::vector<uint8_t>& v, uint32_t off, uint32_t len, uint32_t now) {
  std::vector<uint8_t> p(DATA_HDR + len);
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(off >> (8 * i));
  memcpy(p.data() + DATA_HDR, v.data() + off, len);
  return data(conn, p.data(), p.size(), now);
}
struct St { uint8_t state, error, flags; uint32_t offset, size; };
static St stat(bool resend = false) {
  uint8_t s[STATUS_LEN];
  assert(status(s, resend) == STATUS_LEN && s[0] == VERSION);
  auto u32 = [&](int i) { return (uint32_t)s[i] | s[i + 1] << 8 | s[i + 2] << 16 | (uint32_t)s[i + 3] << 24; };
  return {s[1], s[2], s[3], u32(4), u32(8)};
}
static void sendAll(uint16_t conn, const std::vector<uint8_t>& v, uint32_t now) {
  for (uint32_t off = 0; off < v.size(); off += 200)
    send(conn, v, off, (uint32_t)std::min<size_t>(200, v.size() - off), now);
}

int main() {
  const auto img = image(50000);

  // who and when
  assert(begin(1, img, 0, false) && stat().state == FAILED && stat().error == ERR_NOT_PAIRED);
  assert(begin(1, img, 0, true, false) && stat().error == ERR_NO_CARD);
  assert(poll(0, true) == STEP_NONE);
  assert(begin(1, img, 0) && stat().error == ERR_MOVING);
  assert(poll(0, false) == STEP_NONE);
  assert(begin(1, image(100), 0) && stat().error == ERR_SIZE);
  assert(percent() == -1);
  assert(op(1, OP_ABORT, 0) && stat().state == IDLE);

  // lost, early and repeated packets
  assert(begin(1, img, 0));
  assert(send(1, img, 0, 200, 10) == QUIET && send(1, img, 200, 200, 10) == QUIET);
  assert(send(1, img, 600, 200, 20) == RESEND && stat(true).flags == FLAG_RESEND && stat().offset == 400);
  assert(send(1, img, 800, 200, 30) == QUIET);          // one request per RESEND_MS
  assert(send(1, img, 1000, 200, 20 + RESEND_MS) == RESEND);
  assert(send(1, img, 0, 200, 400) == QUIET && stat().offset == 400);   // an old one again: ignored
  assert(send(1, img, 400, 200, 400) == QUIET && stat().offset == 600);
  assert(op(1, OP_FINISH, 500) && stat().state == FAILED && stat().error == ERR_REQUEST);   // not all there

  // given up when nothing comes, or the phone leaves
  assert(begin(1, img, 1000) && send(1, img, 0, 200, 2000) == QUIET);
  assert(poll(2000 + STALL_MS, false) == STEP_NONE);
  assert(poll(2001 + STALL_MS, false) == STEP_CHANGED && stat().error == ERR_STALLED && percent() == -1);
  assert(begin(1, img, 0));
  onDisconnect(2);
  assert(stat().state == RECEIVING);
  onDisconnect(1);
  assert(stat().state == FAILED && stat().error == ERR_LINK);

  // a wrong checksum, something that isn't firmware, a car that started moving
  {
    auto bad = img;
    assert(begin(1, img, 0));
    bad[777] ^= 1;
    sendAll(1, bad, 0);
    assert(op(1, OP_FINISH, 0) && poll(1, false) == STEP_CHANGED && stat().error == ERR_CHECKSUM);
    auto text = img;
    text[0] = 'T';
    assert(begin(1, text, 0));
    sendAll(1, text, 0);
    assert(op(1, OP_FINISH, 0) && poll(1, false) == STEP_CHANGED && stat().error == ERR_IMAGE);
    assert(begin(1, img, 0));
    sendAll(1, img, 0);
    assert(op(1, OP_FINISH, 0) && poll(1, true) == STEP_CHANGED && stat().error == ERR_MOVING);
    assert(poll(2, false) == STEP_NONE);
    assert(begin(1, img, 0) && op(1, OP_ABORT, 0) && stat().error == ERR_ABORTED);
  }

  // a clean transfer, acknowledged every ACK_BYTES and at the end
  assert(begin(1, img, 1000) && stat().state == RECEIVING && stat().size == img.size());
  assert(!begin(2, img, 1000));                       // another connection can't take it over
  assert(send(2, img, 0, 200, 1000) == QUIET && stat().offset == 0);
  int acks = 0;
  for (uint32_t off = 0; off < img.size(); off += 200)
    if (send(1, img, off, 200, 1000) == PROGRESS) acks++;
  assert(acks == (int)(img.size() / 4200) + 1 &&   // 21 packets pass ACK_BYTES; plus the last one
         stat().offset == img.size() && percent() == 100);
  assert(op(1, OP_FINISH, 1100) && stat().state == VERIFYING);
  assert(poll(1200, false) == STEP_SAVE && stat().state == SAVING);
  onDisconnect(1);                                    // too late to stop it
  size_t n;
  const uint8_t* sha;
  const uint8_t* got = ota::image(n, sha);
  assert(got && n == img.size() && memcmp(got, img.data(), n) == 0);

  // onto the "card" and back
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("traildash-ota-" + std::to_string(getpid()));
  fs::create_directories(dir);
  fs::current_path(dir);
  assert(storage::begin() && !storage::updateStaged());
  assert(storage::stageUpdate(got, n, sha));
  saved(true);
  assert(stat().state == STAGED && !begin(1, img, 2000));
  assert(storage::updateStaged());
  size_t size;
  uint8_t want[SHA_LEN], back[4096];
  assert(storage::openUpdate(size, want) && size == img.size() && memcmp(want, sha, SHA_LEN) == 0);
  assert(!storage::updateStaged());                   // never tried twice
  Sha256 s;
  for (int r; (r = storage::readUpdate(back, sizeof back)) > 0;) s.add(back, r);
  uint8_t sum[SHA_LEN];
  s.finish(sum);
  assert(memcmp(sum, want, SHA_LEN) == 0);
  storage::closeUpdate();
  assert(!fs::exists("incl/update.bin") && !storage::openUpdate(size, want));
  // a marker whose image is short is refused, and removed
  assert(storage::stageUpdate(img.data(), img.size(), want));
  fs::resize_file("incl/update.bin", 100);
  assert(!storage::openUpdate(size, want) && !storage::updateStaged());
  fs::current_path(fs::temp_directory_path());
  fs::remove_all(dir);
  return 0;
}
