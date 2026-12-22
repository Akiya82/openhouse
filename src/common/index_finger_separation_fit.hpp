#pragma once

#include "index_finger_profile.hpp"

#include <cmath>
#include <vector>

namespace lh {

struct IndexFingerHold {
  std::array<int, 4> center{};
  std::array<int, 4> noise{};
};
inline constexpr std::size_t kIndexFingerSeparationHoldCount = 19;
using IndexFingerSeparationCapture = std::array<IndexFingerHold, kIndexFingerSeparationHoldCount>;

inline std::optional<IndexFingerHold> SummarizeIndexFingerHold(const std::vector<std::array<int, 4>>& samples) {
  if (samples.size() < 5) return std::nullopt;
  IndexFingerHold hold;
  std::vector<int> channel(samples.size());
  for (std::size_t finger = 0; finger < hold.center.size(); ++finger) {
    std::transform(samples.begin(), samples.end(), channel.begin(), [finger](const auto& sample) { return sample[finger]; });
    std::sort(channel.begin(), channel.end());
    if (channel.front() < 0 || channel.back() > 255) return std::nullopt;
    const auto trim = channel.size() / 10;
    if (channel[channel.size() - trim - 1] - channel[trim] > 18) return std::nullopt;
    const int median = channel[channel.size() / 2];
    hold.center[finger] = median;
    for (auto& sample : channel) sample = std::abs(sample - median);
    auto middle = channel.begin() + channel.size() / 2;
    std::nth_element(channel.begin(), middle, channel.end());
    hold.noise[finger] = *middle;
  }
  return hold;
}

inline IndexFingerSeparation FitIndexFingerSeparation(const IndexFingerSeparationCapture& holds,
                                                      const IndexFingerThresholds& thresholds) {
  const auto response = [&](std::size_t hold, std::size_t finger) {
    return NormalizeIndexFinger(holds[hold].center[finger] / 255.0, thresholds[finger]);
  };
  IndexFingerSeparation separation{};
  for (std::size_t source = 0; source < separation.size(); ++source) {
    // Two levels, each with a fit hold and an independent repeat.
    const std::size_t first = 1 + source * 4;
    if (std::min(response(first + 2, source), response(first + 3, source)) -
        std::max(response(first, source), response(first + 1, source)) < 0.10) continue;
    for (std::size_t target = 0; target < separation.size(); ++target) {
      if (target == source || response(0, source) > 0.12 || response(0, target) > 0.12) continue;
      const auto fraction = [&](std::size_t step) {
        const double lead = response(step, source) - response(0, source);
        const double bleed = response(step, target) - response(0, target);
        const int noise = std::max(holds[0].noise[target], holds[step].noise[target]);
        const int rise = holds[step].center[target] - holds[0].center[target];
        if (lead < 0.22 || bleed < 0.035 || rise < std::max(4, 3 * noise)) return 0.0;
        return bleed / lead;
      };
      const double low = fraction(first), high = fraction(first + 2);
      const double lowRepeat = fraction(first + 1), highRepeat = fraction(first + 3);
      const double gain = std::min(low, high);
      if (gain < 0.06 || std::max({low, high, lowRepeat, highRepeat}) > kMaxIndexFingerLeakage ||
          std::abs(low - lowRepeat) > 0.09 || std::abs(high - highRepeat) > 0.09 ||
          std::abs(low - high) > 0.14 || lowRepeat < 0.06 || highRepeat < 0.06) continue;

      const auto adjustment = [&](std::size_t step) {
        return IndexFingerLeakageAdjustment(response(step, target), response(step, source), gain);
      };
      const auto improvesRepeat = [&](std::size_t step) {
        const double bleed = response(step, target) - response(0, target);
        const double corrected = std::max(0.0, response(step, target) - adjustment(step));
        return std::abs(corrected - response(0, target)) <= bleed - std::max(0.02, 0.18 * bleed);
      };
      if (!improvesRepeat(first + 1) || !improvesRepeat(first + 3)) continue;

      // Disallow a correction that would eat into the user's measured joint
      // motions, including an ordinary full grip before channel clipping.
      constexpr std::size_t joint = 17, grip = 18;
      if (response(joint, source) < 0.16 || response(joint, target) < 0.16 ||
          response(grip, source) < 0.45 || response(grip, target) < 0.45 ||
          adjustment(joint) > 0.035 || adjustment(grip) > 0.025) continue;
      separation[target][source] = gain;
    }
  }
  return separation;
}

enum class IndexFingerSeparationCheck { Retry, Keep, Disable };

inline IndexFingerSeparationCheck CheckIndexFingerSeparation(const IndexFingerHold& hold,
                                                             const IndexFingerThresholds& thresholds,
                                                             std::size_t target, std::size_t source, double gain) {
  const double lead = NormalizeIndexFinger(hold.center[source] / 255.0, thresholds[source]);
  const double follow = NormalizeIndexFinger(hold.center[target] / 255.0, thresholds[target]);
  if (lead < 0.35 || follow < 0.14 || lead - follow < 0.12)
    return IndexFingerSeparationCheck::Retry;

  // Both fingers are intentionally bent in this confirmation. A channel that
  // cannot distinguish the gesture from leakage keeps its uncorrected response.
  return IndexFingerLeakageAdjustment(follow, lead, gain) <= 0.04
             ? IndexFingerSeparationCheck::Keep
             : IndexFingerSeparationCheck::Disable;
}

}  // namespace lh
