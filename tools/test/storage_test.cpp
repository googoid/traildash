#include "storage.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;

static std::string readText(const char* path) {
  std::ifstream f(path, std::ios::binary);
  assert(f);
  return {std::istreambuf_iterator<char>(f), {}};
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

int main() {
  const auto cwd = fs::current_path();
  const auto dir = fs::temp_directory_path() / ("traildash-sd-" + std::to_string(getpid()));
  if (!fs::create_directory(dir)) return 1;
  fs::current_path(dir);
  assert(storage::begin());
  checkRecovery();
  fs::current_path(cwd);
  fs::remove_all(dir);
  puts("storage tests passed");
}
