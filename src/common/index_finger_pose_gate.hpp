#pragma once

#include "index_finger_separation_fit.hpp"

#include <cstdint>

namespace lh {

enum class IndexFingerPoseKind { Open, Moderate, Firm, Joint, Grip, Directed };
enum class IndexFingerPoseStatus { WaitingForPose, Settling, Recording, Complete };
enum class IndexFingerPoseIssue { None, OtherFinger, CombinedGrip, RelativeBend, Unreachable };
enum class IndexFingerPoseInterruption { None, SignalLost, WindowHidden, TriggerPressed, PoseChanged, Motion };

struct IndexFingerSignalRange {
  int low, high;
};

struct IndexFingerPoseFeedback {
  std::array<std::optional<IndexFingerSignalRange>, 4> targets{};
  bool ready = false;
  IndexFingerPoseIssue issue = IndexFingerPoseIssue::None;
};

struct IndexFingerPoseRequest {
  IndexFingerPoseKind kind = IndexFingerPoseKind::Open;
  IndexFingerThresholds thresholds = kDefaultIndexFingerThresholds;
  std::optional<IndexFingerHold> baseline, moderate, firm, joint;
  int source = -1;
  int target = -1;
};

inline IndexFingerPoseFeedback DescribeIndexFingerPose(const IndexFingerPoseRequest& request, const std::array<int, 4>& raw) {
  IndexFingerPoseFeedback feedback;
  const auto target = [&](std::size_t finger, double low, double high) {
    const auto& bounds = request.thresholds[finger];
    if (low > high || low > 1 || high < 0 || bounds[0] >= bounds[1]) {
      feedback.issue = IndexFingerPoseIssue::Unreachable;
      return;
    }
    const int span = bounds[1] - bounds[0];
    const int minRaw = low <= 0 ? 0 : int(std::ceil(bounds[0] + span * low - 1e-8));
    const int maxRaw = high >= 1 ? 255 : int(std::floor(bounds[0] + span * high + 1e-8));
    if (minRaw > maxRaw) {
      feedback.issue = IndexFingerPoseIssue::Unreachable;
      return;
    }
    feedback.targets[finger] = IndexFingerSignalRange{minRaw, maxRaw};
  };
  const auto inRanges = [&] {
    if (feedback.issue != IndexFingerPoseIssue::None) return false;
    for (std::size_t finger = 0; finger < raw.size(); ++finger) {
      const auto& range = feedback.targets[finger];
      if (range && (raw[finger] < range->low || raw[finger] > range->high)) return false;
    }
    return true;
  };
  const auto normalized = [&](const std::array<int, 4>& sample, std::size_t finger) {
    return NormalizeIndexFinger(sample[finger] / 255.0, request.thresholds[finger]);
  };
  if (request.kind == IndexFingerPoseKind::Open) {
    for (std::size_t finger = 0; finger < raw.size(); ++finger) target(finger, 0, 0.12);
    feedback.ready = inRanges();
    return feedback;
  }
  if (!request.baseline) {
    feedback.issue = IndexFingerPoseIssue::Unreachable;
    return feedback;
  }

  const auto open = [&](std::size_t finger) {
    return normalized(request.baseline->center, finger);
  };
  if (request.kind == IndexFingerPoseKind::Joint || request.kind == IndexFingerPoseKind::Grip) {
    double rise = 0;
    bool nearFull = true;
    for (std::size_t finger = 0; finger < raw.size(); ++finger) {
      const double response = normalized(raw, finger);
      if (request.kind == IndexFingerPoseKind::Joint) {
        // The automatic transition needs a distinct halfway pose before the full grip.
        target(finger, open(finger) + 0.16, 0.75);
      } else {
        const double half = request.joint ? normalized(request.joint->center, finger) : 0;
        target(finger, std::max(0.45, half - 0.07), 1);
        rise += response - half;
        nearFull = nearFull && response >= 0.80;
      }
    }
    if (inRanges() && request.kind == IndexFingerPoseKind::Grip && request.joint && !nearFull && rise < 0.32)
      feedback.issue = IndexFingerPoseIssue::CombinedGrip;
    feedback.ready = inRanges();
    return feedback;
  }

  if (request.source < 0 || request.source >= int(raw.size())) {
    feedback.issue = IndexFingerPoseIssue::Unreachable;
    return feedback;
  }
  const auto source = std::size_t(request.source);
  const double lead = normalized(raw, source);
  const double sourceLow = open(source) + 0.23;
  const double movement = lead - open(source);
  if (request.kind == IndexFingerPoseKind::Moderate || request.kind == IndexFingerPoseKind::Firm) {
    if (request.kind == IndexFingerPoseKind::Moderate) {
      const double high = request.firm ? std::min(0.84, normalized(request.firm->center, source) - 0.11) : 0.84;
      target(source, sourceLow, high);
    } else if (request.moderate) {
      target(source, std::max(sourceLow, normalized(request.moderate->center, source) + 0.11), 1);
    } else {
      feedback.issue = IndexFingerPoseIssue::Unreachable;
    }
    // Let adjacent channels respond during an isolated bend, but don't accept
    // a substantially larger movement on a different finger as the requested pose.
    if (inRanges()) {
      const double limit = std::max(movement + 0.10, 1.25 * movement);
      for (std::size_t finger = 0; finger < raw.size(); ++finger) {
        if (finger != source && normalized(raw, finger) - open(finger) > limit) {
          feedback.issue = IndexFingerPoseIssue::OtherFinger;
          break;
        }
      }
    }
  } else if (request.kind == IndexFingerPoseKind::Directed && request.target >= 0 &&
             request.target < int(raw.size()) && request.target != request.source) {
    const auto follower = std::size_t(request.target);
    const double follow = normalized(raw, follower);
    const double followLow = std::max(0.14, open(follower) + 0.09);
    target(follower, followLow, 0.88);
    if (feedback.issue == IndexFingerPoseIssue::None) {
      // A narrow calibrated span can put the ideal bound between two raw counts.
      const auto followerRange = request.thresholds[follower];
      const double reachableFollow = NormalizeIndexFinger(feedback.targets[follower]->low / 255.0, followerRange);
      const double leadLow = std::max({0.35, sourceLow, reachableFollow + 0.12});
      target(source, leadLow, 1);
      const bool wrongRelativeBend = inRanges() && lead - follow < 0.12 - 1e-8;
      // When one finger has reached its basic range, show the range it
      // permits for the other. Before that, show that other finger's base range.
      if (follow >= followLow - 1e-8 && follow <= 0.88 + 1e-8)
        target(source, std::min(1.0, std::max(leadLow, follow + 0.12)), 1);
      if (lead >= leadLow - 1e-8)
        target(follower, followLow, std::clamp(lead - 0.12, reachableFollow, 0.88));
      if (wrongRelativeBend) feedback.issue = IndexFingerPoseIssue::RelativeBend;
    }
  } else {
    feedback.issue = IndexFingerPoseIssue::Unreachable;
  }
  feedback.ready = inRanges();
  return feedback;
}

inline bool IndexFingerPoseReady(const IndexFingerPoseRequest& request, const std::array<int, 4>& raw) {
  return DescribeIndexFingerPose(request, raw).ready;
}

class IndexFingerPoseGate {
 public:
  IndexFingerPoseStatus Update(const IndexFingerPoseRequest& request, const std::array<int, 4>& raw,
                               uint64_t id, double now, bool triggerPressed) {
    if (status_ == IndexFingerPoseStatus::Complete) return status_;
    const bool gap = last_ && (now < lastAt_ || now - lastAt_ > 0.35);
    if (gap) Suspend(IndexFingerPoseInterruption::SignalLost);
    if (triggerPressed) Interrupt(IndexFingerPoseInterruption::TriggerPressed);
    if (last_ == id) return status_;
    last_ = id;
    lastAt_ = now;
    inputStale_ = false;
    if (triggerPressed || !IndexFingerPoseReady(request, raw)) {
      if (!triggerPressed) Interrupt(IndexFingerPoseInterruption::PoseChanged);
      return status_;
    }
    if (status_ == IndexFingerPoseStatus::WaitingForPose) BeginPlateau(raw, now);
    for (std::size_t finger = 0; finger < raw.size(); ++finger) {
      low_[finger] = std::min(low_[finger], raw[finger]);
      high_[finger] = std::max(high_[finger], raw[finger]);
      const int noise = request.baseline ? request.baseline->noise[finger] : 0;
      if (high_[finger] - low_[finger] > std::clamp(4 * noise + 8, 12, 18)) {
        Interrupt(IndexFingerPoseInterruption::Motion);
        BeginPlateau(raw, now);
        return status_;
      }
    }
    if (status_ == IndexFingerPoseStatus::Settling) {
      if (++stableSamples_ < 3 || now - since_ < 0.45) return status_;
      status_ = IndexFingerPoseStatus::Recording;
      interruption_ = IndexFingerPoseInterruption::None;
      since_ = now;
    }
    if (samples_.size() < 256) samples_.push_back(raw);
    progress_ = float(std::clamp(now - since_, 0.0, 1.0));
    if (now - since_ >= 1.0) {
      if (const auto hold = SummarizeIndexFingerHold(samples_)) {
        hold_ = *hold;
        status_ = IndexFingerPoseStatus::Complete;
      } else {
        Interrupt(IndexFingerPoseInterruption::Motion);
        BeginPlateau(raw, now);
      }
    }
    return status_;
  }

