// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/microfmt.hpp>
#include <microfmt/parsing/number_parse_float.hpp>
#include <microfmt/scan.hpp>
#include <microfmt/scan_reloco.hpp>

#include <cstdint>
#include <string>

namespace {

struct color {
  int rgb{0};
};

} // namespace

template <> struct reloco::from_str_traits<color> {
  static reloco::result<color> parse(reloco::string_view text) noexcept {
    if (text == "red") {
      return color{0xff0000};
    }
    return reloco::unexpected(reloco::error::invalid_argument);
  }
};

TEST(ScanTest, ReadsIntegersAndLiterals) {
  std::uint16_t port = 0;
  microfmt::string_view host;
  auto r = microfmt::scan("example.org:8080", "{}:{}", host, port);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->consumed, 16U);
  EXPECT_EQ(host, "example.org");
  EXPECT_EQ(port, 8080);
}

TEST(ScanTest, RadixSpecs) {
  int a = 0, b = 0, c = 0, d = 0, e = 0;
  auto r = microfmt::scan("ff 101 17 0x1f -42", "{:x} {:b} {:o} {:#x} {:i}", a, b, c, d, e);
  ASSERT_TRUE(r);
  EXPECT_EQ(a, 255);
  EXPECT_EQ(b, 5);
  EXPECT_EQ(c, 15);
  EXPECT_EQ(d, 31);
  EXPECT_EQ(e, -42);
}

TEST(ScanTest, ExplicitIndexesAndEscapedBraces) {
  int first = 0, second = 0;
  auto r = microfmt::scan("{2,1}", "{{{1},{0}}}", first, second);
  ASSERT_TRUE(r);
  EXPECT_EQ(second, 2);
  EXPECT_EQ(first, 1);
}

TEST(ScanTest, WhitespaceRunsMatchFlexibly) {
  int a = 0, b = 0;
  EXPECT_TRUE(microfmt::scan("1 \t\n 2", "{} {}", a, b));
  EXPECT_TRUE(microfmt::scan("1,2", "{},{}", a, b));
  EXPECT_TRUE(microfmt::scan("12", "{:d}", a));
  EXPECT_EQ(a, 12);
}

TEST(ScanTest, BoolAndChar) {
  bool flag = false;
  char ch = '\0';
  ASSERT_TRUE(microfmt::scan("false;x", "{};{}", flag, ch));
  EXPECT_FALSE(flag);
  EXPECT_EQ(ch, 'x');
  auto bad = microfmt::scan("maybe", "{}", flag);
  ASSERT_FALSE(bad);
  EXPECT_EQ(bad.error().code, microfmt::scan_errc::invalid_value);

  for (const char *text : {"1", "TRUE", "Yes", "oN", "y"}) {
    flag = false;
    ASSERT_TRUE(microfmt::scan(text, "{}", flag)) << text;
    EXPECT_TRUE(flag) << text;
  }
  for (const char *text : {"0", "False", "NO", "OFF", "n"}) {
    flag = true;
    ASSERT_TRUE(microfmt::scan(text, "{}", flag)) << text;
    EXPECT_FALSE(flag) << text;
  }
  EXPECT_FALSE(microfmt::scan("onward", "{}", flag));
}

TEST(ScanTest, ScanPrefixReportsConsumed) {
  int value = 0;
  auto r = microfmt::scan_prefix("42px", "{}", value);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->consumed, 2U);
  EXPECT_EQ(value, 42);

  auto whole = microfmt::scan("42px", "{}", value);
  ASSERT_FALSE(whole);
  EXPECT_EQ(whole.error().code, microfmt::scan_errc::trailing);
  EXPECT_EQ(whole.error().offset, 2U);
}

