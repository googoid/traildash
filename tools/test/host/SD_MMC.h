#pragma once

// The test uses real files in a private temporary directory.
constexpr int SDMMC_FREQ_DEFAULT = 0;
struct TestCard {
  void setPins(int, int, int) {}
  bool begin(const char*, bool, bool, int, int) { return true; }
  unsigned long long cardSize() { return 0; }
  unsigned long long usedBytes() { return 0; }
};
inline TestCard SD_MMC;
