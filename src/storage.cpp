#include "storage.h"
#include "settings.h"
#include "config.h"
#include <Arduino.h>
#include <SD_MMC.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>

namespace storage {

#ifndef TRAILDASH_SD_MOUNT
#define TRAILDASH_SD_MOUNT "/sdcard"
#endif
#define SDDIR TRAILDASH_SD_MOUNT "/incl"

static bool ok = false;
bool mounted() { return ok; }
static std::atomic<bool> cardError{false};
bool hadError() { return cardError.load(); }

static bool checked(bool good) {
  if (!good) cardError.store(true);
  return good;
}

static uint32_t fnv(const char* p, size_t n) {
  uint32_t h = 2166136261u;
  while (n--) { h ^= (uint8_t)*p++; h *= 16777619u; }
  return h;
}

static bool readFile(const char* path, char* buf, size_t size) {
  FILE* f = fopen(path, "r");
  if (!f) return false;
  size_t n = fread(buf, 1, size - 1, f);
  // A config file larger than the input buffer may end in the middle of a value.
  if (n == size - 1 && fgetc(f) != EOF) {
    while (n && buf[n - 1] != '\n' && buf[n - 1] != '\r') --n;
    Serial.printf("[sd] %s truncated to complete lines\n", path);
  }
  const bool good = !ferror(f);
  if (fclose(f) != 0 || !good) return false;
  buf[n] = 0;
  return true;
}

static bool syncFile(FILE* f) {
  return fflush(f) == 0 && !ferror(f) && fsync(fileno(f)) == 0;
}

static bool writeFile(const char* path, const char* text) {
  FILE* f = fopen(path, "w");
  if (!f) return false;
  size_t n = strlen(text);
  bool good = fwrite(text, 1, n, f) == n && syncFile(f);
  return fclose(f) == 0 && good;
}

// ------------------------------------------------------------------ A/B records
struct Record {
  const char* name;
  uint32_t seq = 0;
  int slot = 1;   // slot of the newest valid copy (the next write goes to the other)
};
// "rlevel": the name from when there was also a built-in IMU ("level", now unused),
// so a level reference set for the remote IMU then still applies.
static Record recLevel{"rlevel"}, recState{"state"}, recLink{"link"};

static void slotPath(char* out, size_t n, const Record& r, int slot) {
  snprintf(out, n, SDDIR "/%s_%c.txt", r.name, slot ? 'b' : 'a');
}

// Valid copy: "seq=N" first line, "crc=XXXXXXXX" last line over everything before it.
static bool readSlot(const Record& r, int slot, char* buf, size_t size, uint32_t& seq) {
  char path[48];
  slotPath(path, sizeof path, r, slot);
  if (!readFile(path, buf, size)) return false;
  char* c = strstr(buf, "crc=");
  if (!c) return false;
  if ((uint32_t)strtoul(c + 4, nullptr, 16) != fnv(buf, c - buf)) return false;
  *c = 0;
  unsigned long s;
  if (sscanf(buf, "seq=%lu", &s) != 1) return false;
  seq = s;
  return true;
}

static bool loadRecord(Record& r, char* out, size_t size) {
  char tmp[512];
  uint32_t sa = 0, sb = 0;
  bool a = readSlot(r, 0, out, size, sa);
  bool b = readSlot(r, 1, tmp, sizeof tmp, sb);
  if (b && (!a || sb > sa)) {
    strncpy(out, tmp, size - 1);
    out[size - 1] = 0;
    r.seq = sb; r.slot = 1;
  } else if (a) {
    r.seq = sa; r.slot = 0;
  }
  return a || b;
}

static bool saveRecord(Record& r, const char* body) {
  char text[512];
  int n = snprintf(text, sizeof text, "seq=%lu\n%s", (unsigned long)(r.seq + 1), body);
  if (n < 0 || n > (int)sizeof text - 16) return false;
  snprintf(text + n, sizeof text - n, "crc=%08lx\n", (unsigned long)fnv(text, n));
  char path[48];
  slotPath(path, sizeof path, r, r.slot ^ 1);
  if (!writeFile(path, text)) return false;
  r.seq++;
  r.slot ^= 1;
  return true;
}

// ------------------------------------------------------------------ level / state
struct LevelCtx { float* m; int got; };

bool loadLevel(float m[9]) {
  if (!ok) return false;
  char buf[512];
  if (!loadRecord(recLevel, buf, sizeof buf)) return false;
  LevelCtx c{m, 0};
  settings::parseKv(buf, [](const char* k, const char* v, void* p) {
    auto* c = (LevelCtx*)p;
    if (strcmp(k, "mount")) return;
    c->got = sscanf(v, "%f %f %f %f %f %f %f %f %f", &c->m[0], &c->m[1], &c->m[2], &c->m[3], &c->m[4],
                    &c->m[5], &c->m[6], &c->m[7], &c->m[8]);
  }, &c);
  return c.got == 9;
}

bool saveLevel(const float m[9]) {
  if (!ok) return false;
  char body[200];
  snprintf(body, sizeof body, "mount=%.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n",
           m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8]);
  return checked(saveRecord(recLevel, body));
}

