// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <iterator>
#include <map>
#include <microfmt/formatters/map_view.hpp>
#include <microfmt/microfmt.hpp>
#include <utility>

TEST(MapViewTest, FormatsStandardMapWithDefaultExtractors) {
  microfmt::buffer_sink<128> output;
  const std::map<int, const char *> states{{1, "boot"}, {3, "ready"}, {7, "fault"}};

  microfmt::format_to(output.as_sink(), "{}", microfmt::map_view(states));

  EXPECT_EQ(output.view(), "{1: boot, 3: ready, 7: fault}");
}

TEST(MapViewTest, SupportsDelimiterAndForwardedElementSpecifiers) {
  microfmt::buffer_sink<128> output;
  const std::map<uint16_t, uint16_t> registers{{0x0001, 0x00A1}, {0x000F, 0xBEEF}};

  microfmt::format_to(output.as_sink(), "{:b04X}", microfmt::map_view(registers));
  EXPECT_EQ(output.view(), "[0001: 00A1, 000F: BEEF]");

  output.reset();
  microfmt::format_to(output.as_sink(), "{:n02x}", microfmt::map_view(registers));
  EXPECT_EQ(output.view(), "01: a1, 0f: beef");
}

TEST(MapViewTest, SupportsSubspansAndCustomExtractors) {
  microfmt::buffer_sink<128> output;
  const microfmt::array<std::pair<uint8_t, int>, 3> samples{{{2, 3305}, {3, 3080}, {4, 1812}}};
  const microfmt::span<const std::pair<uint8_t, int>> tail = samples.as_span().subspan(1);

  const auto view = microfmt::map_view(
      tail, [](const auto &sample) noexcept { return sample.first; },
      [](const auto &sample) noexcept { return sample.second; });

  microfmt::format_to(output.as_sink(), "{:c}", view);

  EXPECT_EQ(output.view(), "{3: 3080, 4: 1812}");
}

TEST(MapViewTest, SpansNeedNoExtractors) {
  const microfmt::array<std::pair<uint8_t, int>, 3> samples{{{2, 3305}, {3, 3080}, {4, 1812}}};
  const auto out = microfmt::format<64>("{}", microfmt::map_view(samples.as_span().first(2)));
  EXPECT_EQ(out.view(), "{2: 3305, 3: 3080}");
}

TEST(MapViewTest, IteratorPairsAreUnsafe) {
  RELOCO_UNSAFE("samples outlives the view, and begin()..end() is its whole range") {
    const std::map<int, int> samples{{1, 10}, {2, 20}};
    const auto view = microfmt::map_view(std::next(samples.begin()), samples.end());
    const auto out = microfmt::format<64>("{}", view);
    EXPECT_EQ(out.view(), "{2: 20}");
  }
}
