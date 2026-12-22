#include "files.h"
#include <errno.h>
#include <mutex>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#include <ff.h>
#endif

#ifndef TRAILDASH_SD_MOUNT
#define TRAILDASH_SD_MOUNT "/sdcard"
#endif

namespace files {

static constexpr uint16_t NO_CONN = 0xFFFF;
static constexpr char TEMP_NAME[] = ".tdupload.tmp";   // in the root: an upload until all of it is there
static constexpr uint32_t CHUNK = 16384;                // card read or write per step
static constexpr int PACKETS_PER_POLL = 48;
static constexpr int DELETES_PER_POLL = 8;              // files or folders removed per step
static_assert(MAX_DEPTH_PATH <= BUF_LEN, "OP_DELETE_ALL keeps its path in buf");

// ---- shared by the BLE host task and the SD task (mutex)
static std::mutex mutex;
static State st = IDLE;
static Error err = ERR_NONE;
static uint8_t flags = 0;
static uint8_t op = 0;
static uint16_t conn_ = NO_CONN;
static uint32_t job = 0;          // counts requests: the SD task drops the work of an older one
static char path[MAX_PATH + 1];
static uint32_t size = 0, from = 0;
static uint32_t pos = 0;          // download: bytes sent; upload: bytes on the card
static uint32_t acked = 0;        // download: what the phone has
static uint32_t received = 0;     // upload: bytes taken into the ring
static uint32_t lastRx = 0, lastResend = 0;
static uint8_t* ring = nullptr;   // the SD task's buffer while an upload runs: [pos, received) is unwritten

// ---- SD task only
static uint32_t current = 0;      // the job the SD task works on (0: none)
static uint8_t* buf = nullptr;    // BUF_LEN, then one packet
static FILE* file = nullptr;
static bool fromBuf = false;      // the download is a listing in buf, not `file`
static bool uploading = false;    // `file` is the temporary file of an upload
static uint32_t have = 0, haveAt = 0;   // download: buf holds bytes haveAt .. haveAt + have
static uint32_t lastAck = 0;      // upload: offset last notified
static DIR* walkDir = nullptr;    // OP_DELETE_ALL: the folder it is emptying (the path is in buf)
static size_t walkRoot = 0, walkLen = 0;   // the length of the folder to delete, of the one in walkDir
static bool walkRemoved = false;  // something in the open folder was removed since it was opened
static uint32_t lastNote = 0;     // OP_DELETE_ALL: when the status last said how far it got
static char full[sizeof TRAILDASH_SD_MOUNT + 1 + MAX_PATH + 1];
static constexpr char tempPath[] = TRAILDASH_SD_MOUNT "/.tdupload.tmp";

static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void wr32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static bool active(State s) { return s == WORKING || s == SENDING || s == RECEIVING; }

// Relative, '/'-separated, every part a name FAT takes as it is (it would drop trailing dots and
// spaces, and never has "." or ".." here). Empty = the root, only where `root` allows it.
static bool validPath(const uint8_t* s, size_t n, bool root) {
  if (n > MAX_PATH) return false;
  if (!n) return root;
  size_t start = 0;
  for (size_t i = 0; i <= n; i++) {
    if (i < n && s[i] != '/') {
      const uint8_t c = s[i];
      if (c < 0x20 || c == 0x7F || strchr("\\:*?\"<>|", c)) return false;
      continue;
    }
    const size_t len = i - start;
    if (!len || s[i - 1] == '.' || s[i - 1] == ' ') return false;   // also "." and ".."
    start = i + 1;
  }
  return true;
}

// ------------------------------------------------------------------ BLE host task

bool control(uint16_t conn, bool paired, bool card, const uint8_t* p, size_t n, uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!n) return false;
  const uint8_t code = p[0];
  if (code == OP_ACK) {
    if (n != 5 || st != SENDING || conn != conn_) return false;
    const uint32_t off = rd32(p + 1);
    if (off > acked && off <= pos) acked = off;
    lastRx = now;
    return false;
  }
  if (active(st) && conn != conn_) return false;   // another phone's: untouched
  if (code == OP_ABORT) {
    if (n != 1 || conn != conn_) return false;
    job++;
    st = IDLE;
    err = ERR_NONE;
    flags = 0;
    return true;
  }
  job++;   // whatever ran before is dropped
  conn_ = conn;
  op = code;
  st = FAILED;
  flags = 0;
  size = from = pos = acked = received = 0;
  const size_t hdr = code == OP_READ || code == OP_WRITE ? 5 : 1;
  if (code < OP_LIST || code > OP_DELETE_ALL || n < hdr) { err = ERR_REQUEST; return true; }
  if (!paired) { err = ERR_NOT_PAIRED; return true; }
  if (!card) { err = ERR_NO_CARD; return true; }
  if (!validPath(p + hdr, n - hdr, code == OP_LIST)) { err = ERR_REQUEST; return true; }
  memcpy(path, p + hdr, n - hdr);
  path[n - hdr] = 0;
  if (code == OP_READ) from = rd32(p + 1);
  if (code == OP_WRITE) size = rd32(p + 1);
  lastRx = now;
  lastResend = now - RESEND_MS;
  st = WORKING;
  err = ERR_NONE;
  return true;
}

