// The Bluetooth link's UUIDs and numbers are written twice: in the firmware's headers and in
// the app's Swift sources. This compares them, so a change on one side can't go unnoticed.
// The firmware's values come from its headers; the app's are read out of its source text.
// Run from the repository root (tools/test/run.sh does).
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include "ble.h"
#include "files.h"
#include "ota.h"
#include "pairing.h"
#include "settings.h"

static int failures = 0;

static std::string read(const char* path) {
  std::ifstream f(path);
  if (!f) { fprintf(stderr, "protocol test: can't read %s (run it from the repository root)\n", path); exit(1); }
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}

static void fail(const char* file, const std::string& what) {
  fprintf(stderr, "protocol mismatch, %s: %s\n", file, what.c_str());
  failures++;
}

// `static let <name> = CBUUID(string: "<uuid>")`
static void uuid(const std::string& swift, const char* name, const char* want) {
  const std::regex re(std::string("static let ") + name + R"re( = CBUUID\(string: "([0-9A-Fa-f-]+)"\))re");
  std::smatch m;
  if (!std::regex_search(swift, m, re)) return fail("NavProtocol.swift", std::string("no UUID named ") + name);
  if (m[1] != want) fail("NavProtocol.swift", std::string(name) + " is " + m[1].str() + ", the firmware has " + want);
}

// `<name>: UInt8 = <n>` or `<name> = <n>` (a constant in a `static let`, or an enum case).
static void number(const char* file, const std::string& swift, const char* name, long want) {
  const std::regex re(std::string(R"re(\b)re") + name + R"re((?:: \w+)? = (0x[0-9A-Fa-f]+|\d+))re");
  std::smatch m;
  if (!std::regex_search(swift, m, re)) return fail(file, std::string("no number named ") + name);
  const long got = strtol(m[1].str().c_str(), nullptr, 0);
  if (got != want) fail(file, std::string(name) + " is " + std::to_string(got) + ", the firmware has " + std::to_string(want));
}

// The text between `start` and the next line that is only "    }" or "}".
static std::string block(const char* file, const std::string& swift, const char* start) {
  const size_t a = swift.find(start);
  if (a == std::string::npos) { fail(file, std::string("no ") + start); return ""; }
  const std::regex end(R"re(\n\s*\}\n)re");
  std::smatch m;
  const std::string rest = swift.substr(a);
  return std::regex_search(rest, m, end) ? rest.substr(0, m.position(0)) : rest;
}

