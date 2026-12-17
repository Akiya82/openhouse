// Which of the HID devices on USB is, or may be, a lighthouse headset (StockHmd::HeadsetPresent).
#pragma once
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "transport/usb/hid_list.hpp"

namespace lh::openvr {

enum class HeadsetPresence { No, Maybe, Yes };

// which: the device that decided it; maybe: the serials whose own configs have to tell.
inline HeadsetPresence HeadsetIn(const std::vector<usb::HidEntry>& devices, std::string* which, std::vector<std::string>* maybe) {
  // USB names and serials are ASCII ('?' otherwise).
  const auto narrow = [](const std::wstring& text) {
    std::string out;
    for (const wchar_t c : text) out += c < 0x80 ? char(c) : '?';
    return out;
  };
  HeadsetPresence result = HeadsetPresence::No;
  for (const auto& d : devices) {
    HeadsetPresence p = HeadsetPresence::No;
    if (d.pid == 0x2000) p = HeadsetPresence::Yes;
    else if (d.pid == 0x2300 && d.product.find(L"Controller") == std::wstring::npos) p = HeadsetPresence::Maybe;
    if (p == HeadsetPresence::No) continue;
    char id[16];
    std::snprintf(id, sizeof id, "28de:%04x ", d.pid);
    if (p > result && which) *which = id + narrow(d.product);
    result = std::max(result, p);
    if (p == HeadsetPresence::Maybe && maybe && !d.serial.empty()) {
      const std::string serial = narrow(d.serial);
      if (std::find(maybe->begin(), maybe->end(), serial) == maybe->end()) maybe->push_back(serial);
    }
  }
  return result;
}

}  // namespace lh::openvr
