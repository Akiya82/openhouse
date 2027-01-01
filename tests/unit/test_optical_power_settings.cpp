#include "common/optical_power_settings.hpp"

#include <gtest/gtest.h>

namespace {
using namespace lh::optical_power;

TEST(OpticalPowerSettings, DeviceOverrideAndInheritanceSurviveSerialization) {
  Policy policy;
  EXPECT_FALSE(policy.IsAuto("LHR-00000001"));
  policy.global = Mode::Auto;
  policy.devices.emplace("LHR-00000001", Mode::Stock);
  policy.devices.emplace("LHR-00000002", Mode::Inherit);
  auto copy = Parse(Serialize(policy));
  EXPECT_FALSE(copy.IsAuto("LHR-00000001"));
  EXPECT_TRUE(copy.IsAuto("LHR-00000002"));
  EXPECT_TRUE(copy.IsAuto("LHR-00000003"));

  copy.global = Mode::Stock;
  copy.devices["LHR-00000003"] = Mode::Auto;
  copy = Parse(Serialize(copy));
  EXPECT_FALSE(copy.IsAuto("LHR-00000002"));
  EXPECT_TRUE(copy.IsAuto("LHR-00000003"));
}

TEST(OpticalPowerSettings, MissingAndInvalidValuesFallBackToStock) {
  const auto json = nlohmann::json::parse(R"({"global":true,"devices":{"LHR-00000001":"invalid","unexpected":"auto"}})");
  EXPECT_EQ(Parse(json), Policy{});
  EXPECT_EQ(Parse(nlohmann::json::parse("{", nullptr, false)), Policy{});
}

TEST(OpticalPowerSettings, JournalIsScopedToSafeReceiverAndDeviceNames) {
  const auto path = OriginalPath("OHDG-6D8373E256491338", "LHR-DBAA574E");
  EXPECT_EQ(path.filename(), "6D8373E256491338-LHR-DBAA574E.json");
  EXPECT_EQ(path, OriginalPath("6D8373E256491338", "LHR-DBAA574E"));
  EXPECT_TRUE(OriginalPath("../6D8373E256491338", "LHR-DBAA574E").empty());
  EXPECT_TRUE(OriginalPath("6D8373E256491338", "LHR-DB/574E").empty());
}
}  // namespace
