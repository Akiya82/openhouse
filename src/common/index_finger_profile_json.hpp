#pragma once

#include "index_finger_profile.hpp"

#include <cmath>
#include <nlohmann/json.hpp>

namespace lh {

inline std::optional<IndexFingerThresholds> ParseIndexFingerThresholds(const nlohmann::json& j) {
  IndexFingerThresholds thresholds{};
  if (!j.is_array() || j.size() != thresholds.size()) return std::nullopt;
  for (std::size_t finger = 0; finger < thresholds.size(); ++finger) {
    const auto& pair = j[finger];
    if (!pair.is_array() || pair.size() != 2) return std::nullopt;
    for (std::size_t end = 0; end < 2; ++end) {
      const auto& value = pair[end];
      if (!value.is_number_integer() || value < 0 || value > 255) return std::nullopt;
      thresholds[finger][end] = value.get<int>();
    }
    if (thresholds[finger][0] >= thresholds[finger][1]) return std::nullopt;
  }
  return thresholds;
}

inline std::optional<IndexFingerSeparation> ParseIndexFingerSeparation(const nlohmann::json& j) {
  IndexFingerSeparation matrix{};
  if (!j.is_array() || j.size() != matrix.size()) return std::nullopt;
  for (std::size_t target = 0; target < matrix.size(); ++target) {
    const auto& row = j[target];
    if (!row.is_array() || row.size() != matrix.size()) return std::nullopt;
    for (std::size_t source = 0; source < row.size(); ++source) {
      if (!row[source].is_number()) return std::nullopt;
      const double value = row[source].get<double>();
      if (!std::isfinite(value) || value < 0 || value > kMaxIndexFingerLeakage ||
          (target == source && value != 0)) return std::nullopt;
      matrix[target][source] = value;
    }
  }
  return matrix;
}

inline std::optional<IndexFingerProfile> ParseIndexFingerProfile(const nlohmann::json& j) {
  if (j.is_array()) {
    if (auto thresholds = ParseIndexFingerThresholds(j)) return IndexFingerProfile{*thresholds, std::nullopt};
  } else if (j.is_object() && j.contains("thresholds") && j.contains("separation")) {
    const auto thresholds = ParseIndexFingerThresholds(j["thresholds"]);
    const auto separation = ParseIndexFingerSeparation(j["separation"]);
    if (thresholds && separation)
      return IndexFingerProfile{*thresholds, *separation == IndexFingerSeparation{} ? std::nullopt : separation};
  }
  return std::nullopt;
}

inline nlohmann::json IndexFingerProfileJson(const IndexFingerProfile& profile) {
  if (profile.separation && *profile.separation != IndexFingerSeparation{})
    return {{"thresholds", profile.thresholds}, {"separation", *profile.separation}};
  return nlohmann::json(profile.thresholds);
}

}  // namespace lh
