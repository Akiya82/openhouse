// openhouse's device radio images (firmwares/radio/doorman-radio-wm3.fw and doorman-radio-neo.bin):
// reading one, and the check the radio's updater makes of what it was sent. Shared by the driver
// (its over-the-air radio updates), the installer and openhouse-updater.
#pragma once

#include <cstdint>
#include <string>

#include "../../doorman/common/doorman_versions.h"

namespace lh::radio {

// nRF52 radios (Index family, version 0x6A......) and HTC's nRF51 ones (VIVE Tracker 1.0 and wand, 0x0A......).
enum class Family { Newer, Tracker10, Unsupported };

inline Family FamilyOf(uint32_t version) {
  if (version >> 24 == DML_VERSION_IDX >> 24) return Family::Newer;
  if (version >> 24 == DML_VERSION_HTC >> 24) return Family::Tracker10;
  return Family::Unsupported;
}
// The radio this openhouse came with, for a radio's family (0: not an openhouse radio).
inline uint32_t Current(uint32_t version) {
  const Family f = FamilyOf(version);
  return f == Family::Newer ? DML_VERSION_IDX : f == Family::Tracker10 ? DML_VERSION_HTC : 0;
}
// Older than this openhouse's radio: an update is offered.
inline bool Outdated(uint32_t version) { return Current(version) && version < Current(version); }
// Older than the oldest radio this openhouse's dongles can talk to (the air codec changed): its
// device can't be tracked until it's updated.
inline bool Incompatible(uint32_t version) {
  const Family f = FamilyOf(version);
  if (f == Family::Newer) return version < DML_RADIO_MIN_IDX;
  if (f == Family::Tracker10) return version < DML_RADIO_MIN_HTC;
  return false;
}
inline const char* FileName(Family f) {
  return f == Family::Newer ? "doorman-radio-wm3.fw" : f == Family::Tracker10 ? "doorman-radio-neo.bin" : "";
}

inline uint32_t Rd32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

struct Image {
  std::string data;   // the app image, without a SteamVR .fw trailer
  Family family = Family::Unsupported;
  uint32_t version = 0;
};

// A radio app image out of a file's bytes; false (and *error) if it isn't one.
inline bool Parse(const std::string& m, Image* image, std::string* error) {
  if (m.size() < 0x40) { if (error) *error = "too short for a radio image"; return false; }
  const uint8_t* p = reinterpret_cast<const uint8_t*>(m.data());
  const uint32_t sp = Rd32(p), reset = Rd32(p + 4);
  // nRF52 radios (Valve): app at 0x1000, length at +0x1C, version at +0x24; the nRF51 (HTC
  // Tracker 1.0): app at 0x400, length at +0x10, version at +0x18.
  struct Layout { Family family; uint32_t base, length, version, ramEnd; };
  for (const Layout& l : {Layout{Family::Newer, 0x1000, 0x1C, 0x24, 0x20010000},
                          Layout{Family::Tracker10, 0x400, 0x10, 0x18, 0x20004000}}) {
    const uint32_t n = Rd32(p + l.length);
    if (!(l.base < n && n <= m.size() && n <= 0xF800 && l.base < reset && reset < l.base + n && 0x20000000 < sp && sp <= l.ramEnd)) continue;
    image->data = m.substr(0, n);
    image->family = l.family;
    image->version = Rd32(p + l.version);
    return true;
  }
  if (error) *error = "not a radio firmware image";
  return false;
}

// The radio updater's check of what it staged (radio_image.py radio_signature): a 4-word LFSR
// over the image padded with 0xFF to 16 bytes.
inline std::string Signature(const std::string& img) {
  const size_t n = (img.size() + 15) & ~size_t(15);
  std::string data = img;
  data.resize(n, '\xFF');
  uint32_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
  for (size_t o = 0; o < n; o += 16) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data()) + o;
    const uint32_t w0 = Rd32(p), w1 = Rd32(p + 4), w2 = Rd32(p + 8), w3 = Rd32(p + 12);
    const uint32_t top = s1 << 31;
    const uint32_t s1n = (s1 >> 1) ^ (s2 << 31) ^ w1;
    const uint32_t s2n = w2 ^ ((s2 >> 1) | (s3 << 31));
    const uint32_t t = s0 ^ (w3 >> 31);
    const uint32_t s3n = ((w3 & 0x7FFFFFFFu) ^ (s3 >> 1)) | (((t ^ (s0 >> 2) ^ (s0 >> 27) ^ (s0 >> 29)) & 1u) << 31);
    s0 = ((s0 >> 1) | top) ^ w0;
    s1 = s1n, s2 = s2n, s3 = s3n;
  }
  std::string sig(16, '\0');
  for (int i = 0; i < 4; ++i) {
    const uint32_t v = i == 0 ? s0 : i == 1 ? s1 : i == 2 ? s2 : s3;
    for (int b = 0; b < 4; ++b) sig[size_t(4 * i + b)] = char(v >> (8 * b));
  }
  return sig;
}

}  // namespace lh::radio
