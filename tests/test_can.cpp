// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <cstdint>

#include <microfmt/formatters/can.hpp>

TEST(CanFormatterTest, FormatsStandardFrameAndMasksIdentifier) {
  const reloco::array<uint8_t, 3> payload{0x10, 0x02, 0xFF};

  const auto formatted = microfmt::format<128>("{}", microfmt::can_frame(0x0923, payload));

  EXPECT_EQ(formatted.view(), "CAN [0x123] DLC=3 DATA: 10 02 FF");
}

TEST(CanFormatterTest, FormatsExtendedRemoteFrame) {
  const reloco::array<uint8_t, 4> payload{0, 0, 0, 0};

  const auto formatted =
      microfmt::format<128>("{}", microfmt::can_extended(0x18DAF110, reloco::span<const uint8_t>(payload), true));

  EXPECT_EQ(formatted.view(), "CAN [0x18DAF110] EXT RTR (DLC=4)");
}

TEST(CanFormatterTest, FormatsCanFdCandumpFlagsAndLowercase) {
  const reloco::array<uint8_t, 4> payload{0xDE, 0xAD, 0xBE, 0xEF};
  const auto frame = microfmt::can_fd(0x18DAF110, reloco::span<const uint8_t>(payload), true, true, true);
  {
    const auto result2 = microfmt::format<128>("{}", frame);

    EXPECT_EQ(result2.view(), "CAN-FD [0x18DAF110] EXT BRS ESI DLC=4 DATA: DE AD BE EF");
  }
  {
    const auto result1 = microfmt::format<128>("{:c}", frame);
    EXPECT_EQ(result1.view(), "18DAF110##3DEADBEEF");
  }
  {
    const auto result0 = microfmt::format<128>("{:cx}", frame);
    EXPECT_EQ(result0.view(), "18daf110##3deadbeef");
  }
}