bool loadLink(char* out, size_t size) { return ok && loadRecord(recLink, out, size); }
bool saveLink(const char* body) { return ok && checked(saveRecord(recLink, body)); }

bool loadState(PersistState& s) {
  if (!ok) return false;
  char buf[512];
  if (!loadRecord(recState, buf, sizeof buf)) return false;
  settings::parseKv(buf, [](const char* k, const char* v, void* p) {
    auto* s = (PersistState*)p;
    double d = atof(v);
    float f = (float)d;
    if (!strcmp(k, "peak_roll_l")) s->peakRollL = f;
    else if (!strcmp(k, "peak_roll_r")) s->peakRollR = f;
    else if (!strcmp(k, "peak_pitch_up")) s->peakPitchUp = f;
    else if (!strcmp(k, "peak_pitch_dn")) s->peakPitchDn = f;
    else if (!strcmp(k, "max_kmh")) s->maxKmh = f;
    else if (!strcmp(k, "trip_km")) s->tripKm = d;   // trip A (key from before trip B)
    else if (!strcmp(k, "trip_b_km")) s->tripBKm = d;
    else if (!strcmp(k, "fuel_l")) s->fuelL = d;
    else if (!strcmp(k, "fuel_km")) s->fuelKm = d;
    else if (!strcmp(k, "odo_km")) s->odoKm = d;
    else if (!strcmp(k, "log_no")) s->logNo = strtoul(v, nullptr, 10);
    else if (!strcmp(k, "screen")) s->screen = (uint8_t)atoi(v);
  }, &s);
  return true;
}

bool saveState(const PersistState& s) {
  if (!ok) return false;
  char body[400];
  snprintf(body, sizeof body,
           "peak_roll_l=%.2f\npeak_roll_r=%.2f\npeak_pitch_up=%.2f\npeak_pitch_dn=%.2f\n"
           "max_kmh=%.1f\ntrip_km=%.3f\ntrip_b_km=%.3f\nfuel_l=%.3f\nfuel_km=%.3f\nodo_km=%.3f\nlog_no=%lu\nscreen=%u\n",
           s.peakRollL, s.peakRollR, s.peakPitchUp, s.peakPitchDn, s.maxKmh, s.tripKm, s.tripBKm, s.fuelL, s.fuelKm,
           s.odoKm,
           (unsigned long)s.logNo, (unsigned)s.screen);
  return checked(saveRecord(recState, body));
}

bool StateSaver::poll(uint32_t now, PersistState& saved, PersistState (*snapshot)()) {
  const uint32_t elapsed = now - lastAttempt;
  if (failed && elapsed < 2000) return true;
  // Take requests before sampling so a reset during the write stays pending.
  const bool requested = pending.exchange(false);
  const PersistState cur = snapshot();
  if (!requested && !failed) {
    const bool quick = cur.peakRollL != saved.peakRollL || cur.peakRollR != saved.peakRollR ||
                       cur.peakPitchUp != saved.peakPitchUp || cur.peakPitchDn != saved.peakPitchDn ||
                       cur.screen != saved.screen;
    const bool trip = cur.maxKmh != saved.maxKmh || cur.tripKm != saved.tripKm || cur.tripBKm != saved.tripBKm ||
                      cur.fuelL != saved.fuelL || cur.fuelKm != saved.fuelKm || cur.odoKm != saved.odoKm;
    if (!(quick && elapsed >= 2000) && !(trip && elapsed >= STATE_SAVE_S * 1000)) return true;
  }
  lastAttempt = now;
  failed = !saveState(cur);
  if (!failed) saved = cur;
  return !failed;
}

// ------------------------------------------------------------------ drive log
static FILE* logF = nullptr;
static char logPath[48];

bool inUse(const char* path) {   // FAT ignores case
  if (!logF) return false;
  const size_t n = strlen(path);
  return strncasecmp(path, logPath, n) == 0 && (logPath[n] == 0 || logPath[n] == '/');
}

uint64_t freeBytes() { return ok ? SD_MMC.totalBytes() - SD_MMC.usedBytes() : 0; }

