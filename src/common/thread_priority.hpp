// Raising the calling thread's priority, as far as the system allows without asking anyone: a game loading
// every core must not delay the reads and the filters, which a pose a few ms late shows as judder.
//
// Realtime (the USB reads: short bursts, then a sleep or a read that waits): Windows time-critical; Linux
// SCHED_FIFO, or through RealtimeKit when the limits don't allow it, or a negative nice. High (the decoding
// and the filters, which can run long): Windows highest; Linux a negative nice, or RealtimeKit's.
// LH_NO_THREAD_PRIORITY=1: left as it is.
#pragma once

#include <string>

namespace lh {

enum class ThreadPriority { High, Realtime };

// What it got, for the log ("realtime (SCHED_FIFO 10)", "nice -10", "default: ...").
std::string RaiseThreadPriority(ThreadPriority want);

}  // namespace lh
