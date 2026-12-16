#include "storage.h"
#include "settings.h"
#include <SD_MMC.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>

namespace fs = std::filesystem;

static std::string readText(const char* path) {
  std::ifstream f(path, std::ios::binary);
  assert(f);
  return {std::istreambuf_iterator<char>(f), {}};
}

static void checkWriteFailure() {
  uint32_t no = 1;
  assert(storage::logOpen(no, "h\n"));
  assert(storage::logSync() && !storage::hadError());
  // Cap this process's files at the header length. A buffered write may only
  // report the lack of space once it reaches fflush.
  struct rlimit original;
  assert(getrlimit(RLIMIT_FSIZE, &original) == 0);
  struct rlimit limit = original;
  limit.rlim_cur = 2;
  auto handler = std::signal(SIGXFSZ, SIG_IGN);
  assert(setrlimit(RLIMIT_FSIZE, &limit) == 0);
  assert(!storage::logWrite("row\n") || !storage::logSync());
  assert(storage::hadError());
  assert(!storage::logClose() && !storage::logWrite("closed\n"));
  assert(!storage::saveConfig());
  assert(setrlimit(RLIMIT_FSIZE, &original) == 0);
  std::signal(SIGXFSZ, handler);
  assert(readText("incl/logs/00001.csv") == "h\n");
  assert(storage::logOpen(no, "new\n") && no == 2);
  assert(storage::logClose() && storage::hadError());
}

static void checkRecovery() {
  PersistState state;
  state.logNo = 7;
  assert(storage::saveState(state));
  state.logNo = 8;
  assert(storage::saveState(state));
  fs::create_directory("incl/logs");
  std::ofstream("incl/logs/00008.csv") << "first drive\n";
  std::ofstream("incl/logs/00009.csv") << "second drive\n";
  std::ofstream("incl/state_b.txt") << "seq=2\npartial";

  PersistState recovered;
  assert(storage::loadState(recovered) && recovered.logNo == 7);
  uint32_t next = recovered.logNo + 1;
  assert(storage::logOpen(next, "header\n"));
  assert(!storage::logOpen(next, "already open\n"));
  assert(storage::logWrite("third drive\n"));
  storage::logClose();
  assert(readText("incl/logs/00008.csv") == "first drive\n");
  assert(readText("incl/logs/00009.csv") == "second drive\n");
  assert(next == 10 && readText("incl/logs/00010.csv") == "header\nthird drive\n");
  recovered.logNo = next;
  assert(storage::saveState(recovered));
  assert(storage::loadState(state) && state.logNo == 10);

  next = UINT32_MAX;
  std::ofstream("incl/logs/4294967295.csv") << "last\n";
  assert(!storage::logOpen(next, "overflow\n"));
  assert(next == UINT32_MAX && !fs::exists("incl/logs/00000.csv"));
  assert(readText("incl/logs/4294967295.csv") == "last\n");
  fs::rename("incl/logs", "incl/archive");
  std::ofstream("incl/logs") << "blocked";
  next = 11;
  assert(!storage::logOpen(next, "header\n") && next == 11);
  assert(!storage::logWrite("no open log\n"));
}

static void checkSaveTiming() {
  static storage::StateSaver saver;
  static PersistState live;
  auto snapshot = [] { return live; };
  PersistState saved, disk;
  live.tripKm = 12;
  live.tripBKm = 42;
  live.fuelL = 3;
  assert(saver.poll(29999, saved, snapshot) && saved.tripKm == 0);
  assert(saver.poll(30000, saved, snapshot) && saved.tripKm == 12);
  live.tripKm = 0;
  saver.request();
  assert(saver.poll(30100, saved, [] {
    PersistState copy = live;
    live.tripBKm = live.fuelL = 0;
    saver.request();  // second reset after the first snapshot
    return copy;
  }));
  assert(storage::loadState(disk) && disk.tripKm == 0 && disk.tripBKm == 42);
  assert(saver.poll(30200, saved, snapshot));
  assert(storage::loadState(disk) && disk.tripBKm == 0 && disk.fuelL == 0);

  live.peakRollR = 7;
  assert(saver.poll(32199, saved, snapshot) && saved.peakRollR == 0);
  assert(saver.poll(32200, saved, snapshot) && saved.peakRollR == 7);
  live.peakRollR = 0;
  live.odoKm = 50;
  saver.request();
  fs::rename("incl", "offline");
  assert(!saver.poll(UINT32_MAX - 999, saved, snapshot) && saved.peakRollR == 7);
  fs::rename("offline", "incl");
  live.odoKm = 51;
  assert(saver.poll(999, saved, snapshot) && saved.odoKm == 0);
  assert(saver.poll(1000, saved, snapshot));
  assert(storage::loadState(disk) && disk.peakRollR == 0 && disk.odoKm == 51);
}