  const IndexFingerHold& Hold() const { return hold_; }
  float Progress() const { return progress_; }
  IndexFingerPoseInterruption Interruption() const { return interruption_; }
  bool InputStale() const { return inputStale_; }

  void Suspend(IndexFingerPoseInterruption reason) {
    if (status_ == IndexFingerPoseStatus::Complete) return;
    interruption_ = reason;
    inputStale_ = true;
    ResetPlateau();
  }

 private:
  void Interrupt(IndexFingerPoseInterruption reason) {
    if (status_ == IndexFingerPoseStatus::Settling || status_ == IndexFingerPoseStatus::Recording)
      interruption_ = reason;
    ResetPlateau();
  }
  void ResetPlateau() {
    status_ = IndexFingerPoseStatus::WaitingForPose;
    samples_.clear();
    progress_ = 0;
  }
  void BeginPlateau(const std::array<int, 4>& raw, double now) {
    ResetPlateau();
    status_ = IndexFingerPoseStatus::Settling;
    low_ = high_ = raw;
    since_ = now;
    stableSamples_ = 0;
  }

  IndexFingerPoseStatus status_ = IndexFingerPoseStatus::WaitingForPose;
  IndexFingerPoseInterruption interruption_ = IndexFingerPoseInterruption::None;
  bool inputStale_ = false;
  std::optional<uint64_t> last_;
  double lastAt_ = 0, since_ = 0;
  unsigned stableSamples_ = 0;
  float progress_ = 0;
  std::array<int, 4> low_{}, high_{};
  std::vector<std::array<int, 4>> samples_;
  IndexFingerHold hold_;
};

}  // namespace lh