Reply data(uint16_t conn, const uint8_t* p, size_t n, uint32_t now) {
  std::lock_guard<std::mutex> lock(mutex);
  if (st != RECEIVING || conn != conn_ || !ring || n <= DATA_HDR) return QUIET;
  const uint32_t off = rd32(p);
  const uint32_t len = (uint32_t)(n - DATA_HDR);
  lastRx = now;
  // Behind: sent twice, nothing to do. Ahead (one in between is missing) or no room: again.
  if (off < received) return QUIET;
  if (off != received || len > pos + BUF_LEN - received) {
    if ((uint32_t)(now - lastResend) < RESEND_MS) return QUIET;
    lastResend = now;
    return RESEND;
  }
  if (len > size - received) {   // more than it announced
    job++;
    st = FAILED;
    err = ERR_REQUEST;
    return CHANGED;
  }
  const uint32_t at = received % BUF_LEN;
  const uint32_t first = len < BUF_LEN - at ? len : BUF_LEN - at;
  memcpy(ring + at, p + DATA_HDR, first);
  memcpy(ring, p + DATA_HDR + first, len - first);
  received += len;
  return QUIET;
}

void onDisconnect(uint16_t conn) {
  std::lock_guard<std::mutex> lock(mutex);
  if (conn != conn_) return;
  if (active(st)) {
    job++;
    st = FAILED;
    err = ERR_LINK;
  }
  conn_ = NO_CONN;
}

size_t status(uint8_t out[STATUS_LEN], bool resend) {
  std::lock_guard<std::mutex> lock(mutex);
  out[0] = VERSION;
  out[1] = st;
  out[2] = err;
  out[3] = (uint8_t)(flags | (resend ? FLAG_RESEND : 0));
  wr32(out + 4, pos);
  wr32(out + 8, size);
  return STATUS_LEN;
}

bool busy() {
  std::lock_guard<std::mutex> lock(mutex);
  return active(st);
}

uint16_t owner() {
  std::lock_guard<std::mutex> lock(mutex);
  return conn_;
}

// ------------------------------------------------------------------ SD task

// Apply `f` to the shared state if the request is still job `j` (not replaced or given up).
template <class F>
static bool commit(uint32_t j, F f) {
  std::lock_guard<std::mutex> lock(mutex);
  if (job != j) return false;
  f();
  return true;
}

static void closeFile() {
  if (file) fclose(file);
  file = nullptr;
}

// The SD task's end of a request: close what it had open, and remove the temporary file of an
// upload that didn't make it.
static void drop() {
  closeFile();
  if (walkDir) closedir(walkDir);
  walkDir = nullptr;
  if (uploading) unlink(tempPath);
  uploading = false;
  fromBuf = false;
  have = haveAt = 0;
}

static bool finish(uint32_t j, Error e) {
  drop();
  return commit(j, [&] {
    st = e ? FAILED : DONE;
    err = e;
  });
}

static Error errnoError(int e) {
  return e == ENOENT || e == ENOTDIR ? ERR_NOT_FOUND : e == ENOSPC ? ERR_FULL : ERR_CARD;
}

// Append one listing line to buf; false when it doesn't fit.
static bool addEntry(size_t& n, bool dir, uint64_t bytes, const char* name) {
  const int k = snprintf((char*)buf + n, BUF_LEN - n, "%c\t%llu\t%s\n", dir ? 'd' : 'f',
                         (unsigned long long)(dir ? 0 : bytes), name);
  if (k < 0 || (size_t)k >= BUF_LEN - n) return false;
  n += (size_t)k;
  return true;
}

