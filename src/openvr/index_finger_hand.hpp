#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace lh::openvr {

// OpenVR bones 1..25, excluding the root and auxiliary transforms.
using HandJointPositions = std::array<std::array<float, 3>, 25>;
struct IndexHandSample {
  HandJointPositions joints;
  uint32_t deviceIndex;
  std::array<double, 4> headFromRoot;
  std::optional<std::array<double, 4>> rawFromRoot;
};
using IndexHandSamples = std::map<std::string, IndexHandSample>;

class IndexHandWatch {
 public:
  static constexpr double kLeaseSeconds = 1.75;
  static constexpr double kSampleInterval = 0.05;
  static constexpr double kMaxSampleAge = 0.20;

  bool HasWatchers() const { return !watchers_.empty(); }

  bool Active(double now) {
    std::erase_if(watchers_, [=](const Watcher& watcher) { return watcher.until <= now; });
    return HasWatchers();
  }

  void Update(uint64_t client, double now, bool active) {
    Active(now);
    const auto it = std::find_if(watchers_.begin(), watchers_.end(), [=](const Watcher& watcher) { return watcher.client == client; });
    if (it != watchers_.end()) {
      if (active) it->until = now + kLeaseSeconds;
      else watchers_.erase(it);
    } else if (active && watchers_.size() < kMaxWatchers) {
      watchers_.push_back({client, now + kLeaseSeconds});
    }
  }

 private:
  static constexpr size_t kMaxWatchers = 8;
  struct Watcher { uint64_t client; double until; };
  std::vector<Watcher> watchers_;
};

}  // namespace lh::openvr
