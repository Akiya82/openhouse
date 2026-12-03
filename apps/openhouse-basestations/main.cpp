// openhouse-basestations: base station power and channels over the system's Bluetooth, for the driver.
//
// The driver starts it and talks to it over stdin / stdout, one JSON object per line. All Bluetooth goes
// through ShayBox's Lighthouse library (liblighthouse.so / lighthouse.dll, third_party/lighthouse-ble), which
// has no panic guard at its C boundary: a panic there aborts the process that loaded it. Here that's this
// helper, never vrserver or monado-service; the driver starts it again.
//
// driver -> helper
//   {"cmd":"config","manage":B,"bases":[{"serial":"LHB-...","lh2":B}],"autoOn":B}
//       manage off: only the adapter is watched (the overlay offers the toggle when there is one).
//       autoOn: once the first scan is done, the room's stations are turned on (all found ones when the
//       room has none yet).
//   {"cmd":"power","serial":S,"state":"on"|"off"|"standby"}     (S: a room serial, or a station's BLE id)
//   {"cmd":"channel","serial":S,"channel":N}                     (2.0 only)
//   {"cmd":"scan"}
//   {"cmd":"exit","state":"off"|"standby"|""}   the room's stations to that state (none for ""), then exit.
//       The driver doesn't wait: this outlives it.
// helper -> driver
//   {"type":"status","library":B,"adapter":B,"adapterInfo":S,"error":S,"scanning":B,"scanned":B,
//    "stations":[{"name","id","version":1|2,"serial":linked room serial or "","busy":B,
//                 "action":S,"ok":B,"error":S}]}
//   {"type":"log","level":"info"|"warn"|"error","text":S}
// Without a stdin (EOF, the driver gone without "exit"): it exits as it is.
//
//   openhouse-basestations --once on|off|standby SERIAL...   (testing): scan, set, exit
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "platform/platform.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <dlfcn.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#endif
#include <array>
#include <memory>

namespace {

using json = nlohmann::json;
using Handle = uint64_t;
using Clock = std::chrono::steady_clock;

// ---- ShayBox/Lighthouse 2.1 C ABI (include/lighthouse.h, ABI version 1) ----
struct Lib {
#ifdef _WIN32
  HMODULE module = nullptr;
#else
  void* module = nullptr;
#endif
  uint32_t (*version)() = nullptr;
  int32_t (*init)() = nullptr;
  int32_t (*adapters)(Handle*, uint32_t*) = nullptr;
  int32_t (*adapterInfo)(Handle, const char**) = nullptr;
  int32_t (*scan)(Handle, uint32_t, const char* const*, uint32_t, Handle*, uint32_t*) = nullptr;
  int32_t (*name)(Handle, const char**) = nullptr;
  int32_t (*id)(Handle, const char**) = nullptr;
  int32_t (*setState)(Handle, Handle, int32_t, const char*, uint32_t, uint32_t) = nullptr;
  int32_t (*setChannel)(Handle, Handle, uint32_t, const char*, uint32_t, uint32_t) = nullptr;
  int32_t (*detect)(const char*) = nullptr;
  int32_t (*release)(Handle) = nullptr;
  void (*freeString)(char*) = nullptr;
  const char* (*lastError)() = nullptr;

