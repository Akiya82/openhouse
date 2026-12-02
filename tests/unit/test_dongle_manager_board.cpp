#include <gtest/gtest.h>

#include "../../apps/doorman-dongle-manager/dongle.hpp"

namespace {
using openhouse::dongle::BoardName;
using openhouse::dongle::DongleState;

TEST(DongleManagerBoardTest, Recv33UsesItsOwnBankUpdatePackage) {
  std::array<uint8_t, 61> info{};
  info[57] = 9;
  info[59] = 1;
  DongleState state;
  state.ReadBoardInfo(info);

  EXPECT_EQ(state.board, 9);
  EXPECT_EQ(BoardName(state.board, state.softdeviceVariant), "SK Cheesecake Receiver 33");
  EXPECT_EQ(BoardName(state.board), "SK Cheesecake Receiver 33");  // wireless repeater only reports its ID
  ASSERT_NE(state.FirmwareBoard(), nullptr);
  EXPECT_EQ(lh::doorman_boards::ZipName(*state.FirmwareBoard()), "sk_cheesecake_recv33.zip");
  EXPECT_TRUE(state.Banked());
  EXPECT_STREQ(lh::doorman_boards::BankEntry(state.bank), "bank-b.bin");

  info[6] = 1;
  state.ReadBoardInfo(info);
  EXPECT_EQ(BoardName(state.board, state.softdeviceVariant), "SK Cheesecake Receiver 33");
  EXPECT_EQ(state.FirmwareBoard(), nullptr);
}

TEST(DongleManagerBoardTest, ProMicroKeepsBothSoftDeviceLayouts) {
  std::array<uint8_t, 61> info{};
  DongleState state;
  state.ReadBoardInfo(info);
  EXPECT_EQ(BoardName(state.board, state.softdeviceVariant), "ProMicro nRF52840");
  ASSERT_NE(state.FirmwareBoard(), nullptr);
  EXPECT_EQ(lh::doorman_boards::ZipName(*state.FirmwareBoard()), "nosd.zip");

  info[6] = 1;
  state.ReadBoardInfo(info);
  ASSERT_NE(state.FirmwareBoard(), nullptr);
  EXPECT_EQ(lh::doorman_boards::ZipName(*state.FirmwareBoard()), "sd.zip");
}

TEST(DongleManagerBoardTest, UnreadAndUnrecognizedIdsCannotSelectFirmware) {
  DongleState state;
  EXPECT_EQ(BoardName(state.board), "Unknown board");
  EXPECT_EQ(state.FirmwareBoard(), nullptr);

  std::array<uint8_t, 61> info{};
  info[57] = 255;
  state.ReadBoardInfo(info);
  EXPECT_EQ(BoardName(state.board), "Unknown board (#255)");
  EXPECT_EQ(state.FirmwareBoard(), nullptr);
}
}  // namespace
