// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/inspector/stack_usage.hpp>
#include <reloco/detail/sanitizer.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace {

microfmt::address_space_ref local_space() {
  RELOCO_UNSAFE("the tests read only the fixture's own buffers through it") {
    return microfmt::address_space_ref(microfmt::local_space_tag{});
  }
}

class StackUsageTest : public ::testing::Test {
protected:
  static constexpr std::size_t size = 256;

  reloco::array<std::byte, size> stack{};
  reloco::array<std::byte, 64> scratch{};

  [[nodiscard]] uintptr_t base() const { return reinterpret_cast<uintptr_t>(stack.data()); }
  [[nodiscard]] microfmt::stack_region region(microfmt::stack_growth growth = microfmt::stack_growth::down) const {
    return microfmt::stack_region{base(), size, growth};
  }

  void paint(const microfmt::stack_fill_pattern &pattern) {
    ASSERT_TRUE(microfmt::paint_stack(local_space(), region(), pattern, scratch.as_span()));
  }

  // A thread that used @p bytes of a stack growing down: they hold other values now.
  void use_top(std::size_t bytes) {
    for (std::size_t i = size - bytes; i < size; ++i) {
      stack[i] = std::byte{0x11};
    }
  }

  static std::string text(const microfmt::stack_usage_report &r) {
    microfmt::buffer_sink<128> out;
    microfmt::format_to(out.as_sink(), "{}", r);
    return std::string(out.view().to_std());
  }
};

} // namespace

TEST_F(StackUsageTest, HighWaterMarkCurrentDepthAndGuard) {
  paint(microfmt::stack_fill_pattern::freertos());
  for (const std::byte b : stack) {
    ASSERT_EQ(b, std::byte{0xA5});
  }
  use_top(40);

  microfmt::stack_check_options options;
  options.pattern = microfmt::stack_fill_pattern::freertos();
  options.guard_bytes = 16;
  options.sp = base() + size - 24;
  auto r = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(r);
  EXPECT_EQ(r->size, size);
  EXPECT_EQ(r->high_water, 40U);
  EXPECT_EQ(r->unused, 216U);
  EXPECT_EQ(r->current, 24U);
  EXPECT_TRUE(r->guard_intact);
  EXPECT_FALSE(r->overflowed());
  EXPECT_EQ(r->percent_used(), 15U);
  EXPECT_EQ(text(*r), "40/256 B (15%), current 24 B");

  // Any chunk size gives the same answer.
  for (std::size_t chunk : {std::size_t{1}, std::size_t{7}, std::size_t{64}}) {
    auto again = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span().first(chunk));
    ASSERT_TRUE(again);
    EXPECT_EQ(again->high_water, 40U) << chunk;
  }
}

TEST_F(StackUsageTest, StacksGrowingUp) {
  paint(microfmt::stack_fill_pattern::zephyr());
  for (std::size_t i = 0; i < 30; ++i) {
    stack[i] = std::byte{0};
  }
  microfmt::stack_check_options options;
  options.pattern = microfmt::stack_fill_pattern::zephyr();
  options.sp = base() + 10;
  auto r = microfmt::measure_stack_usage(local_space(), region(microfmt::stack_growth::up), options,
                                         scratch.as_span().first(9));
  ASSERT_TRUE(r);
  EXPECT_EQ(r->high_water, 30U);
  EXPECT_EQ(r->current, 10U);
}

TEST_F(StackUsageTest, WordPatternsFollowAddresses) {
  const auto pattern = microfmt::stack_fill_pattern::word32_le(0xDEADBEEF);
  paint(pattern);
  // Each byte holds the pattern byte for its address, whatever the stack's alignment.
  for (std::size_t i = 0; i < size; ++i) {
    ASSERT_EQ(stack[i], pattern.at(base() + i));
  }
  use_top(100);
  microfmt::stack_check_options options;
  options.pattern = pattern;
  auto r = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(r);
  EXPECT_EQ(r->high_water, 100U);

  // A used byte that happens to equal the pattern is counted as unused: the mark is that much lower.
  stack[size - 100] = pattern.at(base() + size - 100);
  auto lower = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(lower);
  EXPECT_EQ(lower->high_water, 99U);

  const auto big_endian = microfmt::stack_fill_pattern::word32_be(0x01020304);
  EXPECT_EQ(big_endian.bytes[0], std::byte{1});
  EXPECT_EQ(big_endian.bytes[3], std::byte{4});
}

