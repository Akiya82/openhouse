// Covered legs (#219): a covered knee or foot tracker swings with its leg around the joint above it.
#pragma once

#include <Eigen/Geometry>
#include <map>
#include <nlohmann/json.hpp>
#include <string>

#include "lh/session.hpp"

namespace lh::runtime {

// Where a covered tracker at p0 (rotation R0) is now: carried by its pivot (pivot0 -> pivotNow) and
// turned about it by the tracker's own rotation since (Rnow), at most 0.65 m from p0.
inline Eigen::Vector3d CoveredLegPosition(const Eigen::Vector3d& p0, const Eigen::Vector3d& pivot0, const Eigen::Vector3d& pivotNow,
                                          const Eigen::Matrix3d& R0, const Eigen::Matrix3d& Rnow) {
  constexpr double kMaxMove = 0.65;
  const Eigen::Vector3d p = pivotNow + Rnow * R0.transpose() * (p0 - pivot0), move = p - p0;
  return move.norm() > kMaxMove ? Eigen::Vector3d(p0 + move.normalized() * kMaxMove) : p;
}

// SteamVR's settings "trackers" value ("TrackerRole_LeftFoot").
inline BodyRole SteamVRTrackerRole(const std::string& role) {
  static const std::map<std::string, BodyRole> kRoles = {
      {"TrackerRole_Waist", BodyRole::Waist},         {"TrackerRole_LeftKnee", BodyRole::LeftKnee},
      {"TrackerRole_RightKnee", BodyRole::RightKnee}, {"TrackerRole_LeftFoot", BodyRole::LeftFoot},
      {"TrackerRole_RightFoot", BodyRole::RightFoot}};
  const auto it = kRoles.find(role);
  return it == kRoles.end() ? BodyRole::None : it->second;
}

inline const char* BodyRoleName(BodyRole role) {
  static const char* const kNames[] = {"none", "waist", "left knee", "right knee", "left foot", "right foot"};
  return kNames[int(role)];
}

// Standable's <install>/saves/dm_devices.json: {"LHR-…": {"role": N}}, N = 3 hips, 7/9 left knee/foot,
// 13/15 right (inferred from one user's eight trackers, roles 2-15 in body order).
inline std::map<std::string, BodyRole> StandableRoles(const std::string& text) {
  static const std::map<int, BodyRole> kRoles = {{3, BodyRole::Waist},     {7, BodyRole::LeftKnee},  {9, BodyRole::LeftFoot},
                                                 {13, BodyRole::RightKnee}, {15, BodyRole::RightFoot}};
  std::map<std::string, BodyRole> roles;
  const auto j = nlohmann::json::parse(text, nullptr, false);
  if (!j.is_object()) return {};
  for (const auto& [serial, device] : j.items()) {
    if (!device.contains("role") || !device["role"].is_number_integer()) continue;
    const auto it = kRoles.find(device["role"].get<int>());
    if (it != kRoles.end()) roles[serial] = it->second;
  }
  return roles;
}

}  // namespace lh::runtime
