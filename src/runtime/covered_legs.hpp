// Covered body (#219): a covered tracker (or controller) swings with its body part around the joint above it.
#pragma once

#include <Eigen/Geometry>
#include <algorithm>
#include <cmath>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>

#include "lh/session.hpp"

namespace lh::runtime {

inline Eigen::Isometry3d IsometryFromPose(const Pose& p) {
  return Eigen::Isometry3d(Eigen::Translation3d(p.position[0], p.position[1], p.position[2]) *
                           Eigen::Quaterniond(p.orientation[0], p.orientation[1], p.orientation[2], p.orientation[3]).normalized());
}

// Where a covered tracker at p0 (rotation R0) is now: carried by its pivot (pivot0 -> pivotNow) and
// turned about it by the tracker's own rotation since (Rnow). Its own swing about the pivot moves it at most
// maxMove (against gyro drift); the pivot's carry is not capped.
inline Eigen::Vector3d CoveredLegPosition(const Eigen::Vector3d& p0, const Eigen::Vector3d& pivot0, const Eigen::Vector3d& pivotNow,
                                          const Eigen::Matrix3d& R0, const Eigen::Matrix3d& Rnow, double maxMove = 0.65) {
  const Eigen::Vector3d start = p0 + (pivotNow - pivot0), p = pivotNow + Rnow * R0.transpose() * (p0 - pivot0), move = p - start;
  return move.norm() > maxMove ? Eigen::Vector3d(start + move.normalized() * maxMove) : p;
}

// A pivot c0, fixed to its reference device's pose ref0 at pickup, with the reference now at refNow: rigidly (a point
// on the chest tracker turns with it), else carried by the reference's translation only (a tracker's own joint).
inline Eigen::Vector3d CarriedPoint(const Eigen::Vector3d& c0, const Eigen::Isometry3d& ref0, const Eigen::Isometry3d& refNow, bool rigid) {
  return rigid ? Eigen::Vector3d(refNow * (ref0.inverse() * c0)) : Eigen::Vector3d(c0 + (refNow.translation() - ref0.translation()));
}

// A shoulder's offset from the neck base at 1.75 m tall: to the side, down, and forward (along down x left).
struct ShoulderSize {
  double side, down, forward;
};
// Under a head (no chest tracker in use): an adult guess. Under a chest tracker: fitted from one user's recording
// (#219 phase 7), behind the neck base along the neck-to-chest line, which leans forward.
inline constexpr ShoulderSize kHeadShoulder{0.175, 0.08, 0}, kChestShoulder{0.1575, 0.1455, -0.075};

// A shoulder, `size` from the neck base, times scale (the body height over 1.75 m). down and forward need not be unit
// or perpendicular (a chest tracker's mounting normal isn't); forward x down points left.
inline Eigen::Vector3d ShoulderPoint(const Eigen::Vector3d& neckBase, const Eigen::Vector3d& down, const Eigen::Vector3d& forward, bool left,
                                     double scale = 1, const ShoulderSize& size = kHeadShoulder) {
  const Eigen::Vector3d d = down.normalized(), l = forward.cross(d).normalized();
  return neckBase + scale * ((left ? size.side : -size.side) * l + size.down * d + size.forward * d.cross(l));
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

// What a covered device swings around. The shoulder hangs off the head's neck, so it needs the headset.
// A pivot is usable lit, or held and moved itself; a held one that nothing moves would only pass its drift on.
// None: the plain hold, and the pickup cleared, so a pivot that comes back is picked up late, from the pose then,
// without a jump. A different pivot is picked up afresh the same way (PickupStale).
enum class CoveredPivot { None, Head, LowerBack, Waist, EstimatedKnee, Knee, ChestShoulder, HeadShoulder, Elbow, ChestElbow, HeadElbow };
struct PivotCandidate {
  bool live = false, held = false, moved = false;
  bool Usable() const { return live && (!held || moved); }
};
// The candidates around one device: knee and elbow are its own side's. The headset is never held.
struct PivotCandidates {
  PivotCandidate head, chest, waist, knee, elbow;
};
inline CoveredPivot CoveredPivotChoice(BodyRole role, const PivotCandidates& c, bool controller = false) {
  using R = BodyRole;
  using P = CoveredPivot;
  switch (role) {
    case R::Chest: return c.head.Usable() ? P::Head : P::None;
    case R::Waist: return c.chest.Usable() ? P::LowerBack : P::None;
    case R::LeftKnee: case R::RightKnee: return c.waist.Usable() ? P::Waist : P::None;
    case R::LeftFoot: case R::RightFoot: return c.knee.Usable() ? P::Knee : c.waist.Usable() ? P::EstimatedKnee : P::None;
    case R::LeftElbow: case R::RightElbow: return !c.head.Usable() ? P::None : c.chest.Usable() ? P::ChestShoulder : P::HeadShoulder;
    case R::LeftHand: case R::RightHand:
      if (c.elbow.Usable()) return P::Elbow;
      return !controller || !c.head.Usable() ? P::None : c.chest.Usable() ? P::ChestElbow : P::HeadElbow;
    default: return P::None;
  }
}
// The pickup is stale when the reference device or the role changes: together they decide the pivot's kind and side
// (the headset and the chest tracker each carry several).
inline bool PickupStale(const std::string& storedRef, BodyRole storedRole, const std::string& ref, BodyRole role) {
  return storedRef != ref || storedRole != role;
}
inline bool ArmRole(BodyRole role) { return role >= BodyRole::LeftElbow; }
inline bool LeftRole(BodyRole role) {
  return role == BodyRole::LeftKnee || role == BodyRole::LeftFoot || role == BodyRole::LeftElbow || role == BodyRole::LeftHand;
}

// SteamVR's settings "trackers" value ("TrackerRole_LeftFoot").
inline BodyRole SteamVRTrackerRole(const std::string& role) {
  static const std::map<std::string, BodyRole> kRoles = {
      {"TrackerRole_Waist", BodyRole::Waist},         {"TrackerRole_LeftKnee", BodyRole::LeftKnee},
      {"TrackerRole_RightKnee", BodyRole::RightKnee}, {"TrackerRole_LeftFoot", BodyRole::LeftFoot},
      {"TrackerRole_RightFoot", BodyRole::RightFoot}, {"TrackerRole_LeftAnkle", BodyRole::LeftFoot},
      {"TrackerRole_RightAnkle", BodyRole::RightFoot}, {"TrackerRole_Chest", BodyRole::Chest},
      {"TrackerRole_LeftElbow", BodyRole::LeftElbow}, {"TrackerRole_RightElbow", BodyRole::RightElbow},
      {"TrackerRole_LeftWrist", BodyRole::LeftHand},  {"TrackerRole_RightWrist", BodyRole::RightHand}};
  const auto it = kRoles.find(role);
  return it == kRoles.end() ? BodyRole::None : it->second;
}

inline const char* BodyRoleName(BodyRole role) {
  static const char* const kNames[] = {"none",      "waist",      "left knee",   "right knee", "left foot", "right foot",
                                       "chest",     "left elbow", "right elbow", "left hand",  "right hand"};
  return kNames[int(role)];
}
// tracker_roles.json's values: a BodyRoleName, else None.
inline BodyRole BodyRoleFromName(const std::string& name) {
  for (int r = int(BodyRole::Waist); r <= int(BodyRole::RightHand); ++r)
    if (name == BodyRoleName(BodyRole(r))) return BodyRole(r);
  return BodyRole::None;
}

// Two connected trackers with one role (from earlier assignments): one of them gets it. A role from
// tracker_roles.json (fromFile) beats one from SteamVR or Standable; then the role's owner keeps it while
// it's connected with it; else, run every second, the first one connected (ties: the lower serial).
// owners (role -> serial) carries over between calls. Each loser gets None and is listed with the winner.
struct BodyRoleCandidate {
  BodyRole role = BodyRole::None;
  bool fromFile = false;
};
struct ResolvedBodyRoles {
  std::map<std::string, BodyRole> roles;          // serial -> role, the winners only
  std::map<std::string, std::string> unusedBy;    // a loser's serial -> the winner's
};
inline ResolvedBodyRoles ResolveBodyRoles(const std::map<std::string, BodyRoleCandidate>& present,
                                          std::map<BodyRole, std::string>& owners) {
  std::map<BodyRole, std::set<std::string>> contenders;
  for (const auto& [serial, c] : present)
    if (c.role != BodyRole::None) contenders[c.role].insert(serial);
  ResolvedBodyRoles out;
  std::map<BodyRole, std::string> kept;
  for (auto& [role, serials] : contenders) {
    if (std::any_of(serials.begin(), serials.end(), [&](const auto& s) { return present.at(s).fromFile; }))
      std::erase_if(serials, [&](const auto& s) { return !present.at(s).fromFile; });
    const auto owner = owners.find(role);
    const std::string winner = owner != owners.end() && serials.count(owner->second) ? owner->second : *serials.begin();
    kept[role] = winner;
    out.roles[winner] = role;
  }
  for (const auto& [serial, c] : present)
    if (c.role != BodyRole::None && kept[c.role] != serial) out.unusedBy[serial] = kept[c.role];
  owners = kept;
  return out;
}

// A host headset (Quest through Virtual Desktop, Steam Link, ALVR...) under SteamVR: our devices' raw poses
// are rawFromWorld * worldFromHead, which a tool such as Space Calibrator offsets once more (sc) into the
// headset's space. sc from one of our devices, its raw pose and its session pose; the headset's session pose
// from its raw one.
inline Eigen::Isometry3d SpaceOffset(const Eigen::Isometry3d& rawDevice, const Eigen::Isometry3d& rawFromWorld,
                                     const Eigen::Isometry3d& worldFromHead) {
  return rawDevice * (rawFromWorld * worldFromHead).inverse();
}
inline Eigen::Isometry3d HostHead(const Eigen::Isometry3d& sc, const Eigen::Isometry3d& rawFromWorld, const Eigen::Isometry3d& rawHmd) {
  return (sc * rawFromWorld).inverse() * rawHmd;
}

// Standable's <install>/saves/dm_devices.json: {"LHR-…": {"role": N}}, N = 2 chest, 3 hips, then the left side
// 4-9 and the right 10-15, the same order 6 apart: 4/5 elbow (a recalibration moved one user's left elbow
// tracker from 5 to 4; the right one was 11), 6/12 the controller, 7/13 knee, 9/15 foot.
inline std::map<std::string, BodyRole> StandableRoles(const std::string& text) {
  static const std::map<int, BodyRole> kRoles = {
      {2, BodyRole::Chest},       {3, BodyRole::Waist},       {4, BodyRole::LeftElbow},  {5, BodyRole::LeftElbow},
      {7, BodyRole::LeftKnee},    {9, BodyRole::LeftFoot},    {10, BodyRole::RightElbow}, {11, BodyRole::RightElbow},
      {13, BodyRole::RightKnee},  {15, BodyRole::RightFoot}};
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

// Standable's <install>/saves/settings.json "User Height" (cm), in metres; 0 when missing or implausible.
inline double StandableHeight(const std::string& settingsJson) {
  const auto j = nlohmann::json::parse(settingsJson, nullptr, false);
  if (!j.is_object() || !j.contains("User Height") || !j["User Height"].is_number()) return 0;
  const double cm = j["User Height"].get<double>();
  return cm >= 120 && cm <= 220 ? cm / 100 : 0;
}

}  // namespace lh::runtime
