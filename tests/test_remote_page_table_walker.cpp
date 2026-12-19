// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/inspector/remote_page_table_walker.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

struct physical_space_tag {};

// Physical memory seen at address `base` onward.
struct physical_space_context {
  uintptr_t base;
  microfmt::span<const uint8_t> data;
};

template <> struct microfmt::address_space_traits<physical_space_tag> {
  using context_type = physical_space_context;

  static bool read_bytes(const context_type &context, uintptr_t address,
                         microfmt::span<std::byte> destination) noexcept {
    if (address < context.base)
      return false;
    const uintptr_t offset = address - context.base;
    if (offset > context.data.size() || destination.size() > context.data.size() - offset)
      return false;
    destination.copy_from(context.data.subspan(offset, destination.size()).as_bytes());
    return true;
  }

  static bool read_string(const context_type &, uintptr_t, microfmt::span<char>, size_t &, bool &) noexcept {
    return false;
  }
};

namespace {

struct test_layout_state {
  uintptr_t physical_mask;
};

bool describe_test_level(const test_layout_state &, size_t level,
                         microfmt::remote_page_table_level &description) noexcept {
  if (level == 0) {
    description = {14, 2, 8};
    return true;
  }
  if (level == 1) {
    description = {12, 2, 8};
    return true;
  }
  return false;
}

bool decode_test_entry(const test_layout_state &state, size_t, uint64_t raw,
                       microfmt::remote_page_table_decoded_entry &entry) noexcept {
  if ((raw & 1U) == 0)
    return true;
  entry.output_address = static_cast<uintptr_t>(raw) & state.physical_mask;
  if ((raw & 2U) != 0) {
    entry.kind = microfmt::remote_page_table_entry_kind::leaf;
    entry.page_size = 4096;
    entry.readable = true;
    entry.writable = (raw & 4U) != 0;
    entry.user_accessible = (raw & 8U) != 0;
  } else {
    entry.kind = microfmt::remote_page_table_entry_kind::next_table;
  }
  return true;
}

// Stores @p value at @p offset of the fake physical memory (bounds-checked).
void store_u64(microfmt::span<uint8_t> memory, size_t offset, uint64_t value) {
  memory.subspan(offset, sizeof(value)).as_writable_bytes().copy_from(reloco::from_ref(value).as_bytes());
}

microfmt::remote_page_table_layout_ref test_layout(const test_layout_state &state RELOCO_LIFETIMEBOUND) {
  return microfmt::remote_page_table_layout_ref::bind<&describe_test_level, &decode_test_entry>(2, state);
}

TEST(RemotePageTableWalker, WalksPhysicalTablesAndRecordsTrace) {
  constexpr uintptr_t physical_base = 0x1000;
  microfmt::array<uint8_t, 0x3000> memory{};
  constexpr uintptr_t root = 0x1000;
  constexpr uintptr_t next = 0x2000;
  constexpr uintptr_t virtual_address = 0x6123;
  constexpr uintptr_t physical_page = 0x3000;

  store_u64(memory, 8, next | 1U);
  store_u64(memory, 0x1000 + 16, physical_page | 1U | 2U | 4U | 8U);

  const physical_space_context space_context{physical_base, memory};
  const microfmt::address_space_ref physical_space(physical_space_tag{}, space_context);
  const test_layout_state layout_state{~uintptr_t{0xfff}};
  const microfmt::remote_page_table_layout_ref layout = test_layout(layout_state);
  const microfmt::remote_page_table_walker walker(physical_space, layout);
  microfmt::array<microfmt::remote_page_table_walk_step, 2> steps{};
  microfmt::remote_page_table_walk_trace trace{microfmt::span<microfmt::remote_page_table_walk_step>(steps)};

  auto result = walker.walk(root, virtual_address, trace);
  ASSERT_TRUE(result);
  EXPECT_EQ(result->physical_address, physical_page + 0x123);
  EXPECT_EQ(result->page_size, 4096U);
  EXPECT_TRUE(result->attributes.readable);
  EXPECT_TRUE(result->attributes.writable);
  EXPECT_TRUE(result->attributes.user_accessible);
  ASSERT_EQ(trace.size(), 2U);
  EXPECT_FALSE(trace.truncated());
  const auto traced_steps = trace.steps();
  EXPECT_EQ(traced_steps[0].table_address, root);
  EXPECT_EQ(traced_steps[0].decoded.kind, microfmt::remote_page_table_entry_kind::next_table);
  EXPECT_EQ(traced_steps[1].table_address, next);
  EXPECT_EQ(traced_steps[1].decoded.kind, microfmt::remote_page_table_entry_kind::leaf);
}

TEST(RemotePageTableWalker, KeepsBoundedTraceAndReportsInvalidEntries) {
  constexpr uintptr_t physical_base = 0x1000;
  microfmt::array<uint8_t, 0x2000> memory{};
  store_u64(memory, 8, 0x2000 | 1U);

  const physical_space_context space_context{physical_base, memory};
  const microfmt::address_space_ref physical_space(physical_space_tag{}, space_context);
  const test_layout_state layout_state{~uintptr_t{0xfff}};
  const microfmt::remote_page_table_layout_ref layout = test_layout(layout_state);
  const microfmt::remote_page_table_walker walker(physical_space, layout);
  microfmt::array<microfmt::remote_page_table_walk_step, 1> steps{};
  microfmt::remote_page_table_walk_trace trace{microfmt::span<microfmt::remote_page_table_walk_step>(steps)};

  auto result = walker.walk(0x1000, 0x6123, trace);
  ASSERT_FALSE(result);
  EXPECT_EQ(result.error(), microfmt::remote_page_table_walk_error::invalid_entry);
  EXPECT_EQ(trace.size(), 1U);
  EXPECT_TRUE(trace.truncated());
}

TEST(RemotePageTableWalker, ReportsInvalidConfigurationAndReadFailures) {
  microfmt::array<microfmt::remote_page_table_walk_step, 2> steps{};
  microfmt::remote_page_table_walk_trace trace{microfmt::span<microfmt::remote_page_table_walk_step>(steps)};
  const microfmt::remote_page_table_walker empty({}, {});
  auto invalid_space = empty.walk(0x1000, 0, trace);
  ASSERT_FALSE(invalid_space);
  EXPECT_EQ(invalid_space.error(), microfmt::remote_page_table_walk_error::invalid_physical_space);

  microfmt::array<uint8_t, 8> memory{};
  const physical_space_context space_context{0x1000, memory};
  const microfmt::address_space_ref physical_space(physical_space_tag{}, space_context);
  const test_layout_state layout_state{~uintptr_t{0xfff}};
  const microfmt::remote_page_table_layout_ref layout = test_layout(layout_state);
  const microfmt::remote_page_table_walker walker(physical_space, layout);
  auto read_failure = walker.walk(0x2000, 0, trace);
  ASSERT_FALSE(read_failure);
  EXPECT_EQ(read_failure.error(), microfmt::remote_page_table_walk_error::read_failed);
}

} // namespace
