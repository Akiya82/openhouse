// Covered legs (#219): a covered knee or foot tracker swings with its leg around the joint above it.
#pragma once

#include <Eigen/Geometry>
#include <cmath>
#include <map>
#include <nlohmann/json.hpp>
#include <string>

#include "lh/session.hpp"

namespace lh::runtime {

// Where a covered tracker at p0 (rotation R0) is now: carried by its pivot (pivot0 -> pivotNow) and
// turned about it by the tracker's own rotation since (Rnow), at most maxMove from p0 (against gyro drift).
inline Eigen::Vector3d CoveredLegPosition(const Eigen::Vector3d& p0, const Eigen::Vector3d& pivot0, const Eigen::Vector3d& pivotNow,
                                          const Eigen::Matrix3d& R0, const Eigen::Matrix3d& Rnow, double maxMove = 0.65) {
  const Eigen::Vector3d p = pivotNow + Rnow * R0.transpose() * (p0 - pivot0), move = p - p0;
  return move.norm() > maxMove ? Eigen::Vector3d(p0 + move.normalized() * maxMove) : p;
}

// A covered foot under its knee tracker (phase 4): at its covered height y0 and its distance L from the knee, in
// the direction the unclamped swing put it (the knee is real, not drift, and L keeps the foot near it). Raising the
// knee slides the foot towards the hip, and pointing the foot (the ankle) no longer swings it. Out of reach
// (|h| >= L), or right under the knee: the fallback, CoveredLegPosition's clamped estimate.
inline Eigen::Vector3d CoveredFootOnFloor(const Eigen::Vector3d& swing, const Eigen::Vector3d& fallback, const Eigen::Vector3d& knee,
                                          double y0, double L) {
  const double h = knee.y() - y0;
  Eigen::Vector3d out(swing.x() - knee.x(), 0, swing.z() - knee.z());
  if (std::abs(h) >= L || out.norm() < 1e-6) return fallback;
  out = knee + out.normalized() * std::sqrt(L * L - h * h);
  out.y() = y0;
  return out;
}

// What a covered knee or foot swings around: a knee around the waist; a foot around its knee tracker, else an
// estimated knee on the line to the waist. A pivot is usable lit, or held and moved itself; a held one that
// nothing moves would only pass its drift on. None: the plain hold, and the pickup cleared, so a pivot that comes
// back is picked up late, from the pose then, without a jump. A different pivot is picked up afresh the same way.
enum class CoveredPivot { None, Waist, EstimatedKnee, Knee };
struct PivotCandidate {
  bool live = false, held = false, moved = false;
  bool Usable() const { return live && (!held || moved); }
};
inline CoveredPivot CoveredPivotChoice(BodyRole role, const PivotCandidate& waist, const PivotCandidate& knee) {
  const bool foot = role == BodyRole::LeftFoot || role == BodyRole::RightFoot;
  if (foot && knee.Usable()) return CoveredPivot::Knee;
  if (!waist.Usable()) return CoveredPivot::None;
  return foot ? CoveredPivot::EstimatedKnee : CoveredPivot::Waist;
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
