#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "common/index_finger_profile.hpp"

namespace lh::openvr {

using IndexFingerProfiles = std::map<std::string, IndexFingerProfile>;

// One overlay owns the preview of a controller until it cancels or stops renewing.
class IndexFingerPreview {
 public:
  static constexpr double kLeaseSeconds = 1.75;

  void Update(uint64_t owner, double now, std::optional<IndexFingerProfile> profile) {
    if (Current(now) && owner != owner_) return;
    profile_ = profile;
    owner_ = owner;
    until_ = now + kLeaseSeconds;
  }

  bool HasProfile() const { return profile_.has_value(); }
  const IndexFingerProfile* Current(double now) {
    if (profile_ && now >= until_) profile_.reset();
    return profile_ ? &*profile_ : nullptr;
  }
  void Clear() { profile_.reset(); }

 private:
  std::optional<IndexFingerProfile> profile_;
  uint64_t owner_ = 0;
  double until_ = 0;
};

}  // namespace lh::openvr
