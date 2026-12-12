// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/engineering.hpp>
#include <microfmt/formatters/units.hpp>
#include <microfmt/microfmt.hpp>

#include <cstdint>
#include <limits>

#define EXPECT_FMT(expected, ...)                                                                                      \
  do {                                                                                                                 \
    microfmt::buffer_sink<128> buf_;                                                                                   \
    microfmt::format_to(buf_.as_sink(), __VA_ARGS__);                                                                  \
    EXPECT_EQ(buf_.view(), expected);                                                                                  \
  } while (0)

using microfmt::eng;
using microfmt::si;

TEST(SiTest, LargeAndSmallPrefixes) {
  EXPECT_FMT("4.70 k\xCE\xA9", "{}", si(4700.0, "\xCE\xA9"));
  EXPECT_FMT("3.30 \xC2\xB5"
             "F",
             "{}", si(0.0000033, "F"));
  EXPECT_FMT("100.00 mA", "{}", si(0.1, "A"));
  EXPECT_FMT("2.40 GHz", "{}", si(2.4e9, "Hz"));
  EXPECT_FMT("47.00 pF", "{}", si(47e-12, "F"));
  EXPECT_FMT("12.5 V", "{}", si(12.5, "V", 1));
  EXPECT_FMT("1.50 V", "{}", si(1.5f, "V"));
}

TEST(SiTest, NegativeValues) {
  EXPECT_FMT("-400.00 \xC2\xB5"
             "A",
             "{}", si(-0.0004, "A"));
  EXPECT_FMT("-1.20 kV", "{}", si(-1200.0, "V"));
}

TEST(SiTest, RoundingCarriesToNextPrefix) {
  EXPECT_FMT("1.00 kHz", "{}", si(999.996, "Hz"));
  EXPECT_FMT("999.99 Hz", "{}", si(999.994, "Hz"));
  EXPECT_FMT("999.99 m", "{}", si(0.99999));
  EXPECT_FMT("1.00", "{}", si(0.999996));
  EXPECT_FMT("1 k", "{:.0}", si(999.5));
}

TEST(SiTest, SpecOptions) {
  EXPECT_FMT("2.2 uF", "{:a.1}", si(2.2e-6, "F"));
  EXPECT_FMT("4.700 k", "{:.3}", si(4700.0));
}

TEST(SiTest, ZeroAndNoUnit) {
  EXPECT_FMT("0.00", "{}", si(0.0));
  EXPECT_FMT("0.00 V", "{}", si(0.0, "V"));
  EXPECT_FMT("1.00 \xC2\xB5", "{}", si(1e-6));
}

TEST(SiTest, RangeEnds) {
  EXPECT_FMT("1.00 QB", "{}", si(1e30, "B"));
  EXPECT_FMT("1.00 q", "{}", si(1e-30));
  EXPECT_FMT("1.00e+40 W", "{}", si(1e40, "W"));
  EXPECT_FMT("inf V", "{}", si(std::numeric_limits<double>::infinity(), "V"));
  EXPECT_FMT("nan", "{}", si(std::numeric_limits<double>::quiet_NaN()));
}

TEST(EngTest, ExponentIsAMultipleOfThree) {
  EXPECT_FMT("4.70e3", "{}", eng(4700.0));
  EXPECT_FMT("-47.00e-6", "{}", eng(-0.000047));
  EXPECT_FMT("1.50e0", "{}", eng(1.5));
  EXPECT_FMT("123.456e3", "{:.3}", eng(123456.0));
  EXPECT_FMT("1.00e3", "{}", eng(999.999));
  EXPECT_FMT("0.00e0", "{}", eng(0.0));
  EXPECT_FMT("1.00e+300", "{}", eng(1e300));
}

TEST(AutoSiTest, ReachesExa) {
  EXPECT_FMT("18.44 EB", "{}", microfmt::auto_si(UINT64_MAX, "B"));
  EXPECT_FMT("15.99 EiB", "{}", microfmt::auto_bytes(UINT64_MAX));
  EXPECT_FMT("1.00 PB", "{}", microfmt::auto_si(uint64_t{1000000000000000}, "B"));
}
