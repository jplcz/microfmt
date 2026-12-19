// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>
#include <cstdint>
#include <microfmt/inspector/arm_exidx_decoder.hpp>

namespace {

// Runs an inline (personality 0) word: bits 31..24 = 0x80, then the three opcode bytes.
bool run(std::uint32_t opcodes, std::uintptr_t &sp) {
  std::uintptr_t lr = 0;
  return microfmt::arm_exidx_bytecode_decoder::execute_bytecode(microfmt::address_space_ref{}, 0x80000000U | opcodes,
                                                                 sp, lr, microfmt::register_context_ref{});
}

} // namespace

TEST(ArmExidxDecoder, AdjustsTheStackAndStopsAtFinish) {
  std::uintptr_t sp = 0x1000;
  EXPECT_TRUE(run(0x02B0B0U, sp)); // vsp += (2 << 2) + 4, then FINISH
  EXPECT_EQ(sp, 0x100CU);

  sp = 0x1000;
  EXPECT_TRUE(run(0x41B0B0U, sp)); // vsp -= (1 << 2) + 4
  EXPECT_EQ(sp, 0x0FF8U);
}

TEST(ArmExidxDecoder, DecodesAUleb128StackAdjustInsideTheWord) {
  std::uintptr_t sp = 0x1000;
  EXPECT_TRUE(run(0xB201B0U, sp)); // vsp += 0x204 + (1 << 2)
  EXPECT_EQ(sp, 0x1208U);
}

TEST(ArmExidxDecoder, RejectsAUleb128ThatRunsPastTheWord) {
  std::uintptr_t sp = 0x1000;
  EXPECT_FALSE(run(0xB28181U, sp));
}