TEST_F(StackUsageTest, OverflowSignals) {
  paint(microfmt::stack_fill_pattern::freertos());
  microfmt::stack_check_options options;
  options.pattern = microfmt::stack_fill_pattern::freertos();
  options.guard_bytes = 16;

  use_top(size - 8); // into the guard zone
  auto guard = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(guard);
  EXPECT_FALSE(guard->guard_intact);
  EXPECT_TRUE(guard->overflowed());
  EXPECT_EQ(text(*guard), "248/256 B (96%), guard overwritten, OVERFLOW");

  use_top(size); // all of it
  auto full = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(full);
  EXPECT_EQ(full->unused, 0U);
  EXPECT_TRUE(full->overflowed());

  paint(microfmt::stack_fill_pattern::freertos());
  options.sp = base() - 4; // below the stack
  auto sp = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(sp);
  EXPECT_FALSE(sp->sp_in_range);
  EXPECT_EQ(text(*sp), "0/256 B (0%), SP outside stack, OVERFLOW");

  options.sp = 0;
  const uint32_t word = 0xC0FFEE00U;
  options.canary = microfmt::stack_canary::word32_le(base(), word);
  auto corrupted = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(corrupted);
  EXPECT_EQ(corrupted->canary, microfmt::canary_state::corrupted);
  EXPECT_EQ(text(*corrupted), "0/256 B (0%), canary corrupted, OVERFLOW");
  for (std::size_t i = 0; i < 4; ++i) {
    stack[i] = options.canary.value[i];
  }
  auto intact = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(intact);
  EXPECT_EQ(intact->canary, microfmt::canary_state::intact);
}

TEST_F(StackUsageTest, PaintingBelowALiveStackPointer) {
  use_top(size); // a running thread's stack, never painted
  const uintptr_t sp = base() + 200;
  ASSERT_TRUE(microfmt::paint_stack(local_space(), region(), microfmt::stack_fill_pattern::freertos(),
                                    scratch.as_span().first(13), sp, 32));
  for (std::size_t i = 0; i < size; ++i) {
    ASSERT_EQ(stack[i], i < 168 ? std::byte{0xA5} : std::byte{0x11}) << i;
  }
  microfmt::stack_check_options options;
  options.pattern = microfmt::stack_fill_pattern::freertos();
  auto r = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(r);
  EXPECT_EQ(r->high_water, 88U); // from here on, the thread's deepest point

  EXPECT_EQ(microfmt::paint_stack(local_space(), region(), microfmt::stack_fill_pattern::freertos(), scratch.as_span(),
                                  base() + size + 1)
                .error(),
            microfmt::address_space_error::invalid_address);
}

TEST_F(StackUsageTest, ErrorsAndThreadInfo) {
  microfmt::stack_check_options options;
  EXPECT_EQ(microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span().first(0)).error(),
            microfmt::address_space_error::empty_buffer);
  EXPECT_EQ(microfmt::measure_stack_usage(local_space(), microfmt::stack_region{base(), 0}, options, scratch.as_span())
                .error(),
            microfmt::address_space_error::invalid_address);
  EXPECT_EQ(microfmt::measure_stack_usage(microfmt::address_space_ref(), region(), options, scratch.as_span()).error(),
            microfmt::address_space_error::invalid_handle);

  paint(microfmt::stack_fill_pattern::freertos());
  use_top(40);
  options.pattern = microfmt::stack_fill_pattern::freertos();
  auto r = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
  ASSERT_TRUE(r);
  microfmt::thread_info thread;
  microfmt::set_thread_stack_usage(thread, *r);
  EXPECT_EQ(thread.stack_size, 256U);
  EXPECT_EQ(thread.stack_usage, 40U);
}

