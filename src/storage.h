// microSD card (1-bit SDMMC: CLK GPIO2, CMD GPIO1, D0 GPIO42, D3 on EXIO4).
//
//  /incl/config.txt          settings, edited by hand (written with defaults if missing)
//  /incl/tdcfg.tmp|old       reserved for staging and recovering settings changes
//  /incl/rlevel_a|b.txt      level reference (mount orientation of the remote IMU)
//  /incl/state_a|b.txt       peaks, max speed, trips A + B, fuel, odometer, log counter
//  /incl/link_a|b.txt        BLE pairing: the phone's key, the sensors' addresses (pairing.h)
//  /incl/logs/NNNNN.csv      drive log, one file per power-up
//  /incl/obd.txt             OBD diagnostics (CAN bus state, engine ECU, supported PIDs)
//  /incl/probe.txt           raw Toyota mode-21 replies while probing (config.txt: obd_probe)
//  /incl/ecoflow.txt         EcoFlow Delta 2 diagnostics (advertisement, services, first frames)
//  /incl/update.bin|txt      firmware update waiting to be installed at the next start-up (ota.h)
//  /.tdupload.tmp            a file coming in from the phone app, until all of it is there (files.h)
//
// Unlike the internal flash, the SD card can be written while the display runs.
// Records are written alternately to two files with a sequence number and a
// checksum, so a power cut in the middle of a write keeps the previous version.
#pragma once
#include <atomic>
#include <stdint.h>
#include <stddef.h>

struct PersistState {
  float peakRollL = 0, peakRollR = 0, peakPitchUp = 0, peakPitchDn = 0;
  float maxKmh = 0;
  double tripKm = 0, tripBKm = 0;   // trips A and B (OBD distance)
  double fuelL = 0, fuelKm = 0;     // fuel used and distance driven while it was measured (OBD), since trip B reset
  double odoKm = 0;                 // total distance, never reset (TrailDash's own odometer; the app can correct it)
  uint32_t logNo = 0;   // number of the last drive log file
  uint8_t screen = 0;   // shown screen, restored at power-up
};

namespace storage {
// Mount the card and load config.txt into cfg. Call after board::displayBegin()
// (the panel's init SPI shares pins with the card) and before ui::begin().
bool begin();
bool mounted();
bool hadError();   // config load or SD write failed since boot

bool loadLevel(float m[9]);
bool saveLevel(const float m[9]);
bool loadState(PersistState& s);
bool saveState(const PersistState& s);
// BLE pairing, as text (pairing::format / parse)
bool loadLink(char* out, size_t size);
bool saveLink(const char* body);

// Sensor task requests a save. Only the SD task polls and writes the card.
class StateSaver {
 public:
  void request() { pending.store(true); }
  bool poll(uint32_t now, PersistState& saved, PersistState (*snapshot)());
 private:
  std::atomic<bool> pending{false};
  bool failed = false;
  uint32_t lastAttempt = 0;
};

// Start at the requested number and return the number actually created on success.
bool logOpen(uint32_t& no, const char* header);
bool logWrite(const char* line);   // buffered
bool logSync();                    // push buffered rows to the card (call every few seconds)
bool logClose();

// The drive log is being written to this file, or to one in this folder (full path, e.g.
// "/sdcard/incl/logs/00012.csv" or "/sdcard/incl").
bool inUse(const char* path);
// Room left on the card (0 without one).
uint64_t freeBytes();

// Rewrite config.txt from cfg (settings changed in the phone app).
bool saveConfig();

// Owned by the SD task after boot. New settings or a new calibration supersede
// any older version that is still waiting for the card.
class SettingsSaver {
 public:
  void queueLevel(const float m[9]);
  bool poll(uint32_t now);
 private:
  enum class Write { Idle, Pending, Retry };
  float level[9]{};
  Write levelWrite = Write::Idle, configWrite = Write::Idle;
  uint32_t levelAttempt = 0;
  uint32_t revision = 0, configSince = 0;
};

// Append text to /incl/<name> (rotated to <name>.old above maxBytes).
bool appendText(const char* name, const char* text, size_t len, size_t maxBytes = 512 * 1024);

// Firmware update (ota.h). update.txt ("size=N", "sha256=<hex>") is written after the image
// and says it is complete.
bool stageUpdate(const uint8_t* image, size_t size, const uint8_t sha[32]);
// Start-up: take the staged image, if any. The marker is removed first, so an image is
// never tried twice. Then read it front to back and close it (which deletes it).
bool updateStaged();   // cheap: asked at every start-up
bool openUpdate(size_t& size, uint8_t sha[32]);
int readUpdate(uint8_t* buf, size_t n);   // bytes read, 0 at the end, < 0 on error
void closeUpdate();

// Serial access (laptop, no card reader): list the files, print the last `tail` bytes of one.
void listFiles();
void printFile(const char* name, size_t tail);
}  // namespace storage