static void checkConfigRecovery() {
  // Input is still hand-editable. Ignore an interrupted staging write.
  std::ofstream("incl/config.txt") << "backlight=37\n";
  std::ofstream("incl/tdcfg.tmp") << "backlight=9";
  assert(storage::begin() && cfg.backlight == 37);
  // Power lost between renaming the previous file and installing the new one.
  fs::rename("incl/config.txt", "incl/tdcfg.old");
  cfg = Settings{};
  assert(storage::begin() && cfg.backlight == 37);
  assert(readText("incl/config.txt") == "backlight=37\n");
  // Failed staging must leave the original untouched.
  fs::remove("incl/tdcfg.tmp");
  fs::create_directory("incl/tdcfg.tmp");
  cfg.backlight = 71;
  assert(!storage::saveConfig());
  assert(readText("incl/config.txt") == "backlight=37\n");
  fs::remove("incl/tdcfg.tmp");
  assert(storage::saveConfig());
  assert(!fs::exists("incl/tdcfg.old"));
  // Power lost after installation. Prefer the committed file and retire the old one.
  std::ofstream("incl/tdcfg.old") << "backlight=37\n";
  cfg = Settings{};
  assert(storage::begin() && cfg.backlight == 71);
  assert(!fs::exists("incl/tdcfg.old"));
  // Deleting the file deliberately still restores defaults.
  fs::remove("incl/config.txt");
  cfg = Settings{};
  assert(storage::begin() && cfg.backlight == Settings{}.backlight);
  assert(fs::file_size("incl/config.txt") > 0);
}

static void checkSettingsRetry() {
  storage::SettingsSaver saver;
  float first[9] = {1,0,0, 0,1,0, 0,0,1};
  float second[9] = {0,1,0, -1,0,0, 0,0,1};
  float disk[9];
  const auto original = readText("incl/config.txt");
  assert(settings::update("backlight=32"));
  assert(saver.poll(0));
  assert(settings::update("backlight=33"));
  assert(saver.poll(500) && saver.poll(1499));
  assert(readText("incl/config.txt") == original);
  fs::rename("incl", "offline");
  saver.queueLevel(first);
  assert(!saver.poll(1500));
  fs::rename("offline", "incl");
  assert(saver.poll(3499));
  assert(readText("incl/config.txt") == original && !storage::loadLevel(disk));
  assert(saver.poll(3500));
  assert(readText("incl/config.txt").find("backlight = 33\n") != std::string::npos);
  assert(storage::loadLevel(disk) && disk[0] == 1);

  fs::rename("incl", "offline");
  assert(settings::update("backlight=34") && saver.poll(3600));
  saver.queueLevel(first);
  assert(!saver.poll(4600));
  assert(settings::update("backlight=35") && saver.poll(4700));
  saver.queueLevel(second);
  fs::rename("offline", "incl");
  assert(saver.poll(4800) && storage::loadLevel(disk) && disk[1] == 1);
  assert(saver.poll(5700));
  assert(readText("incl/config.txt").find("backlight = 35\n") != std::string::npos);
  assert(saver.poll(6800) && storage::loadLevel(disk) && disk[1] == 1);
}

int main() {
  const auto cwd = fs::current_path();
  const auto dir = fs::temp_directory_path() / ("traildash-sd-" + std::to_string(getpid()));
  if (!fs::create_directory(dir)) return 1;
  fs::current_path(dir);
  SD_MMC.present = false;
  assert(!storage::begin() && !storage::mounted());
  uint32_t no = 1;
  assert(!storage::saveConfig() && !storage::logOpen(no, "header\n"));
  assert(!fs::exists("incl") && !storage::hadError());
  SD_MMC.present = true;
  assert(storage::begin());
  checkWriteFailure();
  checkRecovery();
  checkSaveTiming();
  checkConfigRecovery();
  checkSettingsRetry();
  fs::current_path(cwd);
  fs::remove_all(dir);
  puts("storage tests passed");
}
