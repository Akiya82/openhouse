#include "base_station_service.hpp"

#include <chrono>
#include <filesystem>
#include <vector>

#include "platform/platform.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace lh::openvr {

namespace {
#ifdef _WIN32
constexpr const char* kExe = "openhouse-basestations.exe";
#else
constexpr const char* kExe = "openhouse-basestations";
#endif
// Installed in the data directory (with the overlay); OPENHOUSE_BASESTATIONS points at another one.
std::string HelperPath() {
  const std::string o = lh::platform::Env("OPENHOUSE_BASESTATIONS");
  return !o.empty() ? o : lh::platform::DataDirectory() + "/" + kExe;
}
}  // namespace

BaseStationService::~BaseStationService() { Stop(""); }

void BaseStationService::Tick(double now) {
  if (stopped_ || running_) return;
  if (reader_.joinable()) reader_.join();   // the last one's reader, done
  if (now < nextStart_) return;
  if (!Spawn()) {
    nextStart_ = now + 60;
    return;
  }
  // backed off when it keeps dying: 5 s, then up to 5 min
  nextStart_ = now + backoff_;
  backoff_ = std::min(backoff_ * 2, 300.0);
  std::lock_guard l(mutex_);
  if (!config_.empty()) {
    const std::string line = config_.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
#ifdef _WIN32
    DWORD n = 0;
    WriteFile(in_, line.data(), DWORD(line.size()), &n, nullptr);
#else
    [[maybe_unused]] const auto n = write(in_, line.data(), line.size());
#endif
  }
}

void BaseStationService::Send(const nlohmann::json& j) {
  if (!running_) return;
  const std::string line = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
  std::lock_guard l(mutex_);
#ifdef _WIN32
  DWORD n = 0;
  if (in_) WriteFile(in_, line.data(), DWORD(line.size()), &n, nullptr);
#else
  if (in_ >= 0) [[maybe_unused]] const auto n = write(in_, line.data(), line.size());
#endif
}

void BaseStationService::SetConfig(const nlohmann::json& config) {
  {
    std::lock_guard l(mutex_);
    config_ = config;
    config_["cmd"] = "config";
  }
  nlohmann::json c = config;
  c["cmd"] = "config";
  Send(c);
}

nlohmann::json BaseStationService::Status() const {
  std::lock_guard l(mutex_);
  nlohmann::json s = status_;
  s["running"] = running_.load();
  return s;
}

void BaseStationService::Stop(const std::string& state) {
  if (stopped_) return;
  stopped_ = true;
  if (running_) Send({{"cmd", "exit"}, {"state", state}});
  // Its stdin closed: it ends after the exit (or at once without one). Not waited for, not killed.
  {
    std::lock_guard l(mutex_);
#ifdef _WIN32
    if (in_) { CloseHandle(in_); in_ = nullptr; }
#else
    if (in_ >= 0) { close(in_); in_ = -1; }
#endif
  }
  // The helper closes its stdout when it takes the exit (and when it ends): the reader is done within moments.
  // Not detached: a thread left running in an unloaded driver crashes the host.
  if (reader_.joinable()) {
    for (int i = 0; i < 40 && running_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (running_) {
      quit_ = true;   // a helper that hangs: the reader stops anyway
#ifdef _WIN32
      if (readerThread_) CancelSynchronousIo(readerThread_);
#endif
    }
    reader_.join();
  }
}

bool BaseStationService::Spawn() {
  const std::string exe = HelperPath();
  std::error_code ec;
  if (!std::filesystem::exists(lh::platform::FsPath(exe), ec)) {
    if (!missingLogged_) log_(1, "base station management unavailable: " + exe + " is missing");
    missingLogged_ = true;
    std::lock_guard l(mutex_);
    status_ = {{"library", false}, {"adapter", false}, {"error", "openhouse-basestations is missing (reinstall openhouse)"}};
    return false;
  }
#ifdef _WIN32
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr;
  if (!CreatePipe(&inRead, &inWrite, &sa, 0)) return false;
  if (!CreatePipe(&outRead, &outWrite, &sa, 0)) { CloseHandle(inRead); CloseHandle(inWrite); return false; }
  SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si{sizeof si};
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = inRead;
  si.hStdOutput = outWrite;
  si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  PROCESS_INFORMATION pi{};
  const std::filesystem::path path = lh::platform::FsPath(exe);
  std::wstring cmd = L"\"" + path.wstring() + L"\"";
  bool ok = false;
  // Out of SteamVR's job when it allows it: it turns the stations off after vrserver has gone.
  for (DWORD flags : {DWORD(CREATE_BREAKAWAY_FROM_JOB | CREATE_NO_WINDOW), DWORD(CREATE_NO_WINDOW)})
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, flags, nullptr, path.parent_path().c_str(), &si, &pi)) { ok = true; break; }
  CloseHandle(inRead);
  CloseHandle(outWrite);
  if (!ok) { CloseHandle(inWrite); CloseHandle(outRead); return false; }
  CloseHandle(pi.hThread);
  if (process_) CloseHandle(process_);
  process_ = pi.hProcess;
  in_ = inWrite;
  out_ = outRead;
