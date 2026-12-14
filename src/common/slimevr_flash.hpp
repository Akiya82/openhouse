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
#include "common/i18n.hpp"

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

// Without a manual board choice, never let the order of kBoards decide between conflicting identifiers.
inline const lh::doorman_boards::Board* AutoDetectBoard(const std::string& board, const std::string& target) {
  if (board.empty() || target.empty() || !lh::doorman_boards::SlimeVrUnsupportedReason(board, target).empty()) return nullptr;
  const auto* fromBoard = lh::doorman_boards::BySlimeVrBoard(board, "");
  const auto* fromTarget = lh::doorman_boards::BySlimeVrBoard("", target);
  if (fromBoard && fromTarget && fromBoard->id != fromTarget->id) return nullptr;
  const auto* match = fromBoard ? fromBoard : fromTarget;
  if (!match) return nullptr;

  // A Zephyr Target can qualify the board with its SoC (board/nrf52833/uf2).
  const std::string path = "/" + Upper(Trim(target)) + "/";
  if ((path.find("/NRF52833/") != std::string::npos && std::strcmp(match->soc, "nrf52833") != 0) ||
      (path.find("/NRF52840/") != std::string::npos && std::strcmp(match->soc, "nrf52840") != 0)) return nullptr;
  return match;
}

// UF2 SoftDevice layout validation: requires INFO_UF2.TXT to report SoftDevice status (present or not, any
// version) and an exact (boardId, softDevice) firmware variant to exist (no silent fallback).
inline bool ValidateUf2Layout(int boardId, const std::string& description,
                              const lh::doorman_boards::Board** outBoard, std::string* error) {
  // "S140 6.1.1", or "S140 version 6.1.1" (Seeed's XIAO bootloader): the same SoftDevice
  std::string sd = Upper(Trim(description));
  for (size_t k; (k = sd.find("VERSION ")) != std::string::npos;) sd.erase(k, 8);
  const bool softDevice = sd != "NOT FOUND" && sd != "NONE";
  if (sd.empty()) {
    if (error) *error = TR("couldn't determine SoftDevice layout from INFO_UF2.TXT; refusing to flash");
    return false;
  }
  const auto* exact = lh::doorman_boards::FindExact(boardId, softDevice);
  if (!exact) {
    if (error) {
      *error = softDevice ? TR("this board has no packaged SoftDevice firmware variant; refusing to flash")
                          : TR("this board has no packaged non-SoftDevice firmware variant; refusing to flash");
    }
    return false;
  }
  // Any SoftDevice version: the stub sits above the largest one that fits, and the installer adds a jump at
  // the end of the one installed (AddSoftDeviceJump).
  if (outBoard) *outBoard = exact;
  return true;
}

// ---- SoftDevice end and the jump to the stub (UF2 boards with a SoftDevice) ----
// A SoftDevice starts the app at its own end, which differs between them (S132 5.x 0x23000, S140 6.x 0x26000,
// S140 7.x 0x27000). The stub is linked at 0x27000; below it, at the SoftDevice's end, goes a copy of the
// stub's first block: its vector table, whose entries are the stub's absolute addresses.

inline uint32_t Rd32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline void Wr32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24); }
inline bool IsUf2Block(const uint8_t* b) {
  return Rd32(b) == 0x0A324655u && Rd32(b + 4) == 0x9E5D5157u && Rd32(b + 508) == 0x0AB16F30u;
}

// The SoftDevice's end from the bootloader's CURRENT.UF2 (the flash from 0x1000): its info struct at 0x3000
// holds a magic at 0x3004 and the end address at 0x3008. False: no SoftDevice there, or not readable.
inline bool SoftDeviceEnd(const std::vector<uint8_t>& currentUf2, uint32_t* end) {
  for (size_t off = 0; off + 512 <= currentUf2.size(); off += 512) {
    const uint8_t* b = currentUf2.data() + off;
    if (!IsUf2Block(b)) return false;
    const uint32_t addr = Rd32(b + 12), n = Rd32(b + 16);
    if (n > 476 || addr > 0x3004 || addr + n < 0x300C) continue;
    if (Rd32(b + 32 + (0x3004 - addr)) != 0x51B1E5DBu) return false;
    const uint32_t e = Rd32(b + 32 + (0x3008 - addr));
    if (e < 0x4000 || e > 0x80000 || e % 0x1000) return false;
    *end = e;
    return true;
  }
  return false;
}

// Adds the jump at `sdEnd` to an install image whose lowest block is the stub. Nothing to add when the
// SoftDevice ends at the stub; refused when it reaches past it.
inline bool AddSoftDeviceJump(std::vector<uint8_t>* uf2, uint32_t sdEnd, std::string* error) {
  if (uf2->empty() || uf2->size() % 512) { if (error) *error = TR("invalid UF2 image"); return false; }
  const size_t count = uf2->size() / 512;
  size_t first = 0;
  for (size_t i = 0; i < count; ++i) {
    const uint8_t* b = uf2->data() + i * 512;
    if (!IsUf2Block(b)) { if (error) *error = TR("invalid UF2 image"); return false; }
    if (Rd32(b + 12) < Rd32(uf2->data() + first * 512 + 12)) first = i;
  }
  const uint32_t stub = Rd32(uf2->data() + first * 512 + 12);
  if (sdEnd == stub) return true;
  if (sdEnd > stub) {
    if (error) *error = lh::i18n::Fmt(TR("this SoftDevice ends at 0x%X, past the firmware's start (0x%X)"), unsigned(sdEnd), unsigned(stub));
    return false;
  }
  std::vector<uint8_t> jump(uf2->begin() + std::ptrdiff_t(first * 512), uf2->begin() + std::ptrdiff_t(first * 512 + 512));
  Wr32(jump.data() + 12, sdEnd);
  uf2->insert(uf2->begin(), jump.begin(), jump.end());
  for (size_t i = 0; i <= count; ++i) {   // renumbered: the bootloader resets once it has every block
    Wr32(uf2->data() + i * 512 + 20, uint32_t(i));
    Wr32(uf2->data() + i * 512 + 24, uint32_t(count + 1));
  }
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
    if (error) *error = TR("multiple UF2 bootloaders appeared at once; disconnect other dongles and try again");
    return PickStatus::Error;
  }
  const size_t idx = matches.front();
  if ((expectedSoc == "nrf52833" && now[idx].is52840) || (expectedSoc == "nrf52840" && now[idx].is52833)) {
    if (error) *error = TR("UF2 bootloader SoC does not match the selected receiver PCB; refusing to flash");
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
    if (error) *error = TR("multiple Nordic DFU bootloaders appeared at once; disconnect other dongles and try again");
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
    *error = TR("couldn't read a USB serial or physical port for this bootloader; refusing to flash because the receiver can't be verified after restart");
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