  template <class T> void Load(T& fn, const char* symbol) {
#ifdef _WIN32
    fn = reinterpret_cast<T>(GetProcAddress(module, symbol));
#else
    fn = reinterpret_cast<T>(dlsym(module, symbol));
#endif
  }
  // Next to this program (the data directory and the packages' apps/ have both), or OPENHOUSE_LIGHTHOUSE_BLE.
  bool Open(std::string* error) {
#ifdef _WIN32
    constexpr const char* file = "lighthouse.dll";
    wchar_t exe[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    std::filesystem::path path = std::filesystem::path(std::wstring(exe, n)).parent_path() / file;
#else
    constexpr const char* file = "liblighthouse.so";
    std::error_code ec;
    std::filesystem::path path = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / file;
#endif
    if (const std::string o = lh::platform::Env("OPENHOUSE_LIGHTHOUSE_BLE"); !o.empty()) path = lh::platform::FsPath(o);
    std::error_code ec2;
    if (!std::filesystem::is_regular_file(path, ec2)) path = lh::platform::FsPath(lh::platform::DataDirectory() + "/" + file);
#ifdef _WIN32
    module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
    module = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
    if (!module) { *error = "Bluetooth library missing (" + path.filename().string() + ")"; return false; }
    Load(version, "lighthouse_abi_version");
    Load(init, "lighthouse_init");
    Load(adapters, "lighthouse_discover_adapters");
    Load(adapterInfo, "lighthouse_adapter_info");
    Load(scan, "lighthouse_scan");
    Load(name, "lighthouse_peripheral_name");
    Load(id, "lighthouse_peripheral_id");
    Load(setState, "lighthouse_set_state");
    Load(setChannel, "lighthouse_set_channel");
    Load(detect, "lighthouse_detect_version");
    Load(release, "lighthouse_release_handle");
    Load(freeString, "lighthouse_free_string");
    Load(lastError, "lighthouse_last_error");
    if (!version || version() != 1 || !init || !adapters || !adapterInfo || !scan || !name || !id || !setState ||
        !setChannel || !detect || !release || !freeString || !lastError) {
      *error = "Bluetooth library incompatible";
      return false;
    }
    if (init() != 0) { *error = Error("Bluetooth didn't start"); return false; }
    return true;
  }
  std::string Error(const char* fallback) const {
    const char* e = lastError ? lastError() : nullptr;
    return e && *e ? std::string(e) : fallback;
  }
  std::string Take(int32_t (*get)(Handle, const char**), Handle h) const {
    const char* s = nullptr;
    if (get(h, &s) != 0 || !s) return {};
    std::string out(s);
    freeString(const_cast<char*>(s));
    return out;
  }
};

// ---- output ----
std::mutex g_out;
bool g_outClosed = false;
void CloseOutput() {
  std::lock_guard l(g_out);
  std::fflush(stdout);
  std::cout.flush();
  g_outClosed = true;
#ifdef _WIN32
  _close(1);
#else
  close(1);
#endif
}
void Emit(const json& j) {
  std::lock_guard l(g_out);
  if (g_outClosed) return;
  std::cout << j.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << std::flush;
}
void Log(const char* level, const std::string& text) { Emit({{"type", "log"}, {"level", level}, {"text", text}}); }

// ---- input ----
std::mutex g_inMutex;
std::condition_variable g_inCv;
std::deque<json> g_in;
std::atomic<bool> g_eof{false};

void ReadInput() {
  std::string line;
  while (std::getline(std::cin, line)) {
    json j = json::parse(line, nullptr, false);
    if (!j.is_object()) continue;
    std::lock_guard l(g_inMutex);
    g_in.push_back(std::move(j));
    g_inCv.notify_all();
  }
  g_eof = true;
  g_inCv.notify_all();
}

std::string Upper(std::string s) {
  for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

#ifndef _WIN32
// BlueZ keeps every device it has ever seen, and the library lists them all; only the ones heard during this
// scan have an RSSI (cleared once discovery stops). Polled while the library scans: object path -> dBm.
// false: busctl missing or BlueZ not answering (nothing filtered then).
std::map<std::string, bool> g_randomAddress;   // object path -> random address (BlueZ's AddressType)
bool LiveBluezDevices(std::map<std::string, int>* live) {
  FILE* p = popen("busctl --system --json=short call org.bluez / org.freedesktop.DBus.ObjectManager GetManagedObjects 2>/dev/null", "r");
  if (!p) return false;
  std::string text;
  char buf[65536];
  for (size_t n; (n = fread(buf, 1, sizeof buf, p)) > 0;) text.append(buf, n);
  pclose(p);
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object() || !j.contains("data") || !j["data"].is_array() || j["data"].empty() || !j["data"][0].is_object()) return false;
  for (const auto& [path, ifs] : j["data"][0].items()) {
    const auto dev = ifs.find("org.bluez.Device1");
    if (dev == ifs.end() || !dev->is_object()) continue;
    if (const auto t = dev->find("AddressType"); t != dev->end() && t->is_object() && (*t)["data"].is_string())
      g_randomAddress[path] = (*t)["data"] == "random";
    const auto rssi = dev->find("RSSI");
    if (rssi != dev->end() && rssi->is_object() && rssi->contains("data") && (*rssi)["data"].is_number_integer())
      (*live)[path] = (*rssi)["data"].get<int>();
  }
  return true;
}
#endif

#ifndef _WIN32
// ---- Linux fast path: a held ATT link per linked station ----
// The library connects, discovers every service and sleeps a second for each command (16-22 s on BlueZ, most
// of it the connection). Here a link to each station of the room is opened in the background and kept: its
// characteristics are found once, and a command is a single Write Command on the open link. Without a link
// up (station away, adapter busy) the library does it as before.
constexpr int kAfBluetooth = 31, kL2cap = 0, kAttCid = 4;
struct SockaddrL2 {
  unsigned short family, psm;
  uint8_t addr[6];
  unsigned short cid;
  uint8_t type;   // 1 LE public, 2 LE random
};
// 128-bit UUIDs as they go over the air (little endian)
std::array<uint8_t, 16> Uuid128(const char* text) {
  std::array<uint8_t, 16> out{};
  int k = 15;
  for (const char* p = text; *p && k >= 0;) {
    if (*p == '-') { ++p; continue; }
    out[size_t(k--)] = uint8_t(std::stoi(std::string(p, 2), nullptr, 16));
    p += 2;
  }
  return out;
}
const auto kV1Power = Uuid128("0000cb01-0000-1000-8000-00805f9b34fb");
const auto kV2Power = Uuid128("00001525-1212-efde-1523-785feabcd124");
const auto kV2Mode = Uuid128("00001524-1212-efde-1523-785feabcd124");

class AttLink {
 public:
  // address "AC:37:43:B0:BA:7A"
  AttLink(std::string address, bool random) : address_(std::move(address)), random_(random) {
    thread_ = std::thread([this] { Run(); });
  }
  ~AttLink() {
    stop_ = true;
    {
      std::lock_guard l(mutex_);
      if (fd_ >= 0) shutdown(fd_, SHUT_RDWR);
    }
    if (thread_.joinable()) thread_.join();
  }
  bool Up() const { return up_; }
  // A Write Command on the held link: false (the caller falls back) when it isn't up or the write fails.
  bool Write(const std::array<uint8_t, 16>& uuid, const std::vector<uint8_t>& data) {
    std::lock_guard l(mutex_);
    if (!up_ || fd_ < 0) return false;
    const auto h = handles_.find(uuid);
    if (h == handles_.end() || data.size() > 20) return false;
    std::vector<uint8_t> pdu = {0x52, uint8_t(h->second), uint8_t(h->second >> 8)};
    pdu.insert(pdu.end(), data.begin(), data.end());
    return send(fd_, pdu.data(), pdu.size(), MSG_NOSIGNAL) == ssize_t(pdu.size());
  }