#else
  int inPipe[2], outPipe[2];
  if (pipe2(inPipe, O_CLOEXEC) != 0) return false;
  if (pipe2(outPipe, O_CLOEXEC) != 0) { close(inPipe[0]); close(inPipe[1]); return false; }
  posix_spawn_file_actions_t files;
  posix_spawn_file_actions_init(&files);
  posix_spawn_file_actions_adddup2(&files, inPipe[0], 0);
  posix_spawn_file_actions_adddup2(&files, outPipe[1], 1);
  posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);   // not taken down with the host's process group
  std::string a0 = exe;
  char* argv[] = {a0.data(), nullptr};
  pid_t pid = 0;
  const bool ok = posix_spawn(&pid, argv[0], &files, &attr, argv, environ) == 0;
  posix_spawnattr_destroy(&attr);
  posix_spawn_file_actions_destroy(&files);
  close(inPipe[0]);
  close(outPipe[1]);
  if (!ok) { close(inPipe[1]); close(outPipe[0]); return false; }
  // A write to a helper that died mustn't kill the host with SIGPIPE.
  signal(SIGPIPE, SIG_IGN);
  pid_ = pid;
  in_ = inPipe[1];
  out_ = outPipe[0];
#endif
  running_ = true;
  reader_ = std::thread([this] { ReadLoop(); });
  return true;
}

void BaseStationService::ReadLoop() {
#ifdef _WIN32
  // its own Win32 handle, for a cancel of a read that hangs (std::thread's isn't one under MinGW)
  HANDLE self = nullptr;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE, DUPLICATE_SAME_ACCESS);
  readerThread_ = self;
#endif
  std::string buffer;
  char chunk[4096];
  while (true) {
#ifdef _WIN32
    DWORD n = 0;
    if (!ReadFile(out_, chunk, sizeof chunk, &n, nullptr) || n == 0) break;
#else
    pollfd p{out_, POLLIN, 0};
    const int ready = poll(&p, 1, 200);
    if (quit_) break;
    if (ready <= 0) continue;
    const ssize_t n = read(out_, chunk, sizeof chunk);
    if (n <= 0) break;
#endif
    buffer.append(chunk, size_t(n));
    for (size_t nl; (nl = buffer.find('\n')) != std::string::npos;) {
      const std::string line = buffer.substr(0, nl);
      buffer.erase(0, nl + 1);
      const auto j = nlohmann::json::parse(line, nullptr, false);
      if (!j.is_object()) continue;
      const std::string type = j.value("type", std::string());
      if (type == "status") {
        std::lock_guard l(mutex_);
        status_ = j;
        if (j.value("adapter", false)) backoff_ = 5;   // a helper that got this far isn't crash-looping
      } else if (type == "log") {
        const std::string level = j.value("level", std::string("info"));
        if (!stopped_) log_(level == "error" ? 2 : level == "warn" ? 1 : 0, "base stations: " + j.value("text", std::string()));
      }
    }
  }
  Closed();
}

void BaseStationService::Closed() {
  bool died = false;
  {
    std::lock_guard l(mutex_);
#ifdef _WIN32
    if (readerThread_) { CloseHandle(readerThread_); readerThread_ = nullptr; }
    if (out_) { CloseHandle(out_); out_ = nullptr; }
    if (in_) { CloseHandle(in_); in_ = nullptr; }
    DWORD code = 0;
    if (process_ && GetExitCodeProcess(process_, &code)) died = code != 0 && code != STILL_ACTIVE;
#else
    if (out_ >= 0) { close(out_); out_ = -1; }
    if (in_ >= 0) { close(in_); in_ = -1; }
    int status = 0;
    // Stopping: the helper still has the stations to turn off; it isn't waited for.
    if (pid_ > 0 && waitpid(pid_, &status, stopped_ ? WNOHANG : 0) == pid_) died = !WIFEXITED(status) || WEXITSTATUS(status) != 0;
    pid_ = 0;
#endif
    status_["error"] = stopped_ ? "" : "Base station helper stopped; starting it again";
  }
  running_ = false;
  if (!stopped_) {
    ++deaths_;
    log_(died ? 2 : 1, std::string("base station helper ") + (died ? "crashed" : "exited") + "; started again in a while");
  }
}

}  // namespace lh::openvr
