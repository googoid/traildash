// SD card files over BLE (src/files.cpp): listing, download, upload, folders and deleting, run
// against a scratch folder that stands in for the card (built with TRAILDASH_SD_MOUNT ".").
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include <unistd.h>
#include "files.h"

using namespace files;
namespace fs = std::filesystem;

struct FakeLink : Link {
  size_t mtuPayload = 180;          // ATT MTU 183
  int room = 1 << 30;               // notifications it takes before "no room"
  std::vector<uint8_t> got;         // the download as the phone puts it together
  uint32_t expect = 0;              // offset of the next packet
  bool gap = false;
  std::string open;                 // "the drive log"
  uint64_t free = 1ull << 30;
  size_t packet(uint16_t) override { return mtuPayload; }
  bool send(uint16_t, const uint8_t* p, size_t n) override {
    if (room <= 0) return false;
    room--;
    assert(n > DATA_HDR && n <= mtuPayload);
    const uint32_t off = (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
    if (off != expect) gap = true;
    got.insert(got.end(), p + DATA_HDR, p + n);
    expect = off + (uint32_t)(n - DATA_HDR);
    return true;
  }
  bool inUse(const char* path) override {   // the file, or a folder it is in
    const size_t n = strlen(path);
    return !open.empty() && open.compare(0, n, path) == 0 && (open.size() == n || open[n] == '/');
  }
  uint64_t freeBytes() override { return free; }
  void reset(uint32_t from = 0) { got.clear(); expect = from; gap = false; room = 1 << 30; }
};

struct St { uint8_t state, error, flags; uint32_t offset, size; };
static St stat(bool resend = false) {
  uint8_t s[STATUS_LEN];
  assert(status(s, resend) == STATUS_LEN && s[0] == VERSION);
  auto u32 = [&](int i) { return (uint32_t)s[i] | s[i + 1] << 8 | s[i + 2] << 16 | (uint32_t)s[i + 3] << 24; };
  return {s[1], s[2], s[3], u32(4), u32(8)};
}

static std::vector<uint8_t> req(uint8_t code, const std::string& path, int num = -1) {
  std::vector<uint8_t> m = {code};
  if (num >= 0) for (int i = 0; i < 4; i++) m.push_back((uint8_t)((uint32_t)num >> (8 * i)));
  m.insert(m.end(), path.begin(), path.end());
  return m;
}
static bool ask(const std::vector<uint8_t>& m, uint16_t conn = 1, bool paired = true, bool card = true, uint32_t now = 0) {
  return control(conn, paired, card, m.data(), m.size(), now);
}
static void ack(uint32_t off, uint16_t conn = 1) {
  uint8_t m[5] = {OP_ACK};
  for (int i = 0; i < 4; i++) m[1 + i] = (uint8_t)(off >> (8 * i));
  control(conn, true, true, m, sizeof m, 0);
}
static Reply put(const std::vector<uint8_t>& v, uint32_t off, uint32_t len, uint32_t now = 0, uint16_t conn = 1) {
  std::vector<uint8_t> p(DATA_HDR + len);
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(off >> (8 * i));
  memcpy(p.data() + DATA_HDR, v.data() + off, len);
  return data(conn, p.data(), p.size(), now);
}

// Poll until the request is over, acknowledging what arrived like the app.
static St run(FakeLink& link, uint32_t now = 0) {
  for (int i = 0; i < 100000 && busy(); i++) {
    poll(now, link);
    if (stat().state == SENDING) ack(link.expect);
  }
  poll(now, link);   // (lets the buffer go)
  return stat();
}

static std::vector<uint8_t> bytes(size_t n, int seed) {
  std::vector<uint8_t> v(n);
  for (size_t i = 0; i < n; i++) v[i] = (uint8_t)(i * 7 + seed + (i >> 9));
  return v;
}
static void write(const std::string& path, const std::vector<uint8_t>& v) {
  std::ofstream(path, std::ios::binary).write((const char*)v.data(), (std::streamsize)v.size());
}
static std::vector<uint8_t> read(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// "d\t0\tname\n" / "f\t<bytes>\tname\n" lines -> name: size (-1 for a folder)
static std::map<std::string, long> entries(const std::vector<uint8_t>& text) {
  std::map<std::string, long> out;
  std::string s(text.begin(), text.end());
  size_t at = 0;
  while (at < s.size()) {
    const size_t end = s.find('\n', at);
    assert(end != std::string::npos);
    const std::string line = s.substr(at, end - at);
    const size_t t1 = line.find('\t'), t2 = line.find('\t', t1 + 1);
    assert(t1 == 1 && t2 != std::string::npos);
    out[line.substr(t2 + 1)] = line[0] == 'd' ? -1 : std::stol(line.substr(t1 + 1, t2 - t1 - 1));
    at = end + 1;
  }
  return out;
}

int main() {
  // a card of our own
  char dir[] = "/tmp/traildash-files-XXXXXX";
  assert(mkdtemp(dir));
  assert(chdir(dir) == 0);
  fs::create_directories("incl/logs");
  const auto log1 = bytes(100000, 1), cfg = bytes(300, 2);
  write("incl/logs/00001.csv", log1);
  write("incl/config.txt", cfg);
  FakeLink link;

  // who and what
  assert(ask(req(OP_LIST, ""), 1, false) && stat().state == FAILED && stat().error == ERR_NOT_PAIRED);
  assert(ask(req(OP_LIST, ""), 1, true, false) && stat().error == ERR_NO_CARD);
  for (const char* bad : {"/incl", "incl/", "incl//logs", "..", "incl/../x", "./incl", "a\\b", "a:b", "x.", "x ", "a\nb"})
    assert(ask(req(OP_LIST, bad)) && stat().error == ERR_REQUEST);
  assert(ask(req(OP_READ, "")) && stat().error == ERR_REQUEST);      // the root only for a listing
  assert(ask(req(OP_DELETE, "")) && stat().error == ERR_REQUEST);
  assert(ask({OP_READ, 1, 2}) && stat().error == ERR_REQUEST);       // too short
  assert(ask({99}) && stat().error == ERR_REQUEST);
  assert(ask(req(OP_LIST, std::string(MAX_PATH + 1, 'a'))) && stat().error == ERR_REQUEST);
  assert(ask({OP_ABORT}) && stat().state == IDLE);

  // listing
  link.reset();
  assert(ask(req(OP_LIST, "")) && stat().state == WORKING && busy());
  St s = run(link);
  assert(s.state == DONE && !link.gap && link.got.size() == s.size);
  auto e = entries(link.got);
  assert(e.size() == 1 && e["incl"] == -1);
  link.reset();
  assert(ask(req(OP_LIST, "incl")) && run(link).state == DONE);
  e = entries(link.got);
  assert(e.size() == 2 && e["logs"] == -1 && e["config.txt"] == 300);
  assert(ask(req(OP_LIST, "nothing")) && run(link).error == ERR_NOT_FOUND);
  assert(ask(req(OP_LIST, "incl/config.txt")) && run(link).error == ERR_NOT_DIR);
  link.reset();   // an empty folder
  fs::create_directory("empty");
  assert(ask(req(OP_LIST, "empty")) && run(link).state == DONE && link.got.empty());

  // download: in order, within the window, and from an offset
  link.reset();
  assert(ask(req(OP_READ, "incl/logs/00001.csv", 0)));
  poll(0, link);
  assert(stat().state == SENDING && stat().size == log1.size());
  for (int i = 0; i < 50; i++) poll(0, link);   // no acks: it stops at the window
  assert(link.got.size() == WINDOW && stat().offset == WINDOW);
  ack(WINDOW);
  s = run(link);
  assert(s.state == DONE && !link.gap && link.got == log1);
  link.reset(70000);
  assert(ask(req(OP_READ, "incl/logs/00001.csv", 70000)) && run(link).state == DONE);
  assert(std::vector<uint8_t>(log1.begin() + 70000, log1.end()) == link.got);
  assert(ask(req(OP_READ, "incl/logs/00001.csv", 100001)) && run(link).error == ERR_REQUEST);
  assert(ask(req(OP_READ, "incl/logs", 0)) && run(link).error == ERR_IS_DIR);
  assert(ask(req(OP_READ, "incl/none.txt", 0)) && run(link).error == ERR_NOT_FOUND);
  // the link has no room for a while: nothing lost or doubled
  link.reset();
  assert(ask(req(OP_READ, "incl/logs/00001.csv", 0)));
  for (int i = 0; i < 2000 && busy(); i++) {
    link.room = i % 3 ? 2 : 0;
    poll(0, link);
    ack(link.expect);
  }
  assert(stat().state == DONE && link.got == log1 && !link.gap);
  // the drive log can be read while it is written
  link.open = "./incl/logs/00001.csv";
  link.reset();
  assert(ask(req(OP_READ, "incl/logs/00001.csv", 0)) && run(link).state == DONE && link.got == log1);

  // upload: a new file, then one in place of another
  const auto up = bytes(150000, 3);
  assert(ask(req(OP_WRITE, "incl/new.bin", (int)up.size())));
  poll(0, link);
  assert(stat().state == RECEIVING && stat().offset == 0 && stat().size == up.size());
  uint32_t sent = 0;
  for (int i = 0; i < 100000 && stat().state == RECEIVING; i++) {
    while (sent < up.size() && sent - stat().offset < WINDOW) {
      const uint32_t n = (uint32_t)std::min<size_t>(176, up.size() - sent);
      assert(put(up, sent, n) == QUIET);
      sent += n;
    }
    poll(0, link);
  }
  assert(stat().state == DONE && stat().offset == up.size() && read("incl/new.bin") == up);
  assert(!fs::exists(".tdupload.tmp"));
  poll(0, link);
  const auto cfg2 = bytes(500, 4);
  assert(ask(req(OP_WRITE, "incl/config.txt", (int)cfg2.size())));
  poll(0, link);
  assert(put(cfg2, 0, 250) == QUIET && put(cfg2, 250, 250) == QUIET);
  s = run(link);
  assert(s.state == DONE && read("incl/config.txt") == cfg2);
  // an empty file
  assert(ask(req(OP_WRITE, "empty/zero.txt", 0)) && run(link).state == DONE && fs::file_size("empty/zero.txt") == 0);

  // lost, early, repeated and too many upload packets
  assert(ask(req(OP_WRITE, "incl/b.bin", (int)up.size()), 1, true, true, 1000));
  poll(1000, link);
  assert(put(up, 0, 100, 1000) == QUIET && put(up, 100, 100, 1000) == QUIET);
  assert(put(up, 300, 100, 1000) == RESEND && stat(true).flags == FLAG_RESEND);
  assert(put(up, 400, 100, 1010) == QUIET);                  // one request per RESEND_MS
  assert(put(up, 500, 100, 1000 + RESEND_MS) == RESEND);
  assert(put(up, 0, 100, 1400) == QUIET);                    // an old one again: ignored
  poll(1400, link);
  assert(stat().offset == 200);
  // gone quiet: given up, and the half file is not left behind
  assert(poll(1400 + STALL_MS, link) == false);
  assert(poll(1401 + STALL_MS, link) && stat().error == ERR_STALLED);
  poll(1401 + STALL_MS, link);
  assert(!fs::exists(".tdupload.tmp") && !fs::exists("incl/b.bin"));
  // more than it said
  assert(ask(req(OP_WRITE, "incl/c.bin", 100)));
  poll(0, link);
  assert(put(up, 0, 150) == CHANGED && stat().state == FAILED && stat().error == ERR_REQUEST);
  poll(0, link);
  assert(!fs::exists(".tdupload.tmp") && !fs::exists("incl/c.bin"));
  // no room in the ring: the phone ran too far ahead
  assert(ask(req(OP_WRITE, "incl/d.bin", (int)up.size())));
  poll(0, link);
  for (uint32_t off = 0; off < BUF_LEN; off += 200) put(up, off, 200, 0);
  assert(put(up, BUF_LEN, 200, 5000) == RESEND);
  assert(ask({OP_ABORT}) && stat().state == IDLE);
  poll(0, link);
  assert(!fs::exists(".tdupload.tmp") && !fs::exists("incl/d.bin"));

  // refused uploads
  assert(ask(req(OP_WRITE, "nowhere/x.bin", 10)) && run(link).error == ERR_NOT_FOUND);
  assert(ask(req(OP_WRITE, "incl/config.txt/x", 10)) && run(link).error == ERR_NOT_DIR);
  assert(ask(req(OP_WRITE, "incl/logs", 10)) && run(link).error == ERR_IS_DIR);
  assert(ask(req(OP_WRITE, "incl/logs/00001.csv", 10)) && run(link).error == ERR_IN_USE);
  link.free = 100000;
  assert(ask(req(OP_WRITE, "incl/big.bin", 50000)) && run(link).error == ERR_FULL);
  link.free = 1ull << 30;

  // the phone leaves halfway
  assert(ask(req(OP_WRITE, "incl/e.bin", (int)up.size())));
  poll(0, link);
  put(up, 0, 200);
  onDisconnect(2);
  assert(stat().state == RECEIVING);   // someone else
  onDisconnect(1);
  assert(stat().state == FAILED && stat().error == ERR_LINK);
  poll(0, link);
  assert(!fs::exists(".tdupload.tmp") && !fs::exists("incl/e.bin"));

  // one request at a time: another phone can't take over, the same one replaces its own
  assert(ask(req(OP_READ, "incl/logs/00001.csv", 0)));
  poll(0, link);
  assert(!ask(req(OP_LIST, ""), 2) && stat().state == SENDING);
  assert(!ask({OP_ABORT}, 2) && stat().state == SENDING);
  link.reset();
  assert(ask(req(OP_LIST, "incl")) && run(link).state == DONE && entries(link.got).count("new.bin"));

  // folders and deleting
  assert(ask(req(OP_MKDIR, "incl/maps")) && run(link).state == DONE && fs::is_directory("incl/maps"));
  assert(ask(req(OP_MKDIR, "incl/maps")) && run(link).error == ERR_EXISTS);
  assert(ask(req(OP_MKDIR, "x/y")) && run(link).error == ERR_NOT_FOUND);
  assert(ask(req(OP_DELETE, "incl/logs")) && run(link).error == ERR_IN_USE);   // the drive log's folder
  assert(ask(req(OP_DELETE, "incl/logs/00001.csv")) && run(link).error == ERR_IN_USE);
  link.open.clear();
  assert(ask(req(OP_DELETE, "incl/logs")) && run(link).error == ERR_NOT_EMPTY);
  assert(ask(req(OP_DELETE, "incl/logs/00001.csv")) && run(link).state == DONE && !fs::exists("incl/logs/00001.csv"));
  assert(ask(req(OP_DELETE, "incl/logs")) && run(link).state == DONE && !fs::exists("incl/logs"));
  assert(ask(req(OP_DELETE, "incl/logs")) && run(link).error == ERR_NOT_FOUND);

  // a folder with everything in it, a piece at a time
  auto tree = [] {
    fs::create_directories("tree/a/b/c");
    fs::create_directories("tree/empty");
    for (int i = 0; i < 30; i++) write("tree/a/f" + std::to_string(i) + ".csv", bytes(100, i));
    write("tree/a/b/c/deep.txt", bytes(10, 1));
    write("tree/top.txt", bytes(10, 2));
  };
  const uint32_t treeItems = 32 + 5;   // files, then tree a b c empty
  tree();
  link.open = "./tree/a/b/c/deep.txt";   // the drive log: nothing goes
  assert(ask(req(OP_DELETE_ALL, "tree")) && run(link).error == ERR_IN_USE && fs::exists("tree/top.txt"));
  assert(ask(req(OP_DELETE_ALL, "tree/a/b")) && run(link).error == ERR_IN_USE && fs::exists("tree/a/b/c/deep.txt"));
  assert(ask(req(OP_DELETE, "tree/a/b/c")) && run(link).error == ERR_IN_USE);
  link.open = "./tree/a/b/c/deep.tx";   // only a name that starts the same
  assert(ask(req(OP_DELETE_ALL, "tree/a/b/c/deep.txt")) && run(link).state == DONE && !fs::exists("tree/a/b/c/deep.txt"));
  write("tree/a/b/c/deep.txt", bytes(10, 1));
  link.open.clear();
  assert(ask(req(OP_DELETE_ALL, "tree"), 1, true, true, 0));
  poll(0, link);   // started
  assert(stat().state == WORKING && stat().offset == 0);
  poll(0, link);   // the first few
  assert(stat().state == WORKING && stat().offset > 0 && stat().offset < treeItems && busy());
  assert(!poll(DELETE_NOTE_MS - 1, link) && poll(DELETE_NOTE_MS, link));   // now and then: how far
  assert(!fs::exists("tree/top.txt") || fs::exists("tree/a"));
  s = run(link, DELETE_NOTE_MS);
  assert(s.state == DONE && s.offset == treeItems && !fs::exists("tree"));
  // called off halfway: what went stays gone, the rest is there; again and it's all gone
  tree();
  assert(ask(req(OP_DELETE_ALL, "tree")));
  poll(0, link);
  poll(0, link);
  assert(stat().state == WORKING && ask({OP_ABORT}));
  poll(0, link);
  assert(!busy() && fs::exists("tree"));
  assert(ask(req(OP_DELETE_ALL, "tree")) && run(link).state == DONE && !fs::exists("tree"));
  // the drive log starts in it meanwhile
  tree();
  assert(ask(req(OP_DELETE_ALL, "tree")));
  poll(0, link);
  write("tree/a/b/log.csv", {});
  link.open = "./tree/a/b/log.csv";
  assert(run(link).error == ERR_IN_USE && fs::exists("tree/a/b/log.csv"));
  link.open.clear();
  assert(ask(req(OP_DELETE_ALL, "tree")) && run(link).state == DONE && !fs::exists("tree"));
  // a file, nothing, the root
  write("one.txt", bytes(10, 3));
  assert(ask(req(OP_DELETE_ALL, "one.txt")) && run(link).state == DONE && !fs::exists("one.txt"));
  assert(ask(req(OP_DELETE_ALL, "one.txt")) && run(link).error == ERR_NOT_FOUND);
  assert(ask(req(OP_DELETE_ALL, "")) && stat().error == ERR_REQUEST);

  // a listing too long for the buffer is cut, and says so
  fs::create_directory("many");
  for (int i = 0; i < 2000; i++) write("many/" + std::string(30, 'n') + std::to_string(i) + ".csv", {});
  link.reset();
  assert(ask(req(OP_LIST, "many")));
  s = run(link);
  assert(s.state == DONE && (s.flags & FLAG_TRUNCATED) && s.size <= BUF_LEN && !entries(link.got).empty());

  assert(chdir("/") == 0);
  fs::remove_all(dir);
  printf("files tests passed\n");
  return 0;
}