 private:
  bool Connect() {
    unsigned v[6];
    if (std::sscanf(address_.c_str(), "%x:%x:%x:%x:%x:%x", &v[5], &v[4], &v[3], &v[2], &v[1], &v[0]) != 6) return false;
    const int fd = socket(kAfBluetooth, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, kL2cap);
    if (fd < 0) return false;
    SockaddrL2 a{};
    a.family = kAfBluetooth;
    a.cid = kAttCid;
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) { close(fd); return false; }
    for (int i = 0; i < 6; ++i) a.addr[i] = uint8_t(v[i]);
    a.type = random_ ? 2 : 1;
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 && errno != EINPROGRESS) { close(fd); return false; }
    pollfd p{fd, POLLOUT, 0};
    for (int waited = 0; waited < 30000 && !stop_; waited += 200)
      if (poll(&p, 1, 200) > 0) break;
    int err = 0;
    socklen_t len = sizeof err;
    if (stop_ || !(p.revents & POLLOUT) || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err) { close(fd); return false; }
    std::lock_guard l(mutex_);
    fd_ = fd;
    return true;
  }
  // One request, its answer (skipping notifications / other traffic): empty on a timeout or a dead link.
  std::vector<uint8_t> Request(const std::vector<uint8_t>& pdu, uint8_t want, uint8_t errorOp) {
    if (send(fd_, pdu.data(), pdu.size(), MSG_NOSIGNAL) != ssize_t(pdu.size())) return {};
    uint8_t buf[512];
    for (int waited = 0; waited < 5000 && !stop_;) {
      pollfd p{fd_, POLLIN, 0};
      if (poll(&p, 1, 200) <= 0) { waited += 200; continue; }
      const ssize_t n = recv(fd_, buf, sizeof buf, 0);
      if (n <= 0) return {};
      if (buf[0] == want || (buf[0] == 0x01 && n >= 2 && buf[1] == errorOp)) return std::vector<uint8_t>(buf, buf + n);
      Answer(buf, n);
    }
    return {};
  }
  // What the station asks of us: indications confirmed, requests refused (we're no server).
  void Answer(const uint8_t* buf, ssize_t n) {
    if (n < 1) return;
    if (buf[0] == 0x1D) { const uint8_t c = 0x1E; send(fd_, &c, 1, MSG_NOSIGNAL); }
    else if (!(buf[0] & 0x40) && buf[0] != 0x1B && (buf[0] & 1) == 0 && n >= 3) {
      const uint8_t e[5] = {0x01, buf[0], buf[1], buf[2], 0x06};   // request not supported
      send(fd_, e, sizeof e, MSG_NOSIGNAL);
    }
  }
  // Every characteristic's value handle, by 128-bit UUID (Read By Type of 0x2803 over the whole table).
  bool Discover() {
    std::map<std::array<uint8_t, 16>, uint16_t> found;
    for (uint32_t start = 1; start <= 0xFFFF && !stop_;) {
      const auto r = Request({0x08, uint8_t(start), uint8_t(start >> 8), 0xFF, 0xFF, 0x03, 0x28}, 0x09, 0x08);
      if (r.empty()) return false;
      if (r[0] == 0x01) break;   // attribute not found: the end
      const size_t len = r[1];
      if (len < 7) return false;
      uint16_t last = 0;
      for (size_t at = 2; at + len <= r.size(); at += len) {
        last = uint16_t(r[at] | r[at + 1] << 8);
        const uint16_t value = uint16_t(r[at + 3] | r[at + 4] << 8);
        std::array<uint8_t, 16> u{};
        if (len == 21) {
          std::memcpy(u.data(), &r[at + 5], 16);
        } else if (len == 7) {
          // a 16-bit UUID: Bluetooth's base UUID around it (1.0's cb01 comes this way)
          u = {0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, r[at + 5], r[at + 6], 0x00, 0x00};
        } else {
          continue;
        }
        found[u] = value;
      }
      if (!last) break;
      start = uint32_t(last) + 1;
    }
    std::lock_guard l(mutex_);
    handles_ = std::move(found);
    return !handles_.empty();
  }
  void Run() {
    while (!stop_) {
      if (Connect()) {
        if (handles_.empty() ? Discover() : true) {
          up_ = true;
          // Held until it drops: the station's traffic answered.
          uint8_t buf[512];
          while (!stop_) {
            pollfd p{fd_, POLLIN, 0};
            const int r = poll(&p, 1, 500);
            if (r < 0 || (p.revents & (POLLHUP | POLLERR))) break;
            if (r == 0) continue;
            const ssize_t n = recv(fd_, buf, sizeof buf, 0);
            if (n <= 0) break;
            Answer(buf, n);
          }
        }
        up_ = false;
        std::lock_guard l(mutex_);
        close(fd_);
        fd_ = -1;
      }
      for (int i = 0; i < 30 && !stop_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));   // 3 s
    }
  }

  std::string address_;
  bool random_;
  std::thread thread_;
  std::mutex mutex_;
  int fd_ = -1;
  std::atomic<bool> stop_{false}, up_{false};
  std::map<std::array<uint8_t, 16>, uint16_t> handles_;
};
#endif

