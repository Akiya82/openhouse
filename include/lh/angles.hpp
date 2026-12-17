#pragma once

#include <numbers>

namespace lh {

constexpr double kDegreesPerRadian = 180 / std::numbers::pi;
constexpr double kRadiansPerDegree = std::numbers::pi / 180;
constexpr double kTwoPi = 2 * std::numbers::pi;

}  // namespace lh
