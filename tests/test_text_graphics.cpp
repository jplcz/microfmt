// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/text_graphics.hpp>

#include <cstdint>
#include <limits>
#include <string>

namespace {

template <typename... Args> std::string fmt(microfmt::string_view f, const Args &...args) {
  microfmt::buffer_sink<1024> out;
  microfmt::format_to(out.as_sink(), f, args...);
  return std::string(out.view().to_std());
}

// UTF-8 for the block characters.
const std::string full = "\xE2\x96\x88";  // █
const std::string half = "\xE2\x96\x8C";  // ▌
const std::string shade = "\xE2\x96\x91"; // ░

std::string repeat(const std::string &s, std::size_t n) {
  std::string r;
  for (std::size_t i = 0; i < n; ++i) {
    r += s;
  }
  return r;
}

} // namespace

TEST(TextGraphicsTest, ProgressBars) {
  EXPECT_EQ(fmt("{}", microfmt::progress_bar(52, 100)), "[##########----------]");
  EXPECT_EQ(fmt("{:10p}", microfmt::progress_bar(52, 100)), "[#####-----] 52%");
  EXPECT_EQ(fmt("{}", microfmt::progress_bar(0, 100, 5)), "[-----]");
  EXPECT_EQ(fmt("{:p}", microfmt::progress_bar(150, 100, 5)), "[#####] 100%"); // past the total
  EXPECT_EQ(fmt("{:p}", microfmt::progress_bar(-3, 100, 5)), "[-----] 0%");
  EXPECT_EQ(fmt("{:p}", microfmt::progress_bar(7, 0, 5)), "[-----] 0%"); // no total

  // Unicode: eighths of a cell. 55% of 10 cells = 5.5 cells.
  EXPECT_EQ(fmt("{:10u}", microfmt::progress_bar(55, 100)), repeat(full, 5) + half + repeat(shade, 4));
  EXPECT_EQ(fmt("{:4u}", microfmt::progress_bar(100, 100)), repeat(full, 4));

  // Totals near the top of uint64_t do not overflow.
  const uint64_t big = std::numeric_limits<uint64_t>::max();
  EXPECT_EQ(fmt("{:10p}", microfmt::progress_bar(big / 2, big)), "[####------] 49%");
  EXPECT_EQ(fmt("{:4p}", microfmt::progress_bar(big, big)), "[####] 100%");
}

TEST(TextGraphicsTest, Sparklines) {
  const reloco::array<int, 8> ramp{0, 1, 2, 3, 4, 5, 6, 7};
  std::string all;
  for (unsigned char c = 0x81; c <= 0x88; ++c) {
    all += std::string("\xE2\x96") + static_cast<char>(c);
  }
  EXPECT_EQ(fmt("{}", microfmt::sparkline(ramp.as_span())), all);

  const reloco::array<int, 5> samples{-10, 0, 10, 30, -10};
  EXPECT_EQ(fmt("{:a}", microfmt::sparkline(samples.as_span())), " :=@ ");

  const reloco::array<uint64_t, 3> extreme{0, std::numeric_limits<uint64_t>::max() / 2,
                                           std::numeric_limits<uint64_t>::max()};
  EXPECT_EQ(fmt("{:a}", microfmt::sparkline(extreme.as_span())), " =@"); // floor(0.5 * 9) = level 4
  const reloco::array<int64_t, 2> signed_extreme{std::numeric_limits<int64_t>::min(),
                                                 std::numeric_limits<int64_t>::max()};
  EXPECT_EQ(fmt("{:a}", microfmt::sparkline(signed_extreme.as_span())), " @");

  const reloco::array<int, 3> flat{4, 4, 4};
  EXPECT_EQ(fmt("{:a}", microfmt::sparkline(flat.as_span())), "   ");
  EXPECT_EQ(fmt("{}", microfmt::sparkline(microfmt::span<const int>())), "");

#ifdef RELOCO_ENABLE_FLOAT
  const reloco::array<double, 3> real{0.0, 0.5, 1.0};
  EXPECT_EQ(fmt("{:a}", microfmt::sparkline(real.as_span())), " =@");
#endif
}

TEST(TextGraphicsTest, BarCharts) {
  const reloco::array<microfmt::string_view, 3> labels{"rx", "tx", "errors"};
  const reloco::array<int, 3> counts{120, 35, 0};
  EXPECT_EQ(fmt("{:12}", microfmt::bar_chart(labels.as_span(), counts.as_span())), "rx     ############ 120\n"
                                                                                   "tx     ###          35\n"
                                                                                   "errors              0");

  // Labels are padded by characters, not bytes; negative values draw nothing.
  const reloco::array<microfmt::string_view, 2> utf8{"\xC5\xBC\xC3\xB3\xC5\x82w", "ox"};
  const reloco::array<int, 2> mixed{-4, 8};
  EXPECT_EQ(fmt("{:4u}", microfmt::bar_chart(utf8.as_span(), mixed.as_span())), "\xC5\xBC\xC3\xB3\xC5\x82w      -4\n"
                                                                                "ox   " +
                                                                                    repeat(full, 4) + " 8");

  // The shorter span sets the number of lines.
  EXPECT_EQ(fmt("{:2}", microfmt::bar_chart(labels.as_span(), counts.as_span().first(1))), "rx ## 120");
}
