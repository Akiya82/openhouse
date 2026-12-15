#include "thread_priority.hpp"

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#endif

namespace lh {

#ifndef _WIN32
namespace {
// Low among realtime threads: above every normal one, below the audio servers' and the kernel's own.
constexpr int kFifoPriority = 10;
constexpr int kNice = -10;
// RealtimeKit only serves a process whose realtime threads are cut off at this much CPU without sleeping
// (its RTTimeUSecMax default): a thread stuck in a loop gets SIGXCPU instead of freezing the machine.
constexpr rlim_t kRtTimeUsec = 200000;

pid_t Tid() { return pid_t(syscall(SYS_gettid)); }

// org.freedesktop.RealtimeKit1 over the system bus, through libsystemd's sd-bus when it's there (no link
// dependency: the library is opened when it's needed). method: MakeThreadRealtime (tu) or
// MakeThreadHighPriority (ti).
bool RealtimeKit(const char* method, uint64_t tid, int value, std::string* why) {
  void* lib = dlopen("libsystemd.so.0", RTLD_NOW | RTLD_LOCAL);
  if (!lib) { *why = "no libsystemd"; return false; }
  struct BusError { const char* name; const char* message; int need_free; };
  using Open = int (*)(void**);
  using Call = int (*)(void*, const char*, const char*, const char*, const char*, BusError*, void**, const char*, ...);
  using Unref = void* (*)(void*);
  using ErrorFree = void (*)(BusError*);
  const auto open = reinterpret_cast<Open>(dlsym(lib, "sd_bus_open_system"));
  const auto call = reinterpret_cast<Call>(dlsym(lib, "sd_bus_call_method"));
  const auto unref = reinterpret_cast<Unref>(dlsym(lib, "sd_bus_unref"));
  const auto msgUnref = reinterpret_cast<Unref>(dlsym(lib, "sd_bus_message_unref"));
  const auto errorFree = reinterpret_cast<ErrorFree>(dlsym(lib, "sd_bus_error_free"));
  if (!open || !call || !unref || !msgUnref || !errorFree) { *why = "no sd-bus"; return false; }
  void* bus = nullptr;
  if (open(&bus) < 0 || !bus) { *why = "no system bus"; return false; }
  BusError err{nullptr, nullptr, 0};
  void* reply = nullptr;
  const bool realtime = !std::strcmp(method, "MakeThreadRealtime");
  const int r = realtime ? call(bus, "org.freedesktop.RealtimeKit1", "/org/freedesktop/RealtimeKit1", "org.freedesktop.RealtimeKit1",
                                method, &err, &reply, "tu", tid, uint32_t(value))
                         : call(bus, "org.freedesktop.RealtimeKit1", "/org/freedesktop/RealtimeKit1", "org.freedesktop.RealtimeKit1",
                                method, &err, &reply, "ti", tid, int32_t(value));
  if (r < 0) *why = std::string("RealtimeKit: ") + (err.message ? err.message : err.name ? err.name : std::strerror(-r));
  if (reply) msgUnref(reply);
  errorFree(&err);
  unref(bus);
  return r >= 0;   // the library stays loaded: sd-bus keeps state of its own
}

std::string Nice(int value, const std::string& before) {
  if (setpriority(PRIO_PROCESS, id_t(Tid()), value) == 0) return "nice " + std::to_string(value);
  std::string why;
  if (RealtimeKit("MakeThreadHighPriority", uint64_t(Tid()), value, &why))
    return "nice " + std::to_string(value) + " (RealtimeKit)";
  return "default (" + (before.empty() ? std::string() : before + "; ") + "nice: " + std::strerror(errno) + "; " + why + ")";
}
}  // namespace
#endif

std::string RaiseThreadPriority(ThreadPriority want) {
  const char* off = std::getenv("LH_NO_THREAD_PRIORITY");
  if (off && *off && *off != '0') return "default (LH_NO_THREAD_PRIORITY)";
#ifdef _WIN32
  const int p = want == ThreadPriority::Realtime ? THREAD_PRIORITY_TIME_CRITICAL : THREAD_PRIORITY_HIGHEST;
  if (SetThreadPriority(GetCurrentThread(), p)) return want == ThreadPriority::Realtime ? "time critical" : "highest";
  return "default (SetThreadPriority failed: " + std::to_string(GetLastError()) + ")";
#else
  if (want == ThreadPriority::High) return Nice(kNice, "");
  sched_param sp{};
  sp.sched_priority = kFifoPriority;
  const int direct = pthread_setschedparam(pthread_self(), SCHED_FIFO | SCHED_RESET_ON_FORK, &sp);
  if (direct == 0) return "realtime (SCHED_FIFO " + std::to_string(kFifoPriority) + ")";
  std::string why;
  rlimit rt{};
  if (getrlimit(RLIMIT_RTTIME, &rt) == 0 && (rt.rlim_max == RLIM_INFINITY || rt.rlim_max > kRtTimeUsec)) {
    rt.rlim_cur = rt.rlim_max = kRtTimeUsec;
    setrlimit(RLIMIT_RTTIME, &rt);
  }
  if (RealtimeKit("MakeThreadRealtime", uint64_t(Tid()), kFifoPriority, &why))
    return "realtime (SCHED_FIFO " + std::to_string(kFifoPriority) + ", RealtimeKit)";
  return Nice(kNice, std::string("SCHED_FIFO: ") + std::strerror(direct) + "; " + why);
#endif
}

}  // namespace lh