bool logOpen(uint32_t& no, const char* header) {
  if (!ok || logF) return false;
  mkdir(SDDIR "/logs", 0777);
  char path[48];
  // The recovered state can be older than the files already on the card.
  for (uint32_t candidate = no; candidate != 0; ++candidate) {
    snprintf(path, sizeof path, SDDIR "/logs/%05lu.csv", (unsigned long)candidate);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) {
      if (errno == EEXIST) continue;
      Serial.printf("[sd] can't create %s (errno %d)\n", path, errno);
      return checked(false);
    }
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); return checked(false); }
    if (fputs(header, f) < 0 || !syncFile(f)) {
      fclose(f);
      return checked(false);
    }
    logF = f;
    snprintf(logPath, sizeof logPath, "%s", path);
    no = candidate;
    Serial.printf("[sd] drive log %s\n", path);
    return true;
  }
  return checked(false);
}

bool logWrite(const char* line) { return logF && checked(fputs(line, logF) >= 0 && !ferror(logF)); }

bool logSync() {
  return !logF || checked(syncFile(logF));
}

bool logClose() {
  if (!logF) return true;
  bool good = syncFile(logF);
  good = fclose(logF) == 0 && good;
  logF = nullptr;
  return checked(good);
}

bool appendText(const char* name, const char* text, size_t len, size_t maxBytes) {
  if (!ok) return false;
  char path[48], old[56];
  snprintf(path, sizeof path, SDDIR "/%s", name);
  struct stat st;
  if (stat(path, &st) == 0 && (size_t)st.st_size > maxBytes) {
    snprintf(old, sizeof old, "%s.old", path);
    remove(old);
    rename(path, old);
  }
  FILE* f = fopen(path, "a");
  if (!f) return checked(false);
  bool good = fwrite(text, 1, len, f) == len && syncFile(f);
  return checked(fclose(f) == 0 && good);
}

static void listDir(const char* path, const char* prefix) {
  DIR* d = opendir(path);
  if (!d) return;
  while (struct dirent* e = readdir(d)) {
    char full[80];
    snprintf(full, sizeof full, "%s/%s", path, e->d_name);
    struct stat st;
    if (stat(full, &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      char pre[40];
      snprintf(pre, sizeof pre, "%s%s/", prefix, e->d_name);
      listDir(full, pre);
    } else {
      Serial.printf("  %s%-16s %8lu\n", prefix, e->d_name, (unsigned long)st.st_size);
    }
  }
  closedir(d);
}

void listFiles() {
  if (!ok) { Serial.println("[sd] no card"); return; }
  Serial.println("[sd] /incl:");
  listDir(SDDIR, "");
}

void printFile(const char* name, size_t tail) {
  if (!ok) { Serial.println("[sd] no card"); return; }
  char path[64];
  snprintf(path, sizeof path, SDDIR "/%s", name);
  FILE* f = fopen(path, "r");
  if (!f) { Serial.printf("[sd] no %s\n", path); return; }
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  long from = size > (long)tail ? size - (long)tail : 0;
  fseek(f, from, SEEK_SET);
  Serial.printf("----- %s (%ld bytes, from %ld) -----\n", path, size, from);
  char buf[256];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) Serial.write((const uint8_t*)buf, n);
  fclose(f);
  Serial.println("\n----- end -----");
}

// ------------------------------------------------------------------ mount + config
static constexpr char configPath[] = SDDIR "/config.txt";
static constexpr char stagedPath[] = SDDIR "/tdcfg.tmp";
static constexpr char previousPath[] = SDDIR "/tdcfg.old";
static constexpr size_t configSize = 3072;

// FAT rename cannot replace an existing file. Keep the last committed file
// accessible until the fully synced replacement has its final name.
static bool configExists(const char* path, bool& present) {
  struct stat st;
  present = stat(path, &st) == 0;
  return present ? S_ISREG(st.st_mode) : errno == ENOENT;
}

static bool replaceConfig(char* buf) {
  size_t n = settings::format(buf, configSize);
  if (!n || n >= configSize || !writeFile(stagedPath, buf)) return false;
  bool current, previous;
  if (!configExists(configPath, current) || !configExists(previousPath, previous)) return false;
  if (current) {
    if (previous && unlink(previousPath) != 0) return false;
    if (rename(configPath, previousPath) != 0) return false;
  }
  if (rename(stagedPath, configPath) != 0) {
    if (current) rename(previousPath, configPath);  // boot also retries recovery
    return false;
  }
  if (current || previous) unlink(previousPath);
  return true;
}

static bool loadConfig(char* buf) {
  bool current;
  if (!configExists(configPath, current)) return false;
  // Ignore any staging file. A power cut may have left it half written.
  const char* path = configPath;
  if (!current) {
    bool previous;
    if (!configExists(previousPath, previous)) return false;
    if (!previous) return replaceConfig(buf);
    if (rename(previousPath, configPath) != 0) path = previousPath;
  }
  if (!readFile(path, buf, configSize)) return false;
  settings::apply(buf, [](const char* k) { Serial.printf("[sd] config.txt: invalid or unknown setting \"%s\"\n", k); });
  if (current) unlink(previousPath);
  return true;
}

