// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <list>
#include <microfmt/formatters/ranges.hpp>
#include <microfmt/microfmt.hpp>
#include <vector>

TEST(JoinTest, EmptyRange) {
  microfmt::buffer_sink<64> buf;
  // Empty iterator range (an iterator pair is unsafe: nothing proves it is a valid range)
  RELOCO_UNSAFE("data..data is an empty range inside data") {
    const int data[] = {1};
    microfmt::format_to(buf.as_sink(), "{}", microfmt::join(data, data));
  }
  EXPECT_EQ(buf.view(), "");

  buf.reset();
  microfmt::span<const int> empty_span{};
  microfmt::format_to(buf.as_sink(), "[{}]", microfmt::join(empty_span));
  EXPECT_EQ(buf.view(), "[]");
}

TEST(JoinTest, SingleElement) {
  microfmt::buffer_sink<64> buf;
  const reloco::array<int, 1> data{42};

  microfmt::format_to(buf.as_sink(), "{}", microfmt::join(data));
  EXPECT_EQ(buf.view(), "42");
}

TEST(JoinTest, CArrayDefaultDelimiter) {
  microfmt::buffer_sink<64> buf;
  const reloco::array<int32_t, 3> ports{80, 443, 8080};

  microfmt::format_to(buf.as_sink(), "Ports: [{}]", microfmt::join(ports));
  EXPECT_EQ(buf.view(), "Ports: [80, 443, 8080]");
}

TEST(JoinTest, CustomDelimiter) {
  microfmt::buffer_sink<64> buf;
  const reloco::array<uint8_t, 6> mac{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};

  // Custom single char and multi-char delimiters
  microfmt::format_to(buf.as_sink(), "{}", microfmt::join(mac, ":"));
  EXPECT_EQ(buf.view(), "0:26:43:60:77:94");

  buf.reset();
  const reloco::array<reloco::string_view, 3> tags{"sensor", "temp", "ch1"};
  microfmt::format_to(buf.as_sink(), "{}", microfmt::join(tags, " -> "));
  EXPECT_EQ(buf.view(), "sensor -> temp -> ch1");
}

TEST(JoinTest, SpanAndStdArray) {
  microfmt::buffer_sink<128> buf;
  std::array<int16_t, 4> readings{-10, 0, 15, 22};

  microfmt::span<const int16_t> sp(readings.data(), readings.size());
  microfmt::format_to(buf.as_sink(), "T: {}", microfmt::join(sp, " | "));
  EXPECT_EQ(buf.view(), "T: -10 | 0 | 15 | 22");
}

TEST(JoinTest, DirectFormatEmbedding) {
  const reloco::array<uint32_t, 4> channel_mask{1, 2, 4, 8};
  auto res = microfmt::format<128>("Channels active: ({})", microfmt::join(channel_mask, ", "));

  EXPECT_EQ(res.view(), "Channels active: (1, 2, 4, 8)");
}

TEST(JoinViewSharing, ContiguousRangesShareOneInstantiation) {
  const std::vector<int> v{1, 2, 3};
  const std::array<int, 3> a{1, 2, 3};
  static_assert(std::is_same_v<decltype(microfmt::join(v)), decltype(microfmt::join(a))>);
  const auto r = microfmt::format<32>("{}", microfmt::join(a, "-"));
  EXPECT_EQ(r.view(), "1-2-3");
}

TEST(JoinTest, NonContiguousRangeIsBorrowed) {
  const std::list<int> values{3, 1, 4};
  static_assert(std::is_same_v<decltype(microfmt::join(values)),
                               microfmt::join_view<microfmt::detail::range_ref<std::list<int>>>>);
  const auto text = microfmt::format<32>("{:02}", microfmt::join(values, "/"));
  EXPECT_EQ(text.view(), "03/01/04");
}

TEST(JoinTest, IteratorPairOverNonPointers) {
  const std::list<int> values{3, 1, 4};
  microfmt::buffer_sink<32> buf;
  RELOCO_UNSAFE("begin..end of a live list") {
    microfmt::format_to(buf.as_sink(), "{}", microfmt::join(std::next(values.begin()), values.end(), "+"));
  }
  EXPECT_EQ(buf.view(), "1+4");
}

TEST(JoinTest, SubspanInsteadOfIteratorPair) {
  const microfmt::array<int, 4> values{1, 2, 3, 4};
  const microfmt::span<const int> all(values);
  const auto text = microfmt::format<32>("{}", microfmt::join(all.subspan(1, 2)));
  EXPECT_EQ(text.view(), "2, 3");
}
