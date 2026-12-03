// Pure, testable SlimeVR receiver identification, DFU target disambiguation, SoftDevice layout
// validation, and post-flash Doorman verification helpers.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "common/doorman_boards.hpp"

namespace lh::slimevr_flash {

inline std::string Upper(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  return s;
}

inline std::string Trim(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  size_t z = s.size();
  while (z > a && std::isspace(static_cast<unsigned char>(s[z - 1]))) --z;
  return s.substr(a, z - a);
}

inline std::string NormalizeSerial(const std::string& s) {
  std::string u = Upper(Trim(s));
  if (u.rfind("OHDG-", 0) == 0) u = u.substr(5);
  return u;
}

// Matches two nRF52 USB serial strings (exact match, or swapped 32-bit FICR DEVICEID halves).
inline bool SerialMatches(const std::string& gotRaw, const std::string& wantRaw) {
  const std::string got = NormalizeSerial(gotRaw);
  const std::string want = NormalizeSerial(wantRaw);
  if (got.empty() || want.empty()) return false;
  if (got == want) return true;
  if (got.size() == 16 && want.size() == 16 && got == want.substr(8, 8) + want.substr(0, 8)) return true;
  return false;
}

// Parses SlimeVR CDC `info` output line-by-line. Only sets *complete = true once BOTH "Board:"
// and "Target:" lines have received a terminating '\n' so segmented USB packets never truncate values.
inline void ParseSlimeVrInfo(const std::string& text, std::string* board, std::string* target, bool* complete) {
  bool gotBoard = false, gotTarget = false;
  std::string b, t;
  size_t start = 0;
  while (start < text.size()) {
    const size_t nl = text.find('\n', start);
    if (nl == std::string::npos) break;  // incomplete trailing line: wait for more bytes
    std::string line = text.substr(start, nl - start);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    start = nl + 1;
    auto take = [&](const char* key, std::string* dst, bool* flag) {
      const size_t klen = std::strlen(key);
      if (line.size() >= klen && line.compare(0, klen, key) == 0) {
        *dst = Trim(line.substr(klen));
        *flag = !dst->empty();
      }
    };
    take("Board:", &b, &gotBoard);
    take("Target:", &t, &gotTarget);
  }
  if (board) *board = gotBoard && gotTarget ? b : "";
  if (target) *target = gotBoard && gotTarget ? t : "";
  if (complete) *complete = gotBoard && gotTarget;
}

// Strict UF2 SoftDevice layout validation: requires INFO_UF2.TXT to report SoftDevice status and
// requires an exact (boardId, softDevice) firmware variant to exist (no silent fallback).
inline bool ValidateUf2Layout(int boardId, const std::string& description,
                              const lh::doorman_boards::Board** outBoard, std::string* error) {
  // "S140 6.1.1", or "S140 version 6.1.1" (Seeed's XIAO bootloader): the same SoftDevice
  std::string sd = Upper(Trim(description));
  for (size_t k; (k = sd.find("VERSION ")) != std::string::npos;) sd.erase(k, 8);
  const bool softDevice = sd != "NOT FOUND" && sd != "NONE";
  if (sd.empty()) {
    if (error) *error = "couldn't determine SoftDevice layout from INFO_UF2.TXT; refusing to flash";
    return false;
  }
  const auto* exact = lh::doorman_boards::FindExact(boardId, softDevice);
  if (!exact) {
    if (error) {
      *error = softDevice ? "this board has no packaged SoftDevice firmware variant; refusing to flash"
                          : "this board has no packaged non-SoftDevice firmware variant; refusing to flash";
    }
    return false;
  }
  // S140 image metadata (word at 0x3008): 6.1.1 ends at 0x26000;
  // 7.2.0 and 7.3.0 end at 0x27000. The UF2 stub must start there.
  if (softDevice) {
    const bool supported = std::strcmp(exact->soc, "nrf52833") == 0
                               ? (sd == "S140 7.2.0" || sd == "S140 7.3.0")
                               : sd == "S140 6.1.1";
    if (!supported) {
      if (error) *error = "no verified install layout for " + sd + " on " + exact->display;
      return false;
    }
  }
  if (outBoard) *outBoard = exact;
  return true;
}

enum class PickStatus { Wait, Matched, Error };

struct Uf2Candidate {
  std::string mountKey;   // unique mount path / drive root
  std::string usbSerial;  // optional USB device serial (uppercase hex)
  bool is52833 = false;
  bool is52840 = false;
};

// Selects the newly appeared UF2 bootloader drive matching the chosen SlimeVR receiver.
// Refuses to guess if multiple bootloaders appear without a unique serial match, or if SoC mismatches.
inline PickStatus SelectNewUf2Drive(const std::vector<Uf2Candidate>& before, const std::vector<Uf2Candidate>& now,
                                    const std::string& expectedSerial, const std::string& expectedSoc,
                                    size_t* chosenIdx, std::string* error) {
  std::vector<size_t> added;
  for (size_t i = 0; i < now.size(); ++i) {
    const bool existed = std::any_of(before.begin(), before.end(),
                                     [&](const Uf2Candidate& b) { return b.mountKey == now[i].mountKey; });
    if (!existed) added.push_back(i);
  }
  if (added.empty()) return PickStatus::Wait;

  std::vector<size_t> matches;
  for (size_t idx : added) {
    if (SerialMatches(now[idx].usbSerial, expectedSerial)) matches.push_back(idx);
  }
  if (matches.empty()) return PickStatus::Wait;

  if (matches.size() > 1) {
    if (error) *error = "multiple UF2 bootloaders appeared at once; disconnect other dongles and try again";
    return PickStatus::Error;
  }
  const size_t idx = matches.front();
  if ((expectedSoc == "nrf52833" && now[idx].is52840) || (expectedSoc == "nrf52840" && now[idx].is52833)) {
    if (error) *error = "UF2 bootloader SoC does not match the selected receiver PCB; refusing to flash";
    return PickStatus::Error;
  }
  if (chosenIdx) *chosenIdx = idx;
  return PickStatus::Matched;
}

struct SerialCandidate {
  std::string port;
  std::string usbSerial;
  std::string location;
};

inline bool MatchesNordicBootloader(const SerialCandidate& port, const std::string& expectedSerial,
                                    const std::string& location) {
  const bool samePort = !location.empty() && location == port.location;
  if (!location.empty() && !port.location.empty() && !samePort) return false;
  if (SerialMatches(port.usbSerial, expectedSerial)) return true;
  // Nordic DFU commonly exposes a 12-digit DEVICEADDR instead of the CDC's 16-digit DEVICEID.
  return samePort && (expectedSerial.empty() || port.usbSerial.empty() ||
                      NormalizeSerial(expectedSerial).size() != NormalizeSerial(port.usbSerial).size());
}

// Selects the newly appeared Nordic DFU serial port matching the chosen SlimeVR receiver.
inline PickStatus SelectNewNordicDfuPort(const std::vector<SerialCandidate>& before,
                                         const std::vector<SerialCandidate>& now,
                                         const std::string& expectedSerial, const std::string& location, size_t* chosenIdx, std::string* error) {
  std::vector<size_t> added;
  for (size_t i = 0; i < now.size(); ++i) {
    const bool existed = std::any_of(before.begin(), before.end(),
                                     [&](const SerialCandidate& b) { return b.port == now[i].port; });
    if (!existed) added.push_back(i);
  }
  if (added.empty()) return PickStatus::Wait;

  std::vector<size_t> matches;
  for (size_t idx : added) {
    if (MatchesNordicBootloader(now[idx], expectedSerial, location)) matches.push_back(idx);
  }
  if (matches.empty()) return PickStatus::Wait;

  if (matches.size() > 1) {
    if (error) *error = "multiple Nordic DFU bootloaders appeared at once; disconnect other dongles and try again";
    return PickStatus::Error;
  }
  if (chosenIdx) *chosenIdx = matches.front();
  return PickStatus::Matched;
}

struct DoormanProbe {
  std::string serial;
  int board = 0;
  uint16_t firmware = 0;
};

// Pre-write check matching VerifyFlashedDongle: refuses to flash when neither USB serial nor
// physical USB location is available to verify the receiver after restart (except Valve Index
// stock radios whose identity changes on conversion).
inline bool HasVerificationIdentity(const std::string& expectedSerial, const std::string& location,
                                    const lh::doorman_boards::Board& board, std::string* error) {
  if (!NormalizeSerial(expectedSerial).empty() || !Trim(location).empty() || board.indexRadio) return true;
  if (error) {
    *error = "couldn't read a USB serial or physical port for this bootloader; refusing to flash because the receiver can't be verified after restart";
  }
  return false;
}

// Post-flash verification predicate: ensures the newly flashed target itself came back with the
// expected board ID and firmware version, never mistaking an unrelated already-plugged Doorman dongle.
inline bool MatchesExpectedDoorman(const DoormanProbe& d, const std::string& expectedSerial, int expectedBoardId,
                                   uint16_t expectedVersion, const std::set<std::string>& serialsBefore,
                                   const std::string& expectedLocation = {}, const std::string& actualLocation = {}) {
  if (d.firmware == 0) return false;
  if (d.firmware != expectedVersion) return false;
  if (!expectedLocation.empty() && actualLocation != expectedLocation) return false;
  if (d.board != expectedBoardId) return false;
  const std::string gotSer = NormalizeSerial(d.serial);
  const std::string wantSer = NormalizeSerial(expectedSerial);
  if (!wantSer.empty()) return SerialMatches(gotSer, wantSer);
  // A stock Index radio changes identity on conversion (Valve serial bootloader).
  const auto* board = lh::doorman_boards::Find(expectedBoardId, false);
  if (expectedLocation.empty() && !(board && board->indexRadio)) return false;
  return !gotSer.empty() && serialsBefore.count(gotSer) == 0;
}

}  // namespace lh::slimevr_flash
