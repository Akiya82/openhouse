// Base station power and channels over Bluetooth, through the openhouse-basestations helper
// (apps/openhouse-basestations/main.cpp has the protocol). The helper is a process of its own: the Bluetooth
// library it loads can abort the process it's in, and that must never be vrserver or monado-service. A helper
// that dies (or never starts) leaves management unavailable and is started again after a while; nothing here
// throws or blocks the caller for long.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

namespace lh::openvr {

class BaseStationService {
 public:
  using LogFn = std::function<void(int level, const std::string&)>;   // 0 info, 1 warn, 2 error
  explicit BaseStationService(LogFn log) : log_(std::move(log)) {}
  ~BaseStationService();

  // Starts the helper when it isn't running (again after a back-off when it died); call it often.
  void Tick(double now);
  // A line to the helper (dropped while it isn't running; the config is sent again when it starts).
  void Send(const nlohmann::json& j);
  // The config sent on every (re)start; also sent now.
  void SetConfig(const nlohmann::json& config);
  // The helper's last status, with "running" (false: not started, or gone).
  nlohmann::json Status() const;
  // Hands the exit to the helper (with the room's stations to put in `state`, "" none) and lets it go: it
  // finishes on its own, the caller doesn't wait.
  void Stop(const std::string& state);

 private:
  bool Spawn();
  void ReadLoop();
  void Closed();

  LogFn log_;
  mutable std::mutex mutex_;
  nlohmann::json status_ = nlohmann::json::object();
  nlohmann::json config_ = nlohmann::json::object();
  std::atomic<bool> running_{false}, quit_{false};
  bool stopped_ = false, missingLogged_ = false;
  double nextStart_ = 0, backoff_ = 5;
  int deaths_ = 0;
  std::thread reader_;
#ifdef _WIN32
  void* in_ = nullptr;    // HANDLE: its stdin (we write)
  void* out_ = nullptr;   // HANDLE: its stdout (we read)
  void* process_ = nullptr;
  void* readerThread_ = nullptr;   // HANDLE: the reader's, to cancel a read
#else
  int in_ = -1, out_ = -1;
  int pid_ = 0;
#endif
};

}  // namespace lh::openvr
