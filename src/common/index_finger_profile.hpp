#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

namespace lh {

// Index, middle, ring, pinky. Thresholds use the controller's 0..255 units.
using IndexFingerThresholds = std::array<std::array<int, 2>, 4>;
using IndexFingerSignals = std::array<double, 4>;
using IndexFingerSeparation = std::array<IndexFingerSignals, 4>;  // [recipient][source]
inline constexpr IndexFingerThresholds kDefaultIndexFingerThresholds{{{0,255}, {0,255}, {0,255}, {0,255}}};
inline constexpr double kMaxIndexFingerLeakage = 0.60;

struct IndexFingerProfile {
  IndexFingerThresholds thresholds = kDefaultIndexFingerThresholds;
  std::optional<IndexFingerSeparation> separation;

  bool operator==(const IndexFingerProfile&) const = default;
};

inline double NormalizeIndexFinger(double value, const std::array<int, 2>& range) {
  if (range[1] <= range[0]) return 0.0;
  return std::clamp((value * 255 - range[0]) / (range[1] - range[0]), 0.0, 1.0);
}

inline double IndexFingerLeakageAdjustment(double target, double source, double gain) {
  const auto smooth = [](double x) {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
  };
  const double predicted = gain * source;
  const double active = smooth((source - 0.10) / 0.15);
  const double dominance = smooth((source - target - 0.10) / 0.22);
  const double withinLeakage = 1 - smooth((target - predicted - 0.025) / 0.10);
  const double belowGrip = 1 - smooth((target - 0.75) / 0.20);
  return predicted * active * dominance * withinLeakage * belowGrip;
}

inline IndexFingerSignals ApplyIndexFingerProfile(const IndexFingerSignals& input, const IndexFingerProfile& profile) {
  IndexFingerSignals response{};
  for (std::size_t finger = 0; finger < response.size(); ++finger)
    response[finger] = NormalizeIndexFinger(input[finger], profile.thresholds[finger]);
  if (!profile.separation) return response;

  // Use one unchanged frame. Taking the largest supported correction prevents
  // over-subtraction when multiple source fingers produce similar evidence.
  auto corrected = response;
  for (std::size_t target = 0; target < response.size(); ++target) {
    double adjustment = 0;
    for (std::size_t source = 0; source < response.size(); ++source) {
      const double gain = (*profile.separation)[target][source];
      if (gain > 0) adjustment = std::max(adjustment, IndexFingerLeakageAdjustment(response[target], response[source], gain));
    }
    corrected[target] = std::max(0.0, response[target] - adjustment);
  }
  return corrected;
}

}  // namespace lh