TEST_F(StackUsageTest, LocalScanMatchesTheAddressSpaceScan) {
  RELOCO_UNSAFE("the region is the fixture's own stack buffer, readable and writable, used by nothing else") {
    ASSERT_TRUE(microfmt::paint_local_stack(region(), microfmt::stack_fill_pattern::word32_le(0xDEADBEEF)));
    use_top(72);
    microfmt::stack_check_options options;
    options.pattern = microfmt::stack_fill_pattern::word32_le(0xDEADBEEF);
    options.guard_bytes = 16;
    options.sp = base() + size - 40;
    options.canary = microfmt::stack_canary::word32_le(base(), 0);
    const auto local = microfmt::measure_local_stack(region(), options);
    auto remote = microfmt::measure_stack_usage(local_space(), region(), options, scratch.as_span());
    ASSERT_TRUE(remote);
    EXPECT_TRUE(local.scanned);
    EXPECT_EQ(local.high_water, 72U);
    EXPECT_EQ(local.high_water, remote->high_water);
    EXPECT_EQ(local.current, remote->current);
    EXPECT_EQ(local.guard_intact, remote->guard_intact);
    EXPECT_EQ(local.canary, remote->canary);
    EXPECT_EQ(local.canary, microfmt::canary_state::corrupted);
    EXPECT_EQ(text(local), text(*remote));

    paint(microfmt::stack_fill_pattern::zephyr());
    for (std::size_t i = 0; i < 30; ++i) {
      stack[i] = std::byte{0};
    }
    options = {};
    options.pattern = microfmt::stack_fill_pattern::zephyr();
    EXPECT_EQ(microfmt::measure_local_stack(region(microfmt::stack_growth::up), options).high_water, 30U);
    EXPECT_FALSE(microfmt::measure_local_stack(microfmt::stack_region{base(), 0}, options).scanned);
  }
}

TEST_F(StackUsageTest, QuickCheckReadsOnlyTheGuardZone) {
  RELOCO_UNSAFE("the region is the fixture's own stack buffer, readable and writable, used by nothing else") {
    paint(microfmt::stack_fill_pattern::freertos());
    use_top(size - 32);
    microfmt::stack_check_options options;
    options.pattern = microfmt::stack_fill_pattern::freertos();
    options.guard_bytes = 16;
    options.sp = microfmt::approximate_stack_pointer(); // not in this stack
    auto quick = microfmt::quick_local_stack_check(region(), options);
    EXPECT_FALSE(quick.scanned);
    EXPECT_TRUE(quick.guard_intact);
    EXPECT_TRUE(quick.sp_known);
    EXPECT_FALSE(quick.sp_in_range);
    EXPECT_TRUE(quick.overflowed());
    EXPECT_EQ(text(quick), "256 B, not scanned, SP outside stack, OVERFLOW");

    options.sp = base() + 100;
    quick = microfmt::quick_local_stack_check(region(), options);
    EXPECT_FALSE(quick.overflowed()); // an unscanned report does not count unused == 0 as an overflow
    EXPECT_EQ(text(quick), "256 B, not scanned, current 156 B");

    use_top(size - 8);
    EXPECT_FALSE(microfmt::quick_local_stack_check(region(), options).guard_intact);
  }
}

TEST_F(StackUsageTest, LocalPaintingBelowALiveStackPointer) {
  RELOCO_UNSAFE("the region is the fixture's own stack buffer, readable and writable, used by nothing else") {
    use_top(size);
    ASSERT_TRUE(microfmt::paint_local_stack(region(), microfmt::stack_fill_pattern::freertos(), base() + 200, 32));
    for (std::size_t i = 0; i < size; ++i) {
      ASSERT_EQ(stack[i], i < 168 ? std::byte{0xA5} : std::byte{0x11}) << i;
    }
    EXPECT_FALSE(microfmt::paint_local_stack(region(), microfmt::stack_fill_pattern::freertos(), base() + size + 1));
    EXPECT_FALSE(microfmt::paint_local_stack(region(), microfmt::stack_fill_pattern{}));
  }
}

// A kernel's unused stack is often poisoned (KASAN, or ASan in a user-space RTOS port): the local functions read
// and write it without a report.
TEST_F(StackUsageTest, LocalFunctionsWorkOnPoisonedMemory) {
  RELOCO_UNSAFE("the region is the fixture's own stack buffer, readable and writable, used by nothing else") {
    reloco::detail::poison_memory_region(stack.data(), size);
    const bool painted = microfmt::paint_local_stack(region(), microfmt::stack_fill_pattern::freertos());
    microfmt::stack_check_options options;
    options.pattern = microfmt::stack_fill_pattern::freertos();
    options.guard_bytes = 16;
    const auto full = microfmt::measure_local_stack(region(), options);
    const auto quick = microfmt::quick_local_stack_check(region(), options);
    reloco::detail::unpoison_memory_region(stack.data(), size);
    EXPECT_TRUE(painted);
    EXPECT_EQ(full.high_water, 0U);
    EXPECT_TRUE(quick.guard_intact);
  }
}