struct RoomBase {
  std::string serial;
  bool lh2 = false;
  std::string bluetooth;   // the Bluetooth name it was linked to before (the room map keeps it), "" none
};

struct Station {
  std::string name, id, serial;   // serial: the room base it's linked to
  int version = 0;                // 1, 2
  int rssi = 0;                   // dBm heard in the last scan (Linux), 0 unknown
  Handle handle = 0;
  bool busy = false, ok = true;
  std::string action, error;
};

// A station's room base: 2.0 by name (the serial itself), 1.0 by the last 4 digits of its ID ("HTC BS 92DC40"
// is the station whose ID ends in DC40), as ShayBox's library matches them.
std::string LinkOf(const Station& s, const std::vector<RoomBase>& bases) {
  // linked before (and saved in the room map): by that name
  for (const auto& b : bases)
    if (!b.bluetooth.empty() && b.bluetooth == s.name) return b.serial;
  for (const auto& b : bases) {
    if (s.version == 2 && Upper(s.name) == Upper(b.serial)) return b.serial;
    if (s.version == 1 && !b.lh2 && s.name.size() >= 4 && b.serial.size() >= 4 &&
        Upper(s.name.substr(s.name.size() - 4)) == Upper(b.serial.substr(b.serial.size() - 4)))
      return b.serial;
  }
  return {};
}