static Error list(const char* rel, size_t& n, bool& truncated) {
  n = 0;
  truncated = false;
  struct stat info;
  if (stat(full, &info) != 0) return rel[0] ? errnoError(errno) : ERR_CARD;
  if (!S_ISDIR(info.st_mode)) return ERR_NOT_DIR;
  const bool root = !rel[0];
#ifdef ESP_PLATFORM
  // FatFs itself: its entries carry the size. stat() for each would search the folder again for
  // every one of them (a minute for a full logs folder). The card is FatFs drive 0, as SD_MMC
  // takes it too.
  char fpath[4 + MAX_PATH + 1];
  snprintf(fpath, sizeof fpath, "0:/%s", rel);
  FF_DIR d;
  if (f_opendir(&d, fpath) != FR_OK) return ERR_CARD;
  FILINFO fi;
  Error e = ERR_NONE;
  for (;;) {
    const FRESULT r = f_readdir(&d, &fi);
    if (r != FR_OK) { e = ERR_CARD; break; }
    if (!fi.fname[0]) break;
    if (root && !strcmp(fi.fname, TEMP_NAME)) continue;
    if (!addEntry(n, fi.fattrib & AM_DIR, fi.fsize, fi.fname)) { truncated = true; break; }
  }
  f_closedir(&d);
  return e;
#else
  DIR* d = opendir(full);
  if (!d) return ERR_CARD;
  while (struct dirent* ent = readdir(d)) {
    if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
    if (root && !strcmp(ent->d_name, TEMP_NAME)) continue;
    char p[sizeof full + 256];
    snprintf(p, sizeof p, "%s/%s", full, ent->d_name);
    if (stat(p, &info) != 0) continue;
    if (!addEntry(n, S_ISDIR(info.st_mode), (uint64_t)info.st_size, ent->d_name)) { truncated = true; break; }
  }
  closedir(d);
  return ERR_NONE;
#endif
}

static bool folderEmpty(const char* p) {
  DIR* d = opendir(p);
  if (!d) return false;
  bool empty = true;
  while (struct dirent* ent = readdir(d)) {
    if (strcmp(ent->d_name, ".") && strcmp(ent->d_name, "..")) { empty = false; break; }
  }
  closedir(d);
  return empty;
}

// The folder an upload goes to is there.
static Error parentOk(const char* rel) {
  const char* slash = strrchr(rel, '/');
  if (!slash) return ERR_NONE;   // the root
  char parent[sizeof full];
  snprintf(parent, sizeof parent, "%s/%.*s", TRAILDASH_SD_MOUNT, (int)(slash - rel), rel);
  struct stat info;
  if (stat(parent, &info) != 0) return ERR_NOT_FOUND;
  return S_ISDIR(info.st_mode) ? ERR_NONE : ERR_NOT_DIR;
}

// Put the completed upload in place of its file.
static Error install(Link& link) {
  const bool good = fflush(file) == 0 && fsync(fileno(file)) == 0;
  const bool closed = fclose(file) == 0;
  file = nullptr;
  if (!good || !closed) return ERR_CARD;
  struct stat info;
  if (stat(full, &info) == 0) {   // replaced: FAT can't rename over a file
    if (S_ISDIR(info.st_mode)) return ERR_IS_DIR;
    if (link.inUse(full)) return ERR_IN_USE;
    if (unlink(full) != 0) return ERR_CARD;
  }
  if (rename(tempPath, full) != 0) return ERR_CARD;
  uploading = false;   // it is the file now
  return ERR_NONE;
}

struct Snapshot {
  uint32_t job;
  State st;
  uint8_t op;
  uint16_t conn;
  uint32_t size, from, pos, acked, received;
  char path[MAX_PATH + 1];
};