int main() {
  // ---- UUIDs and the GPS packet
  const std::string nav = read("ios/TrailDashLink/NavProtocol.swift");
  uuid(nav, "service", NAV_SERVICE_UUID);
  uuid(nav, "characteristic", NAV_CHAR_UUID);
  uuid(nav, "config", CFG_CHAR_UUID);
  uuid(nav, "control", CTRL_CHAR_UUID);
  uuid(nav, "air", AIR_CAL_CHAR_UUID);
  uuid(nav, "pairing", PAIR_CHAR_UUID);
  uuid(nav, "odometer", ODO_CHAR_UUID);
  uuid(nav, "ota", OTA_CHAR_UUID);
  uuid(nav, "otaData", OTA_DATA_CHAR_UUID);
  uuid(nav, "files", FILES_CHAR_UUID);
  uuid(nav, "filesData", FILES_DATA_CHAR_UUID);
  number("NavProtocol.swift", nav, "flagSpeed", NAV_FLAG_SPEED);
  number("NavProtocol.swift", nav, "flagCourse", NAV_FLAG_COURSE);

  // ---- settings and actions
  const std::string cfgSwift = read("ios/TrailDashLink/DeviceConfig.swift");
  const std::string commands = block("DeviceConfig.swift", cfgSwift, "enum DeviceCommand");
  number("DeviceConfig.swift", commands, "setLevel", CMD_SET_LEVEL);
  number("DeviceConfig.swift", commands, "resetPeaks", CMD_RESET_PEAKS);
  number("DeviceConfig.swift", commands, "resetTrip", CMD_RESET_TRIP);
  number("DeviceConfig.swift", commands, "resetTripB", CMD_RESET_TRIP_B);
  // Every way a Set Level can end that the app has to tell the user about is one it knows.
  for (const auto s : {tilt::LevelState::Applied, tilt::LevelState::Interrupted, tilt::LevelState::TimedOut,
                       tilt::LevelState::Moving, tilt::LevelState::BadAxis}) {
    const std::string name = std::string("\"") + levelResultName(s) + "\"";
    if (cfgSwift.find(name) == std::string::npos) fail("DeviceConfig.swift", "level_result " + name + " is unknown to the app");
  }
  // The settings the app names (DeviceConfig.Key, after its "settings" comment) are the ones
  // the firmware shows the phone, no more and no fewer.
  {
    const std::string keys = block("DeviceConfig.swift", cfgSwift, "// settings (config.txt names)");
    std::set<std::string> app, device;
    const std::regex quoted(R"re(= "([a-z_]+)")re");   // the names given, not what a comment quotes
    for (std::sregex_iterator i(keys.begin(), keys.end(), quoted), e; i != e; ++i) app.insert((*i)[1]);
    bool phone;
    for (size_t i = 0; const char* k = settings::key(i, &phone); i++)
      if (phone) device.insert(k);
    if (device.empty()) fail("settings.cpp", "no phone settings");
    for (const auto& k : app)
      if (!device.count(k)) fail("DeviceConfig.swift", "the app names the setting " + k + ", which the firmware doesn't show the phone");
    for (const auto& k : device)
      if (!app.count(k)) fail("DeviceConfig.swift", "the firmware shows the phone " + k + ", which DeviceConfig.Key doesn't name");
  }

  // ---- pairing
  const std::string pair = read("ios/TrailDashLink/Pairing.swift");
  const char* pf = "Pairing.swift";
  number(pf, pair, "version", pairing::VERSION);
  number(pf, pair, "nonceLength", pairing::NONCE_LEN);
  number(pf, pair, "keyLength", pairing::KEY_LEN);
  number(pf, pair, "flagPaired", pairing::FLAG_PAIRED);
  number(pf, pair, "flagWindow", pairing::FLAG_WINDOW);
  number(pf, pair, "flagAuthorized", pairing::FLAG_AUTHORIZED);
  number(pf, pair, "flagIMU", pairing::FLAG_IMU);
  number(pf, pair, "flagAir", pairing::FLAG_AIR);
  number(pf, pair, "opEnroll", pairing::OP_ENROLL);
  number(pf, pair, "opProve", pairing::OP_PROVE);

  // ---- firmware update
  const std::string fw = read("ios/TrailDashLink/FirmwareUpdate.swift");
  const char* ff = "FirmwareUpdate.swift";
  const std::string status = block(ff, fw, "struct OtaStatus");
  number(ff, status, "version", ota::VERSION);
  number(ff, status, "length", ota::STATUS_LEN);
  const std::string states = block(ff, fw, "enum State: UInt8");
  const std::map<const char*, long> wantStates = {{"idle", ota::IDLE}, {"receiving", ota::RECEIVING},
      {"verifying", ota::VERIFYING}, {"saving", ota::SAVING}, {"staged", ota::STAGED}, {"failed", ota::FAILED}};
  for (const auto& [name, value] : wantStates) number(ff, states, name, value);
  const std::string errors = block(ff, fw, "enum Failure: UInt8");
  const std::map<const char*, long> wantErrors = {{"notPaired", ota::ERR_NOT_PAIRED}, {"noCard", ota::ERR_NO_CARD},
      {"size", ota::ERR_SIZE}, {"memory", ota::ERR_MEMORY}, {"moving", ota::ERR_MOVING}, {"stalled", ota::ERR_STALLED},
      {"checksum", ota::ERR_CHECKSUM}, {"image", ota::ERR_IMAGE}, {"card", ota::ERR_CARD},
      {"aborted", ota::ERR_ABORTED}, {"link", ota::ERR_LINK}};
  for (const auto& [name, value] : wantErrors) number(ff, errors, name, value);
  const std::string proto = block(ff, fw, "enum OtaProtocol");
  number(ff, proto, "dataHeader", ota::DATA_HDR);
  number(ff, proto, "opBegin", ota::OP_BEGIN);
  number(ff, proto, "opFinish", ota::OP_FINISH);
  number(ff, proto, "opAbort", ota::OP_ABORT);

  // ---- SD card files
  const std::string ft = read("ios/TrailDashLink/FileTransfer.swift");
  const char* tf = "FileTransfer.swift";
  const std::string fproto = block(tf, ft, "enum FileProtocol");
  const std::map<const char*, long> wantOps = {{"opList", files::OP_LIST}, {"opRead", files::OP_READ},
      {"opWrite", files::OP_WRITE}, {"opMkdir", files::OP_MKDIR}, {"opDelete", files::OP_DELETE}, {"opDeleteAll", files::OP_DELETE_ALL},
      {"opAck", files::OP_ACK}, {"opAbort", files::OP_ABORT}, {"dataHeader", (long)files::DATA_HDR},
      {"maxPath", (long)files::MAX_PATH}, {"window", files::WINDOW}, {"ackBytes", files::ACK_BYTES}};
  for (const auto& [name, value] : wantOps) number(tf, fproto, name, value);
  const std::string fstatus = block(tf, ft, "struct FileStatus");
  number(tf, fstatus, "version", files::VERSION);
  number(tf, fstatus, "length", files::STATUS_LEN);
  number(tf, fstatus, "flagResend", files::FLAG_RESEND);
  number(tf, fstatus, "flagTruncated", files::FLAG_TRUNCATED);
  const std::string fstates = block(tf, ft.substr(ft.find("struct FileStatus")), "enum State: UInt8");
  const std::map<const char*, long> wantFileStates = {{"idle", files::IDLE}, {"working", files::WORKING},
      {"sending", files::SENDING}, {"receiving", files::RECEIVING}, {"done", files::DONE}, {"failed", files::FAILED}};
  for (const auto& [name, value] : wantFileStates) number(tf, fstates, name, value);
  const std::string ferrors = block(tf, ft, "enum Failure: UInt8");
  const std::map<const char*, long> wantFileErrors = {{"request", files::ERR_REQUEST}, {"notPaired", files::ERR_NOT_PAIRED},
      {"noCard", files::ERR_NO_CARD}, {"notFound", files::ERR_NOT_FOUND}, {"isFolder", files::ERR_IS_DIR},
      {"notFolder", files::ERR_NOT_DIR}, {"inUse", files::ERR_IN_USE}, {"notEmpty", files::ERR_NOT_EMPTY},
      {"exists", files::ERR_EXISTS}, {"full", files::ERR_FULL}, {"card", files::ERR_CARD},
      {"memory", files::ERR_MEMORY}, {"stalled", files::ERR_STALLED}, {"link", files::ERR_LINK}};
  for (const auto& [name, value] : wantFileErrors) number(tf, ferrors, name, value);

  if (failures) return 1;
  puts("protocol (firmware and app agree) tests passed");
}
