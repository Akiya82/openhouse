#pragma once

#include "telemetry_client.hpp"

#include <cmath>

namespace openhouse::viewer {

class FingerPreviewPose {
 public:
  using CameraAxes = std::array<std::array<float, 3>, 3>;
  struct HeadsetView {
    CameraAxes controllerInView;
    std::array<double, 4> headFromRoot;
  };

  std::optional<IndexFingers::HandJoints> ToCamera(const IndexFingers::HandJoints& joints,
                                                  const std::optional<std::array<double, 4>>& rawFromRoot,
                                                  bool left, const std::optional<HeadsetView>& view = std::nullopt) {
    if (!palm_) {
      Point across = Subtract(joints[left ? 6 : 21], joints[left ? 21 : 6]);
      Point normal = Cross(across, Subtract(joints[11], joints[0]));
      if (!Normalize(across) || !Normalize(normal)) return std::nullopt;
      palm_ = Palm{across, Cross(normal, across), normal};
    }

    if (rawFromRoot) {
      if (const auto q = UnitRotation(*rawFromRoot)) tracked_ = q;
    }
    if (view) {
      if (const auto root = UnitRotation(view->headFromRoot))
        view_ = RelativeView{view->controllerInView, *root};
    }

    IndexFingers::HandJoints projected;
    for (size_t i = 0; i < joints.size(); ++i) {
      Point point = Subtract(joints[i], joints[0]);
      // Rotate about the middle of the hand. Its place and scale in the panel
      // stay fixed as the controller moves or the fingers close.
      for (size_t axis = 0; axis < point.size(); ++axis) point[axis] -= 0.095f * palm_->up[axis];
      if (view_) {
        const auto& viewAxes = view_->controllerInView;
        const Point controller = Rotate(view_->headFromRoot, point);
        projected[i] = {Dot(controller, viewAxes[0]), Dot(controller, viewAxes[1]), Dot(controller, viewAxes[2])};
      } else if (tracked_) {
        projected[i] = Rotate(*tracked_, point);
      } else {
        projected[i] = {Dot(point, palm_->right), Dot(point, palm_->up), Dot(point, palm_->normal)};
      }
    }
    return projected;
  }

 private:
  using Point = IndexFingers::HandJoints::value_type;
  using Quaternion = std::array<float, 4>;
  struct Palm { Point right, up, normal; };
  struct RelativeView { CameraAxes controllerInView; Quaternion headFromRoot; };

  static Point Subtract(const Point& a, const Point& b) {
    return {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
  }
  static float Dot(const Point& a, const Point& b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
  }
  static Point Cross(const Point& a, const Point& b) {
    return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
  }
  static bool Normalize(Point& p) {
    const float length = std::sqrt(Dot(p, p));
    if (!std::isfinite(length) || length < 1e-6f) return false;
    for (auto& value : p) value /= length;
    return true;
  }
  static std::optional<Quaternion> UnitRotation(const std::array<double, 4>& q) {
    const double norm = std::sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
    if (!std::isfinite(norm) || norm <= 1e-6) return std::nullopt;
    return Quaternion{float(q[0]/norm), float(q[1]/norm), float(q[2]/norm), float(q[3]/norm)};
  }
  static Point Rotate(const Quaternion& q, const Point& p) {
    const Point u{q[1], q[2], q[3]};
    const Point cross = Cross(u, p);
    const Point doubleCross = Cross(u, cross);
    return {
        p[0] + 2*(q[0]*cross[0] + doubleCross[0]),
        p[1] + 2*(q[0]*cross[1] + doubleCross[1]),
        p[2] + 2*(q[0]*cross[2] + doubleCross[2])};
  }

  // The desktop uses the raw tracking axes. In VR both devices use standing
  // space, even with separate headset and controller drivers. Hold the last
  // orientation when tracking is lost.
  std::optional<Palm> palm_;
  std::optional<Quaternion> tracked_;
  std::optional<RelativeView> view_;
};

}  // namespace openhouse::viewer
