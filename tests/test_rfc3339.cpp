// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/chrono.hpp>
#include <microfmt/formatters/rfc3339.hpp>
#include <microfmt/microfmt.hpp>

#include <chrono>
#include <cstdint>
#include <ctime>

#define EXPECT_FMT(expected, ...)                                                                                      \
  do {                                                                                                                 \
    microfmt::buffer_sink<128> buf_;                                                                                   \
    microfmt::format_to(buf_.as_sink(), __VA_ARGS__);                                                                  \
    EXPECT_EQ(buf_.view(), expected);                                                                                  \
  } while (0)

using microfmt::rfc3339;

TEST(Rfc3339Test, EpochAndKnownInstants) {
  EXPECT_FMT("1970-01-01T00:00:00Z", "{}", rfc3339(0));
  EXPECT_FMT("2023-11-14T22:13:20Z", "{}", rfc3339(1700000000));
  EXPECT_FMT("2000-02-29T12:00:00Z", "{}", rfc3339(951825600));
  EXPECT_FMT("1969-12-31T23:59:59Z", "{}", rfc3339(-1));
}

TEST(Rfc3339Test, SubSecondDigitsAreTruncated) {
  EXPECT_FMT("2023-11-14T22:13:20.999Z", "{}", rfc3339(1700000000, 999999999, 3));
  EXPECT_FMT("2023-11-14T22:13:20.123456789Z", "{}", rfc3339(1700000000, 123456789, 9));
  EXPECT_FMT("2023-11-14T22:13:20.1Z", "{}", rfc3339(1700000000, 123456789, 1));
  EXPECT_FMT("2023-11-14T22:13:20.000001Z", "{:.6}", rfc3339(1700000000, 1999));
  EXPECT_FMT("2023-11-14T22:13:20Z", "{:.0}", rfc3339(1700000000, 123456789, 9));
  EXPECT_FMT("2023-11-14T22:13:20.123456789Z", "{}", rfc3339(1700000000, 123456789, 42));
}

TEST(Rfc3339Test, NanosecondOverflowCarries) {
  EXPECT_FMT("2023-11-14T22:13:21.5Z", "{}", rfc3339(1700000000, 1500000000, 1));
}

TEST(Rfc3339Test, UtcOffsets) {
  EXPECT_FMT("2023-11-14T23:13:20+01:00", "{}", rfc3339(1700000000, 0, 0, 60));
  EXPECT_FMT("2023-11-14T16:43:20-05:30", "{}", rfc3339(1700000000, 0, 0, -330));
  EXPECT_FMT("1970-01-01T23:59:00+23:59", "{}", rfc3339(0, 0, 0, 5000));
  EXPECT_FMT("1969-12-31T00:01:00-23:59", "{}", rfc3339(0, 0, 0, -5000));
}

TEST(Rfc3339Test, YearsOutsideFourDigitsAreExpanded) {
  EXPECT_FMT("0001-01-01T00:00:00Z", "{}", rfc3339(-62135596800));
  EXPECT_FMT("0000-12-31T00:00:00Z", "{}", rfc3339(-62135596800 - 86400));
  EXPECT_FMT("-0001-12-31T23:59:59Z", "{}", rfc3339(-62167219201));
  EXPECT_FMT("9999-12-31T23:59:59Z", "{}", rfc3339(253402300799));
  EXPECT_FMT("+10000-01-01T00:00:00Z", "{}", rfc3339(253402300800));
}

TEST(Rfc3339Test, ExtremeSecondsDoNotOverflow) {
  microfmt::buffer_sink<128> buf;
  microfmt::format_to(buf.as_sink(), "{} {}", rfc3339(INT64_MAX, 999999999, 9, 60), rfc3339(INT64_MIN, 0, 0, -60));
  EXPECT_FALSE(buf.view().empty());
}

TEST(Rfc3339Test, TimespecLike) {
  const timespec ts{1700000000, 123456789};
  EXPECT_FMT("2023-11-14T22:13:20.123Z", "{}", rfc3339(ts));
  EXPECT_FMT("2023-11-14T22:13:20.123456789Z", "{}", rfc3339(ts, 9));
  EXPECT_FMT("1970-01-01T00:00:04.999999999Z", "{}", rfc3339(timespec{5, -1}, 9));
  EXPECT_FMT("1970-01-01T00:00:07.000Z", "{}", rfc3339(timespec{5, 2000000000}));
}

TEST(Rfc3339Test, SystemClockTimePoints) {
  using namespace std::chrono;
  EXPECT_FMT("2023-11-14T22:13:20.000Z", "{}", rfc3339(system_clock::time_point(seconds(1700000000))));
  EXPECT_FMT("2023-11-15T00:13:20.123456+02:00", "{}",
             rfc3339(time_point<system_clock, microseconds>(microseconds(1700000000123456)), 6, 120));
  EXPECT_FMT("1969-12-31T23:59:59.500Z", "{}", rfc3339(time_point<system_clock, milliseconds>(milliseconds(-500))));
}

TEST(Rfc3339Test, ChronoFormatterWritesNegativeYearsWithSign) {
  using namespace std::chrono;
  EXPECT_FMT("-0001-12-31T23:59:59.000Z", "{}", time_point<system_clock, seconds>(seconds(-62167219201)));
}