class Manager {
 public:
  explicit Manager(Lib& lib) : lib_(lib) {}

  void Config(const json& j) {
    manage_ = j.value("manage", false);
    bases_.clear();
    if (const auto b = j.find("bases"); b != j.end() && b->is_array())
      for (const auto& x : *b)
        if (x.is_object() && x.value("serial", std::string()).rfind("LHB-", 0) == 0)
          bases_.push_back({x.value("serial", std::string()), x.value("lh2", false), x.value("bluetooth", std::string())});
    if (j.value("autoOn", false)) autoOn_ = true;
    for (auto& s : stations_) s.serial = LinkOf(s, bases_);
    if (manage_ && !scanned_) scanDue_ = Clock::now();
#ifndef _WIN32
    KeepLinks();
#endif
    dirty_ = true;
  }

  // One pass: the adapter, a scan when due, the waiting commands. Never throws out of here.
  bool Step() {
    const auto now = Clock::now();
    if (!adapter_ || now >= adapterCheck_) CheckAdapter(now);
    if (manage_ && adapter_ && now >= scanDue_) Scan(now);
    if (manage_ && adapter_ && scanned_ && autoOn_) {
      autoOn_ = false;
      waking_ = true;   // the whole turn-on at start (one notification, however fast each command is)
      const bool none = std::none_of(stations_.begin(), stations_.end(), [](const Station& s) { return !s.serial.empty(); });
      if (none && !bases_.empty()) Log("info", "no base station of this room found over Bluetooth to turn on");
      for (auto& s : stations_)
        if (!s.serial.empty() || (bases_.empty() && s.version)) SetPower(s, "on");
      waking_ = false;
      dirty_ = true;
    }
    json cmd;
    {
      std::unique_lock l(g_inMutex);
      if (g_in.empty()) {
        if (dirty_ || now >= nextStatus_) { l.unlock(); Status(); return true; }
        g_inCv.wait_for(l, std::chrono::milliseconds(500));
        if (g_in.empty()) return !g_eof;
      }
      cmd = std::move(g_in.front());
      g_in.pop_front();
    }
    const std::string c = cmd.value("cmd", std::string());
    if (c == "config") Config(cmd);
    else if (c == "scan") scanDue_ = Clock::now();
    else if (c == "power" || c == "channel") Act(cmd);
    else if (c == "exit") {
      // The driver stops reading now (it's unloading): our stdout closed first, the stations after.
      CloseOutput();
      const std::string state = cmd.value("state", std::string());
      if (!state.empty() && adapter_) {
        if (!scanned_) Scan(Clock::now());
        for (auto& s : stations_)
          if (!s.serial.empty()) SetPower(s, s.version == 1 && state == "standby" ? "off" : state);
      }
      return false;
    }
    return true;
  }