TEST(ScanTest, ErrorsCarryOffsetAndArgument) {
  int a = 0;
  std::uint8_t small = 0;
  auto mismatch = microfmt::scan("1;2", "{}:{}", a, a);
  ASSERT_FALSE(mismatch);
  EXPECT_EQ(mismatch.error().code, microfmt::scan_errc::mismatch);
  EXPECT_EQ(mismatch.error().offset, 1U);

  auto eof = microfmt::scan("1:", "{}:{}", a, a);
  ASSERT_FALSE(eof);
  EXPECT_EQ(eof.error().code, microfmt::scan_errc::eof);
  EXPECT_EQ(eof.error().arg, 1U);

  auto overflow = microfmt::scan("7 300", "{} {}", a, small);
  ASSERT_FALSE(overflow);
  EXPECT_EQ(overflow.error().code, microfmt::scan_errc::invalid_value);
  EXPECT_EQ(overflow.error().detail, microfmt::number_errc::overflow);
  EXPECT_EQ(overflow.error().arg, 1U);
  EXPECT_EQ(overflow.error().offset, 4U);
}

TEST(ScanTest, BadFormatIsReported) {
  int a = 0;
  EXPECT_EQ(microfmt::scan("1", "{} {}", a).error().code, microfmt::scan_errc::bad_format);
  EXPECT_EQ(microfmt::scan("1", "{:z}", a).error().code, microfmt::scan_errc::bad_format);
  EXPECT_EQ(microfmt::scan("1", "{", a).error().code, microfmt::scan_errc::bad_format);
  EXPECT_EQ(microfmt::scan("1", "}", a).error().code, microfmt::scan_errc::bad_format);
}

TEST(ScanTest, StringViewStopsAtNextLiteralOrSpace) {
  microfmt::string_view key, value;
  ASSERT_TRUE(microfmt::scan("name=value", "{}={}", key, value));
  EXPECT_EQ(key, "name");
  EXPECT_EQ(value, "value");
}

TEST(ScanTest, QuotedStringView) {
  microfmt::string_view text;
  int n = 0;
  ASSERT_TRUE(microfmt::scan("\"a b\" 3", "{:q} {}", text, n));
  EXPECT_EQ(text, "a b");
  EXPECT_EQ(n, 3);
  EXPECT_EQ(microfmt::scan("\"a\\nb\"", "{:q}", text).error().code, microfmt::scan_errc::invalid_value);
  EXPECT_EQ(microfmt::scan("\"open", "{:q}", text).error().code, microfmt::scan_errc::eof);
}

TEST(ScanTest, FloatingPoint) {
  double value = 0;
  float small = 0;
  ASSERT_TRUE(microfmt::scan("2.5,-1e2", "{},{}", value, small));
  EXPECT_DOUBLE_EQ(value, 2.5);
  EXPECT_FLOAT_EQ(small, -100.0F);
}

TEST(ScanTest, OwningStringUnescapes) {
  reloco::string plain, quoted;
  ASSERT_TRUE(microfmt::scan("word \"a\\\"b\\n\"", "{} {:q}", plain, quoted));
  EXPECT_EQ(std::string(plain.view().data(), plain.view().size()), "word");
  EXPECT_EQ(std::string(quoted.view().data(), quoted.view().size()), "a\"b\n");
  EXPECT_EQ(microfmt::scan("\"a\\qb\"", "{:q}", quoted).error().code, microfmt::scan_errc::invalid_value);
}

TEST(ScanTest, ViaFromStrBridge) {
  color c;
  int n = 0;
  ASSERT_TRUE(microfmt::scan("red 4", "{} {}", microfmt::via_from_str(c), n));
  EXPECT_EQ(c.rgb, 0xff0000);
  auto bad = microfmt::scan("blue", "{}", microfmt::via_from_str(c));
  ASSERT_FALSE(bad);
  EXPECT_EQ(bad.error().code, microfmt::scan_errc::invalid_value);
}

TEST(ScanTest, RoundTripsFormatOutput) {
  for (std::int64_t original : {std::int64_t{0}, std::int64_t{255}}) {
    const std::string hex = microfmt::format_as<std::string>("{:x}", original);
    std::int64_t back = 1;
    ASSERT_TRUE(microfmt::scan(hex, "{:x}", back));
    EXPECT_EQ(back, original);
  }
}