// Start request `s` (state WORKING). True: the status changed.
static bool start(const Snapshot& s, uint32_t now, Link& link) {
  current = s.job;
  if (!buf) {
#ifdef ESP_PLATFORM
    buf = (uint8_t*)heap_caps_malloc(BUF_LEN + MAX_PACKET, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    buf = (uint8_t*)malloc(BUF_LEN + MAX_PACKET);
#endif
    if (!buf) return finish(s.job, ERR_MEMORY);
  }
  snprintf(full, sizeof full, s.path[0] ? "%s/%s" : "%s", TRAILDASH_SD_MOUNT, s.path);
  struct stat info;
  const bool exists = stat(full, &info) == 0;
  const int statErr = exists ? 0 : errno;
  switch (s.op) {
    case OP_LIST: {
      size_t n;
      bool truncated;
      const Error e = list(s.path, n, truncated);
      if (e) return finish(s.job, e);
      fromBuf = true;
      haveAt = 0;
      have = (uint32_t)n;
      return commit(s.job, [&] {
        st = SENDING;
        size = (uint32_t)n;
        pos = acked = 0;
        flags = truncated ? FLAG_TRUNCATED : 0;
        lastRx = now;
      });
    }
    case OP_READ: {
      if (!exists) return finish(s.job, errnoError(statErr));
      if (S_ISDIR(info.st_mode)) return finish(s.job, ERR_IS_DIR);
      if ((uint64_t)info.st_size > UINT32_MAX) return finish(s.job, ERR_REQUEST);
      const uint32_t bytes = (uint32_t)info.st_size;
      if (s.from > bytes) return finish(s.job, ERR_REQUEST);
      file = fopen(full, "rb");
      if (!file || fseek(file, (long)s.from, SEEK_SET) != 0) return finish(s.job, ERR_CARD);
      haveAt = s.from;
      have = 0;
      return commit(s.job, [&] {
        st = SENDING;
        size = bytes;
        pos = acked = s.from;
        lastRx = now;
      });
    }
    case OP_WRITE: {
      if (Error e = parentOk(s.path)) return finish(s.job, e);
      if (exists && S_ISDIR(info.st_mode)) return finish(s.job, ERR_IS_DIR);
      if (link.inUse(full)) return finish(s.job, ERR_IN_USE);
      if (link.freeBytes() < (uint64_t)s.size + 65536) return finish(s.job, ERR_FULL);
      unlink(tempPath);   // what an earlier upload left
      file = fopen(tempPath, "wb");
      if (!file) return finish(s.job, ERR_CARD);
      uploading = true;
      lastAck = 0;
      const bool taken = commit(s.job, [&] {
        st = RECEIVING;
        ring = buf;
        received = pos = 0;
        lastRx = now;
      });
      if (!taken) drop();
      return taken;
    }
    case OP_MKDIR:
      if (exists) return finish(s.job, ERR_EXISTS);
      if (Error e = parentOk(s.path)) return finish(s.job, e);
      return finish(s.job, mkdir(full, 0777) == 0 ? ERR_NONE : errnoError(errno));
    case OP_DELETE:
    case OP_DELETE_ALL:
      if (!exists) return finish(s.job, errnoError(statErr));
      if (link.inUse(full)) return finish(s.job, ERR_IN_USE);
      if (!S_ISDIR(info.st_mode)) return finish(s.job, unlink(full) == 0 ? ERR_NONE : ERR_CARD);
      if (s.op == OP_DELETE_ALL) {   // a piece at a time: deleteSome
        walkRoot = walkLen = strlen(full);
        memcpy(buf, full, walkLen + 1);
        walkRemoved = false;
        lastNote = now;
        return false;
      }
      if (!folderEmpty(full)) return finish(s.job, ERR_NOT_EMPTY);
      return finish(s.job, rmdir(full) == 0 ? ERR_NONE : ERR_CARD);
    default:
      return finish(s.job, ERR_REQUEST);
  }
}

// OP_DELETE_ALL: a few more files and folders off the card, depth first. The folder's path is in
// buf (up to MAX_DEPTH_PATH), walkLen long; walkDir reads it. True: the status changed.
static bool deleteSome(const Snapshot& s, uint32_t now, Link& link) {
  char* const walk = (char*)buf;
  uint32_t removed = s.pos;
  for (int k = 0; k < DELETES_PER_POLL; k++) {
    if (!walkDir) {
      walkDir = opendir(walk);
      if (!walkDir) return finish(s.job, ERR_CARD);
      walkRemoved = false;
    }
    struct dirent* ent;
    do ent = readdir(walkDir);
    while (ent && (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")));
    if (!ent) {   // all of it read: the folder itself
      closedir(walkDir);
      walkDir = nullptr;
      if (rmdir(walk) != 0) {
        // Some file systems skip entries when one goes while a folder is read: once more.
        if (walkRemoved) continue;
        return finish(s.job, ERR_CARD);
      }
      removed++;
      if (walkLen == walkRoot) {
        commit(s.job, [&] { pos = removed; });
        return finish(s.job, ERR_NONE);
      }
      while (walk[walkLen] != '/') walkLen--;   // up to the folder it was in
      walk[walkLen] = 0;
      continue;
    }
    const size_t name = strlen(ent->d_name);
    if (walkLen + 1 + name >= MAX_DEPTH_PATH) return finish(s.job, ERR_CARD);
    walk[walkLen] = '/';
    memcpy(walk + walkLen + 1, ent->d_name, name + 1);
    bool dir = ent->d_type == DT_DIR;
    if (ent->d_type == DT_UNKNOWN) {
      struct stat info;
      dir = stat(walk, &info) == 0 && S_ISDIR(info.st_mode);
    }
    if (dir) {   // down into it
      closedir(walkDir);
      walkDir = nullptr;
      walkLen += 1 + name;
      continue;
    }
    if (link.inUse(walk)) return finish(s.job, ERR_IN_USE);
    if (unlink(walk) != 0) return finish(s.job, ERR_CARD);
    walk[walkLen] = 0;
    walkRemoved = true;
    removed++;
  }
  const bool note = (uint32_t)(now - lastNote) >= DELETE_NOTE_MS;
  if (note) lastNote = now;
  bool changed = false;
  commit(s.job, [&] {
    pos = removed;
    changed = note;
  });
  return changed;
}

// Download or listing: notifications up to the phone's window. True: the status changed.
static bool sendSome(const Snapshot& s, Link& link) {
  const uint32_t limit = s.size - s.acked > WINDOW ? s.acked + WINDOW : s.size;
  size_t pkt = link.packet(s.conn);
  if (pkt > MAX_PACKET) pkt = MAX_PACKET;
  if (pkt <= DATA_HDR) return false;
  uint8_t* out = buf + BUF_LEN;
  uint32_t p = s.pos;
  for (int k = 0; k < PACKETS_PER_POLL && p < limit; k++) {
    if (p >= haveAt + have) {   // the next piece of the file
      if (fromBuf) return finish(s.job, ERR_CARD);
      const uint32_t want = s.size - p < CHUNK ? s.size - p : CHUNK;
      const size_t got = fread(buf, 1, want, file);
      if (!got) return finish(s.job, ERR_CARD);   // shorter than it was
      haveAt = p;
      have = (uint32_t)got;
    }
    uint32_t n = (uint32_t)(pkt - DATA_HDR);
    if (n > haveAt + have - p) n = haveAt + have - p;
    if (n > limit - p) n = limit - p;
    wr32(out, p);
    memcpy(out + DATA_HDR, buf + (p - haveAt), n);
    if (!link.send(s.conn, out, DATA_HDR + n)) break;
    p += n;
  }
  const bool done = p == s.size;
  bool changed = false;
  commit(s.job, [&] {
    pos = p;
    if (done) { st = DONE; changed = true; }
  });
  if (done) drop();
  return changed;
}

// Upload: what came in onto the card, then the file in place. True: the status changed.
static bool writeSome(const Snapshot& s, Link& link) {
  uint32_t w = s.pos;
  for (int k = 0; k < 2 && w < s.received; k++) {
    const uint32_t at = w % BUF_LEN;
    uint32_t n = s.received - w;
    if (n > BUF_LEN - at) n = BUF_LEN - at;
    if (n > CHUNK) n = CHUNK;
    if (fwrite(buf + at, 1, n, file) != n) return finish(s.job, ERR_CARD);
    w += n;
  }
  if (w == s.size) {
    const Error e = install(link);
    drop();
    bool changed = false;
    commit(s.job, [&] {
      pos = w;
      st = e ? FAILED : DONE;
      err = e;
      ring = nullptr;
      changed = true;
    });
    return changed;
  }
  bool changed = false;
  commit(s.job, [&] {
    pos = w;
    if (w - lastAck >= ACK_BYTES) { lastAck = w; changed = true; }
  });
  return changed;
}

bool poll(uint32_t now, Link& link) {
  Snapshot s;
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if ((st == SENDING || st == RECEIVING) && (int32_t)(now - lastRx) > (int32_t)STALL_MS) {
      job++;
      st = FAILED;
      err = ERR_STALLED;
      changed = true;
    }
    if (!active(st)) ring = nullptr;   // no more upload data from here on
    s.job = job;
    s.st = st;
    s.op = op;
    s.conn = conn_;
    s.size = size;
    s.from = from;
    s.pos = pos;
    s.acked = acked;
    s.received = received;
    memcpy(s.path, path, sizeof path);
  }
  if (current && current != s.job) {   // replaced or given up: let go of it
    drop();
    current = 0;
  }
  if (s.st == WORKING && current != s.job) changed |= start(s, now, link);
  else if (current == s.job && s.st == WORKING && s.op == OP_DELETE_ALL) changed |= deleteSome(s, now, link);
  else if (current == s.job && s.st == SENDING) changed |= sendSome(s, link);
  else if (current == s.job && s.st == RECEIVING) changed |= writeSome(s, link);
  if (buf) {   // not needed until the next request
    bool idle;
    {
      std::lock_guard<std::mutex> lock(mutex);
      idle = !active(st);
      if (idle) ring = nullptr;   // the host task never sees it again
    }
    if (idle) {
#ifdef ESP_PLATFORM
      heap_caps_free(buf);
#else
      free(buf);
#endif
      buf = nullptr;
    }
  }
  return changed;
}

}  // namespace files