bool begin() {
  // D3 must be high for SD (not SPI) mode; board::begin() already set EXIO4 high.
  SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0);
  if (!SD_MMC.begin(TRAILDASH_SD_MOUNT, true, false, SDMMC_FREQ_DEFAULT, 3)) {
    Serial.println("[sd] no card (or not FAT32)");
    return false;
  }
  ok = true;
  Serial.printf("[sd] card %llu MB\n", SD_MMC.cardSize() >> 20);
  mkdir(SDDIR, 0777);

  char* buf = (char*)heap_caps_malloc(configSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  Serial.printf("[sd] config.txt %s\n", checked(buf && loadConfig(buf)) ? "ready" : "load or creation FAILED");
  heap_caps_free(buf);
  return true;
}

bool saveConfig() {
  if (!ok) return false;
  char* buf = (char*)heap_caps_malloc(configSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) return checked(false);
  bool good = replaceConfig(buf);
  heap_caps_free(buf);
  return checked(good);
}

// ------------------------------------------------------------------ firmware update
static const char* const updateImage = SDDIR "/update.bin";
static const char* const updateMarker = SDDIR "/update.txt";
static int updateFd = -1;

bool stageUpdate(const uint8_t* image, size_t size, const uint8_t sha[32]) {
  if (!ok) return false;
  unlink(updateMarker);   // whatever was staged before is void from here on
  int fd = open(updateImage, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) return checked(false);
  bool good = true;
  for (size_t off = 0; good && off < size;) {
    const size_t n = size - off < 16384 ? size - off : 16384;
    good = write(fd, image + off, n) == (ssize_t)n;
    off += n;
  }
  good = good && fsync(fd) == 0;
  good = close(fd) == 0 && good;
  char text[112];
  int n = snprintf(text, sizeof text, "size=%lu\nsha256=", (unsigned long)size);
  for (int i = 0; i < 32; i++) n += snprintf(text + n, sizeof text - n, "%02x", sha[i]);
  snprintf(text + n, sizeof text - n, "\n");
  good = good && writeFile(updateMarker, text);
  if (!good) { unlink(updateMarker); unlink(updateImage); }
  return checked(good);
}

bool updateStaged() {
  struct stat info;
  return ok && stat(updateMarker, &info) == 0;
}

bool openUpdate(size_t& size, uint8_t sha[32]) {
  struct stat info;
  if (!updateStaged()) return false;
  char text[112];
  const bool readable = readFile(updateMarker, text, sizeof text);
  if (unlink(updateMarker) != 0 || !readable) return false;   // still there: it would be tried at every start
  unsigned long n = 0;
  const char* hex = strstr(text, "sha256=");
  if (sscanf(text, "size=%lu", &n) != 1 || !hex) return false;
  hex += 7;
  for (int i = 0; i < 32; i++) {
    unsigned b;
    if (sscanf(hex + 2 * i, "%2x", &b) != 1) return false;
    sha[i] = (uint8_t)b;
  }
  if (stat(updateImage, &info) != 0 || (unsigned long)info.st_size != n) return false;
  updateFd = open(updateImage, O_RDONLY);
  size = n;
  return updateFd >= 0;
}

int readUpdate(uint8_t* buf, size_t n) { return updateFd < 0 ? -1 : (int)read(updateFd, buf, n); }

void closeUpdate() {
  if (updateFd >= 0) close(updateFd);
  updateFd = -1;
  unlink(updateImage);
}

void SettingsSaver::queueLevel(const float m[9]) {
  memcpy(level, m, sizeof level);
  levelWrite = Write::Pending;
}

bool SettingsSaver::poll(uint32_t now) {
  bool good = true;
  // Wait until the brightness slider has been still for a second.
  uint32_t rev = settings::revision();
  if (rev != revision) {
    revision = rev;
    configSince = now;
    configWrite = Write::Pending;
  }
  if (configWrite != Write::Idle && now - configSince >= (configWrite == Write::Retry ? 2000u : 1000u)) {
    configSince = now;
    good = saveConfig();
    configWrite = good ? Write::Idle : Write::Retry;
    Serial.println(good ? "[sd] config.txt saved" : "[sd] config save FAILED");
  }
  if (levelWrite == Write::Pending || (levelWrite == Write::Retry && now - levelAttempt >= 2000)) {
    levelAttempt = now;
    bool saved = saveLevel(level);
    levelWrite = saved ? Write::Idle : Write::Retry;
    Serial.println(saved ? "[sd] level reference saved" : "[sd] level save FAILED");
    if (!saved) good = false;
  }
  return good;
}

}  // namespace storage