  void Status() {
    dirty_ = false;
    nextStatus_ = Clock::now() + std::chrono::seconds(2);
    json st = json::array();
    for (const auto& s : stations_) {
#ifndef _WIN32
      const bool fast = links_.count(s.id) && links_.at(s.id)->Up();
#else
      const bool fast = false;
#endif
      st.push_back({{"name", s.name}, {"id", s.id}, {"version", s.version}, {"serial", s.serial}, {"rssi", s.rssi}, {"fast", fast}, {"busy", s.busy},
                    {"action", s.action}, {"ok", s.ok}, {"error", s.error}});
    }
    Emit({{"type", "status"}, {"library", true}, {"adapter", adapter_ != 0}, {"adapterInfo", adapterInfo_}, {"error", error_},
          {"scanning", scanning_}, {"scanned", scanned_}, {"waking", waking_}, {"stations", st}});
  }

  // --once (testing)
  int Once(const std::string& state, const std::vector<std::string>& serials) {
    for (const auto& s : serials) bases_.push_back({Upper(s), false, {}});
    for (auto& b : bases_) b.lh2 = false;
    CheckAdapter(Clock::now());
    if (!adapter_) { std::fprintf(stderr, "%s\n", error_.c_str()); return 1; }
    Scan(Clock::now());
    int failed = 0;
    for (auto& s : stations_) {
      if (s.serial.empty()) {
        // 2.0: their names are the serials
        for (const auto& want : serials) if (s.version == 2 && Upper(s.name) == Upper(want)) s.serial = s.name;
        if (s.serial.empty()) continue;
      }
      SetPower(s, state);
      std::fprintf(stderr, "%s (%s): %s\n", s.serial.c_str(), s.name.c_str(), s.ok ? "ok" : s.error.c_str());
      failed += !s.ok;
    }
    return failed;
  }

 private:
  void Drop() {
    for (auto& s : stations_) if (s.handle) { lib_.release(s.handle); s.handle = 0; }
    if (adapter_) { lib_.release(adapter_); adapter_ = 0; }
  }

  void CheckAdapter(Clock::time_point now) {
    adapterCheck_ = now + std::chrono::seconds(10);
    Handle list[8]{};
    uint32_t n = 8;
    const bool had = adapter_ != 0;
    const std::string hadInfo = adapterInfo_;
    if (lib_.adapters(list, &n) != 0 || n == 0) {
      Drop();
      adapterInfo_.clear();
      error_ = "No Bluetooth adapter found";
      if (had) Log("warn", "Bluetooth adapter gone (" + hadInfo + ")");
      dirty_ = true;
      return;
    }
    // The same one kept (its stations' handles stay good): the first listed is used.
    const std::string info = lib_.Take(lib_.adapterInfo, list[0]);
    if (had && info == adapterInfo_) {
      for (uint32_t i = 0; i < n; ++i) lib_.release(list[i]);
      return;
    }
    Drop();
    adapter_ = list[0];
    for (uint32_t i = 1; i < n; ++i) lib_.release(list[i]);
    adapterInfo_ = info;
    error_.clear();
    Log("info", "Bluetooth adapter " + info);
    scanDue_ = now;
    dirty_ = true;
  }

