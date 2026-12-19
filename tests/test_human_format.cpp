// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/human.hpp>

#include <cstdint>
#include <limits>
#include <string>

namespace {

template <typename... Args> std::string fmt(microfmt::string_view f, const Args &...args) {
  microfmt::buffer_sink<256> out;
  microfmt::format_to(out.as_sink(), f, args...);
  return std::string(out.view().to_std());
}

using reloco::duration;

} // namespace

TEST(HumanFormatTest, Durations) {
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_secs(3723))), "1h 02m 03s");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_secs(183845))), "2d 03h 04m");
  EXPECT_EQ(fmt("{:.2}", microfmt::human_duration(duration::from_secs(183845))), "2d 03h");
  EXPECT_EQ(fmt("{:.4}", microfmt::human_duration(duration::from_secs(183845))), "2d 03h 04m 05s");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_secs(300))), "5m 00s");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_secs(60))), "1m 00s");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_millis(12'500))), "12.5 s");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_millis(59'999))), "59.9 s"); // truncated
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_millis(250))), "250 ms");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_micros(1'500))), "1.5 ms");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_micros(17))), "17 us");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::from_nanos(300))), "300 ns");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration())), "0 s");
  EXPECT_EQ(fmt("{}", microfmt::human_duration(duration::max())), "213503982334601d 07h 00m");
}

TEST(HumanFormatTest, RelativeTimes) {
  EXPECT_EQ(fmt("{}", microfmt::time_ago(duration::from_secs(5))), "5 s ago");
  EXPECT_EQ(fmt("{}", microfmt::time_ago(duration::from_secs(190))), "3 min ago");
  EXPECT_EQ(fmt("{}", microfmt::time_ago(duration::from_secs(7300))), "2 h ago");
  EXPECT_EQ(fmt("{}", microfmt::time_ago(duration::from_secs(4 * 86400 + 5))), "4 d ago");
  EXPECT_EQ(fmt("{}", microfmt::time_ago(duration::from_millis(400))), "just now");
  EXPECT_EQ(fmt("{}", microfmt::time_until(duration::from_secs(7200))), "in 2 h");
  EXPECT_EQ(fmt("{}", microfmt::time_until(duration::from_millis(10))), "now");

  const reloco::instant now = reloco::instant::now();
  const reloco::instant earlier = now - duration::from_secs(90);
  const reloco::instant later = now + duration::from_secs(45);
  EXPECT_EQ(fmt("{}", microfmt::relative_time(earlier, now)), "1 min ago");
  EXPECT_EQ(fmt("{}", microfmt::relative_time(later, now)), "in 45 s");
  EXPECT_EQ(fmt("{}", microfmt::relative_time(now, now)), "just now");
}

TEST(HumanFormatTest, Ordinals) {
  const reloco::array<reloco::string_view, 16> expected{"0th",   "1st",   "2nd",   "3rd",   "4th",  "10th",
                                                        "11th",  "12th",  "13th",  "21st",  "22nd", "23rd",
                                                        "101st", "111th", "112th", "1003rd"};
  const reloco::array<int, 16> values{0, 1, 2, 3, 4, 10, 11, 12, 13, 21, 22, 23, 101, 111, 112, 1003};
  for (std::size_t i = 0; i < values.size(); ++i) {
    EXPECT_EQ(fmt("{}", microfmt::ordinal(values[i])), expected[i].to_std());
  }
  EXPECT_EQ(fmt("{}", microfmt::ordinal(-2)), "-2nd");
  EXPECT_EQ(fmt("{}", microfmt::ordinal(std::numeric_limits<int64_t>::min())), "-9223372036854775808th");
  EXPECT_EQ(fmt("{}", microfmt::ordinal(uint8_t{42})), "42nd");
}

TEST(HumanFormatTest, Plurals) {
  EXPECT_EQ(fmt("{}", microfmt::plural(1, "file", "files")), "1 file");
  EXPECT_EQ(fmt("{}", microfmt::plural(0, "file", "files")), "0 files");
  EXPECT_EQ(fmt("{}", microfmt::plural(3U, "file", "files")), "3 files");
  EXPECT_EQ(fmt("{}", microfmt::plural(-1, "degree", "degrees")), "-1 degree");
  EXPECT_EQ(fmt("copied {} {:w}", 3, microfmt::plural(3, "entry", "entries")), "copied 3 entries");
}

TEST(HumanFormatTest, CompactCounts) {
  EXPECT_EQ(fmt("{}", microfmt::compact(0)), "0");
  EXPECT_EQ(fmt("{}", microfmt::compact(999)), "999");
  EXPECT_EQ(fmt("{}", microfmt::compact(1000)), "1.0k");
  EXPECT_EQ(fmt("{}", microfmt::compact(1234)), "1.2k");
  EXPECT_EQ(fmt("{}", microfmt::compact(1250)), "1.3k"); // half up
  EXPECT_EQ(fmt("{}", microfmt::compact(1234567)), "1.2M");
  EXPECT_EQ(fmt("{:.2}", microfmt::compact(1234567)), "1.23M");
  EXPECT_EQ(fmt("{:.3}", microfmt::compact(1234567)), "1.235M");
  EXPECT_EQ(fmt("{:.0}", microfmt::compact(1500)), "2k");
  EXPECT_EQ(fmt("{}", microfmt::compact(999'949)), "999.9k");
  EXPECT_EQ(fmt("{}", microfmt::compact(999'950)), "1.0M"); // not 1000.0k
  EXPECT_EQ(fmt("{}", microfmt::compact(-5'000'000'000LL)), "-5.0G");
  EXPECT_EQ(fmt("{}", microfmt::compact(std::numeric_limits<uint64_t>::max())), "18.4E");
  EXPECT_EQ(fmt("{}", microfmt::compact(std::numeric_limits<int64_t>::min())), "-9.2E");
  EXPECT_EQ(fmt("{:.3}", microfmt::compact(999'999'999'999'999'999ULL)), "1.000E");
}
