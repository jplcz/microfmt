// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/reloco.hpp>

#include <microfmt/inspector/concrete_metadata_map.hpp>
#include <microfmt/inspector/metadata_map.hpp>

#include <type_traits>
#include <utility>

namespace {

void print_int(const int &value, const microfmt::sink &out) noexcept {
  microfmt::formatter<int> fmt;
  fmt.format(value, out);
}

struct generator_state {
  microfmt::span<const microfmt::property_entry> remaining;
};

bool next_property(generator_state &state, microfmt::property_entry &out) noexcept {
  if (state.remaining.empty()) {
    return false;
  }
  out = state.remaining[0];
  state.remaining = state.remaining.subspan(1);
  return true;
}

template <typename T, typename = void> struct can_make_metadata_view_from_rvalue : std::false_type {};

template <typename T>
struct can_make_metadata_view_from_rvalue<
    T, std::void_t<decltype(std::declval<const T &&>().make_view(std::declval<typename T::span_iteration_state &>()))>>
    : std::true_type {};

static_assert(!can_make_metadata_view_from_rvalue<microfmt::concrete_metadata_map>::value);

TEST(PropertyEntry, FormatsValueOrNull) {
  const int value = 42;
  const auto present = microfmt::property_entry::with<&print_int>("answer", value);
  const microfmt::property_entry missing{};

  EXPECT_TRUE(present.has_value());
  EXPECT_FALSE(missing.has_value());

  microfmt::buffer_sink<16> output;
  present.format_value(output.as_sink());
  missing.format_value(output.as_sink());

  EXPECT_EQ(output.view(), "42null");
}

TEST(PropertyEntry, OfUsesTheFormatter) {
  const microfmt::string_view text = "ready";
  microfmt::buffer_sink<16> output;
  microfmt::property_entry::of("state", text).format_value(output.as_sink());
  EXPECT_EQ(output.view(), "ready");
}

TEST(MetadataMap, EmptyGeneratorYieldsNothing) {
  const microfmt::metadata_map map;
  microfmt::property_entry entry;

  EXPECT_FALSE(static_cast<bool>(map));
  EXPECT_FALSE(map.get_next(entry));
}

TEST(MetadataMap, IteratesAndFormatsGeneratedEntries) {
  const int first = 7;
  const int second = 11;
  microfmt::array<microfmt::property_entry, 3> entries{
      microfmt::property_entry::with<&print_int>("first", first),
      microfmt::property_entry::with<&print_int>("second", second),
      microfmt::property_entry{},
  };
  entries[2].key = "missing";
  generator_state state{entries.as_span()};
  const auto map = microfmt::metadata_map::of<&next_property>(state);
  {
    const auto result4 = microfmt::format<64>("{}", map);

    EXPECT_EQ(result4.view(), "{\"first\": 7, \"second\": 11, \"missing\": null}");
  }

  microfmt::property_entry entry;
  EXPECT_FALSE(map.get_next(entry));
}

TEST(ConcreteMetadataMap, TracksCapacityAndRejectsOverflow) {
  microfmt::array<microfmt::property_entry, 2> storage{};
  microfmt::concrete_metadata_map map(storage.as_span());
  int first = 1;
  int second = 2;
  int overflow = 3;

  EXPECT_TRUE(map.empty());
  EXPECT_EQ(map.size(), 0U);
  EXPECT_EQ(map.capacity(), 2U);
  EXPECT_TRUE(map.set("first", first));
  EXPECT_TRUE(map.set("second", second));
  EXPECT_FALSE(map.set("overflow", overflow));
  EXPECT_EQ(map.size(), 2U);
}

TEST(ConcreteMetadataMap, UpdatesExistingKeyAndValueType) {
  microfmt::array<microfmt::property_entry, 1> storage{};
  microfmt::concrete_metadata_map map(storage.as_span());
  int initial = 5;
  const microfmt::string_view replacement = "ready";

  ASSERT_TRUE(map.set("state", initial));
  ASSERT_TRUE(map.set("state", replacement));
  EXPECT_EQ(map.size(), 1U);

  microfmt::concrete_metadata_map::span_iteration_state state;
  {
    const auto result3 = microfmt::format<32>("{}", map.make_view(state));
    EXPECT_EQ(result3.view(), "{\"state\": ready}");
  }
}

TEST(ConcreteMetadataMap, BorrowsValuesAndResetsIterationState) {
  microfmt::array<microfmt::property_entry, 2> storage{};
  microfmt::concrete_metadata_map map(storage.as_span());
  // The map borrows the values; cells let them change while it does (Rust: Cell behind a shared borrow).
  const reloco::cell<int> count{4};
  const reloco::cell<bool> active{true};

  ASSERT_TRUE(map.set("count", count));
  ASSERT_TRUE(map.set("active", active));

  microfmt::concrete_metadata_map::span_iteration_state state;
  {
    const auto result2 = microfmt::format<48>("{}", map.make_view(state));
    EXPECT_EQ(result2.view(), "{\"count\": 4, \"active\": true}");
  }

  count.set(9);
  active.set(false);
  {
    const auto result1 = microfmt::format<48>("{}", map.make_view(state));
    EXPECT_EQ(result1.view(), "{\"count\": 9, \"active\": false}");
  }
}

TEST(ConcreteMetadataMap, FormatsEmptyStorage) {
  microfmt::concrete_metadata_map map(microfmt::span<microfmt::property_entry>{});
  microfmt::concrete_metadata_map::span_iteration_state state;
  {
    const auto result0 = microfmt::format<8>("{}", map.make_view(state));

    EXPECT_EQ(result0.view(), "{}");
  }
}

} // namespace