  void Scan(Clock::time_point now) {
    scanning_ = true;
    Status();
    Handle found[128]{};
    uint32_t n = 128;
#ifndef _WIN32
    std::map<std::string, int> live;
    std::atomic<bool> scanDone{false}, bluezOk{false};
    std::thread watch([&] {
      while (!scanDone) {
        std::map<std::string, int> now;
        if (LiveBluezDevices(&now)) {
          bluezOk = true;
          for (const auto& [k, v] : now) live[k] = v;
        }
        for (int i = 0; i < 10 && !scanDone; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    });
#endif
    const int32_t r = lib_.scan(adapter_, 5, nullptr, 0, found, &n);
#ifndef _WIN32
    scanDone = true;
    watch.join();
#endif
    scanning_ = false;
    scanDue_ = Clock::now() + std::chrono::seconds(60);
    if (r != 0) {
      error_ = lib_.Error("Bluetooth scan failed");
      Log("warn", error_);
      adapterCheck_ = now;   // gone, most likely: looked at again on the next pass
      dirty_ = true;
      return;
    }
    error_.clear();
    std::vector<Station> next;
    for (uint32_t i = 0; i < n; ++i) {
      Station s;
      s.name = lib_.Take(lib_.name, found[i]);
      const int v = s.name.empty() ? 0 : lib_.detect(s.name.c_str());
      if (v != 1 && v != 2) { lib_.release(found[i]); continue; }
      s.version = v;
      s.id = lib_.Take(lib_.id, found[i]);
#ifndef _WIN32
      // only remembered by BlueZ, not heard now: left out
      if (bluezOk) {
        const auto it = live.find("/org/bluez/" + s.id);
        if (it == live.end()) { lib_.release(found[i]); continue; }
        s.rssi = it->second;
      }
#endif
      s.handle = found[i];
      s.serial = LinkOf(s, bases_);
      // what was last done to it stays shown
      for (const auto& old : stations_)
        if (old.id == s.id) { s.action = old.action; s.ok = old.ok; s.error = old.error; }
      next.push_back(std::move(s));
    }
    for (auto& s : stations_) if (s.handle) lib_.release(s.handle);
    const size_t before = stations_.size();
    stations_ = std::move(next);
    std::sort(stations_.begin(), stations_.end(), [](const Station& a, const Station& b) { return a.name < b.name; });
    if (!scanned_ || stations_.size() != before) {
      int linked = 0;
      for (const auto& s : stations_) linked += !s.serial.empty();
      Log("info", "found " + std::to_string(stations_.size()) + " base station(s) over Bluetooth, " + std::to_string(linked) +
                      " of this room");
    }
    scanned_ = true;
    dirty_ = true;
#ifndef _WIN32
    KeepLinks();
#endif
  }

  Station* Find(const std::string& who) {
    for (auto& s : stations_) if (s.serial == who || s.id == who) return &s;
    return nullptr;
  }

  void Act(const json& cmd) {
    const std::string who = cmd.value("serial", std::string());
    if (!adapter_) { Log("warn", who + ": no Bluetooth adapter"); return; }
    Station* s = Find(who);
    if (!s) { Scan(Clock::now()); s = Find(who); }
    if (!s) { Log("warn", who + ": not found over Bluetooth"); return; }
    if (cmd.value("cmd", std::string()) == "power") SetPower(*s, cmd.value("state", std::string("on")));
    else SetChannel(*s, cmd.value("channel", 0));
  }

  void Begin(Station& s, const std::string& action) {
    s.busy = true;
    s.action = action;
    s.error.clear();
    Status();
  }
  void End(Station& s, int32_t r, const char* what) {
    s.busy = false;
    s.ok = r == 0;
    s.error = s.ok ? std::string() : lib_.Error(what);
    const std::string who = s.serial.empty() ? s.name : s.serial;
    if (s.ok) Log("info", who + ": " + s.action);
    else Log("warn", who + ": " + s.action + " failed: " + s.error);
    dirty_ = true;
  }

  void SetPower(Station& s, const std::string& state) {
    const int32_t v = state == "on" ? 1 : state == "standby" ? 2 : 0;
    if (s.version == 1 && v == 2) return SetPower(s, "off");   // 1.0: no standby
    // 1.0 takes its full ID with the command: the linked room serial's 8 digits
    std::string bsid;
    if (s.version == 1) {
      if (s.serial.size() != 12) { s.ok = false; s.error = "not linked to a base station of this room"; dirty_ = true; return; }
      bsid = s.serial.substr(4);
    }
    Begin(s, state == "on" ? "turned on" : state == "standby" ? "put in standby" : "turned off");
#ifndef _WIN32
    if (AttLink* link = Link(s)) {
      std::vector<uint8_t> cmd;
      if (s.version == 1) {
        auto hex = [&](int i) { return uint8_t(std::stoi(bsid.substr(size_t(i) * 2, 2), nullptr, 16)); };
        cmd = {0x12, uint8_t(v == 1 ? 0x00 : 0x02), 0x00, uint8_t(v == 1 ? 0x00 : 0x01), hex(3), hex(2), hex(1), hex(0)};
        cmd.resize(20, 0);
      } else {
        cmd = {uint8_t(v)};
      }
      if (link->Write(s.version == 1 ? kV1Power : kV2Power, cmd)) { End(s, 0, ""); return; }
    }
#endif
    End(s, lib_.setState(adapter_, s.handle, v, bsid.empty() ? nullptr : bsid.c_str(), 3, 1), "Power command failed");
  }

  void SetChannel(Station& s, int channel) {
    if (s.version != 2 || channel < 1 || channel > 16) return;
    Begin(s, "channel " + std::to_string(channel));
#ifndef _WIN32
    if (AttLink* link = Link(s))
      if (link->Write(kV2Mode, {uint8_t(channel)})) { End(s, 0, ""); return; }
#endif
    End(s, lib_.setChannel(adapter_, s.handle, uint32_t(channel), nullptr, 3, 1), "Channel change failed");
  }

  Lib& lib_;
  Handle adapter_ = 0;
  std::string adapterInfo_, error_;
  std::vector<RoomBase> bases_;
  std::vector<Station> stations_;
  bool manage_ = false, scanned_ = false, scanning_ = false, autoOn_ = false, dirty_ = true, waking_ = false;
#ifndef _WIN32
  std::map<std::string, std::unique_ptr<AttLink>> links_;   // by station id, the room's stations
  // Held links to the room's stations (opened in the background), none for others or with management off.
  void KeepLinks() {
    std::set<std::string> want;
    if (manage_)
      for (const auto& s : stations_)
        if (!s.serial.empty()) want.insert(s.id);
    for (auto it = links_.begin(); it != links_.end();) it = want.count(it->first) ? std::next(it) : links_.erase(it);
    for (const auto& id : want) {
      if (links_.count(id)) continue;
      // "hci0/dev_AC_37_43_B0_BA_7A" -> "AC:37:43:B0:BA:7A"
      const size_t k = id.find("dev_");
      if (k == std::string::npos) continue;
      std::string address = id.substr(k + 4);
      std::replace(address.begin(), address.end(), '_', ':');
      const auto r = g_randomAddress.find("/org/bluez/" + id);
      links_[id] = std::make_unique<AttLink>(address, r != g_randomAddress.end() && r->second);
    }
  }
  // The station's held link, waited for while it's still coming up (just after a scan: the auto-on at start).
  // Not up in 30 s: dropped, so the library's own connection doesn't collide with its attempt (it's opened
  // again on the next scan).
  AttLink* Link(const Station& s) {
    const auto it = links_.find(s.id);
    if (it == links_.end()) return nullptr;
    for (int i = 0; i < 300 && !it->second->Up(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (it->second->Up()) return it->second.get();
    Log("warn", (s.serial.empty() ? s.name : s.serial) + ": no Bluetooth link yet; trying the slow way");
    links_.erase(it);
    return nullptr;
  }
#endif
  Clock::time_point adapterCheck_{}, scanDue_{}, nextStatus_{};
};

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  Lib lib;
  std::string error;
  const bool once = argc >= 3 && !std::strcmp(argv[1], "--once");
  if (!lib.Open(&error)) {
    if (once) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
    // Told once, then kept: the driver shows why there's no base station management.
    Emit({{"type", "status"}, {"library", false}, {"adapter", false}, {"adapterInfo", ""}, {"error", error},
          {"scanning", false}, {"scanned", false}, {"stations", json::array()}});
    std::string line;
    while (std::getline(std::cin, line)) {}
    return 0;
  }
  Manager m(lib);
  if (once) return m.Once(argv[2], std::vector<std::string>(argv + 3, argv + argc));
  std::thread(ReadInput).detach();
  while (m.Step()) {}
  m.Status();
  // The library's runtime threads: not torn down (ShayBox's own advice), the process just ends.
  std::fflush(stdout);
  std::_Exit(0);
}
