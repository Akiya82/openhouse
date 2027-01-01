#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "../platform/platform.hpp"

namespace lh::optical_power {

enum class Mode { Inherit, Stock, Auto };

struct Policy {
  Mode global = Mode::Stock;
  std::map<std::string, Mode, std::less<>> devices;

  bool IsAuto(std::string_view serial) const {
    const auto it = devices.find(serial);
    return (it == devices.end() || it->second == Mode::Inherit ? global : it->second) == Mode::Auto;
  }

  bool operator==(const Policy&) const = default;
};

inline bool Hex(std::string_view value) {
  return std::all_of(value.begin(), value.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  });
}

inline bool DeviceSerial(std::string_view serial) {
  return serial.size() == 12 && serial.starts_with("LHR-") && Hex(serial.substr(4));
}

inline Policy Parse(const nlohmann::json& json) {
  Policy policy;
  if (!json.is_object()) return policy;
  if (const auto global = json.find("global"); global != json.end() && *global == "auto") policy.global = Mode::Auto;
  if (const auto devices = json.find("devices"); devices != json.end() && devices->is_object()) {
    for (const auto& [serial, mode] : devices->items()) {
      if (!DeviceSerial(serial)) continue;
      if (mode == "stock") policy.devices.emplace(serial, Mode::Stock);
      if (mode == "auto") policy.devices.emplace(serial, Mode::Auto);
    }
  }
  return policy;
}

inline nlohmann::json Serialize(const Policy& policy) {
  nlohmann::json devices = nlohmann::json::object();
  for (const auto& [serial, mode] : policy.devices) {
    if (DeviceSerial(serial) && mode != Mode::Inherit) devices[serial] = mode == Mode::Auto ? "auto" : "stock";
  }
  return {{"global", policy.global == Mode::Auto ? "auto" : "stock"}, {"devices", std::move(devices)}};
}

inline nlohmann::json ReadJson(const std::filesystem::path& path) {
  std::ifstream in(path);
  return in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json{};
}

inline bool WriteJson(const std::filesystem::path& path, const nlohmann::json& value) {
  static std::atomic_uint sequence = 0;
  auto temporary = path;
  temporary += ".tmp-" + std::to_string(platform::ProcessId()) + "-" + std::to_string(++sequence);
  try {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(temporary, std::ios::binary);
    out << value.dump(2) << '\n';
    out.close();
    if (out) {
      platform::ReplaceFile(temporary, path);
      return true;
    }
  } catch (const std::exception&) {
    // Keep the last complete configuration if a write or rename fails.
  }
  std::error_code ec;
  std::filesystem::remove(temporary, ec);
  return false;
}

inline std::filesystem::path SettingsPath() {
  return platform::FsPath(platform::ConfigDirectory()) / "optical-power.json";
}

inline Policy Load() { return Parse(ReadJson(SettingsPath())); }

namespace detail {
class SettingsLock {
 public:
  explicit SettingsLock(const std::filesystem::path& path) {
#ifdef _WIN32
    (void)path;
    handle_ = CreateMutexW(nullptr, FALSE, L"Local\\openhouse-optical-power-settings");
    if (handle_) {
      const DWORD result = WaitForSingleObject(handle_, 100);
      held_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    }
#else
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto lockPath = path;
    lockPath += ".lock";
    fd_ = open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd_ >= 0) held_ = flock(fd_, LOCK_EX | LOCK_NB) == 0;
#endif
  }
  SettingsLock(const SettingsLock&) = delete;
  SettingsLock& operator=(const SettingsLock&) = delete;
  ~SettingsLock() {
#ifdef _WIN32
    if (held_) ReleaseMutex(handle_);
    if (handle_) CloseHandle(handle_);
#else
    if (fd_ >= 0) close(fd_);
#endif
  }
  explicit operator bool() const { return held_; }

 private:
  bool held_ = false;
#ifdef _WIN32
  HANDLE handle_ = nullptr;
#else
  int fd_ = -1;
#endif
};
}  // namespace detail

inline std::optional<Policy> SetMode(std::string_view serial, Mode mode) {
  if ((!serial.empty() && !DeviceSerial(serial)) || (serial.empty() && mode == Mode::Inherit)) return std::nullopt;
  const auto path = SettingsPath();
  const detail::SettingsLock lock(path);
  if (!lock) return std::nullopt;
  nlohmann::json json;
  {
    std::ifstream in(path);
    if (in) {
      json = nlohmann::json::parse(in, nullptr, false);
      if (!json.is_object()) return std::nullopt;
    } else {
      std::error_code ec;
      if (std::filesystem::exists(path, ec) || ec) return std::nullopt;
    }
  }
  auto policy = Parse(json);
  if (serial.empty()) policy.global = mode;
  else if (mode == Mode::Inherit) policy.devices.erase(std::string(serial));
  else policy.devices[std::string(serial)] = mode;
  if (!WriteJson(path, Serialize(policy))) return std::nullopt;
  return policy;
}

struct Original {
  uint64_t pair = 0;
  int beams = 0;
  int converter = 0;
};

inline std::filesystem::path OriginalPath(std::string_view receiver, std::string_view serial) {
  if (receiver.starts_with("OHDG-")) receiver.remove_prefix(5);
  if (receiver.empty() || receiver.size() > 32 || !Hex(receiver) || !DeviceSerial(serial)) return {};
  return platform::FsPath(platform::ConfigDirectory()) / "optical-power-original" /
         (std::string(receiver) + "-" + std::string(serial) + ".json");
}

inline bool OriginalExists(std::string_view receiver, std::string_view serial) {
  const auto path = OriginalPath(receiver, serial);
  if (path.empty()) return false;
  std::error_code ec;
  const bool exists = std::filesystem::exists(path, ec);
  return exists || bool(ec);
}

inline std::optional<Original> ReadOriginal(std::string_view receiver, std::string_view serial) {
  const auto path = OriginalPath(receiver, serial);
  if (path.empty()) return std::nullopt;
  const auto json = ReadJson(path);
  if (!json.is_object()) return std::nullopt;
  const auto pair = json.find("pair"), beams = json.find("beams"), converter = json.find("converter");
  if (pair == json.end() || !pair->is_number_unsigned() || *pair == 0 ||
      beams == json.end() || !beams->is_number_integer() || *beams < 0 || *beams > 2 ||
      converter == json.end() || !converter->is_number_integer() || *converter < 0 || *converter > 2)
    return std::nullopt;
  return Original{pair->get<uint64_t>(), beams->get<int>(), converter->get<int>()};
}

inline bool WriteOriginal(std::string_view receiver, std::string_view serial, const Original& original) {
  const auto path = OriginalPath(receiver, serial);
  return !path.empty() && original.pair != 0 &&
         WriteJson(path, {{"pair", original.pair}, {"beams", original.beams}, {"converter", original.converter}});
}

inline bool RemoveOriginal(std::string_view receiver, std::string_view serial) {
  const auto path = OriginalPath(receiver, serial);
  if (path.empty()) return false;
  std::error_code ec;
  std::filesystem::remove(path, ec);
  return !ec;
}

}  // namespace lh::optical_power
