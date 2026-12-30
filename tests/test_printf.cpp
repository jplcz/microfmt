// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/floating.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/printf.hpp>
#include <microfmt/printf_stdio.hpp>

#include <cstdint>
#include <string>

namespace {

enum class level : std::uint8_t { warn = 3 };

template <typename... Args> std::string pf(microfmt::string_view fmt, const Args &...args) {
  return microfmt::printf_as<std::string>(fmt, args...);
}

} // namespace

TEST(PrintfTest, IntegersAnyWidth) {
  EXPECT_EQ(pf("%d|%i|%u", 42, std::int8_t{-5}, std::uint64_t{18446744073709551615ULL}), "42|-5|18446744073709551615");
  EXPECT_EQ(pf("%ld %lld %hhd %zu", 7L, 8LL, 9, std::size_t{10}), "7 8 9 10");
  EXPECT_EQ(pf("%d %d %c", true, level::warn, 'x'), "1 3 x");
}

TEST(PrintfTest, UnsignedConversionsUseOwnWidth) {
  EXPECT_EQ(pf("%x", std::int8_t{-1}), "ff");
  EXPECT_EQ(pf("%X", 255), "FF");
  EXPECT_EQ(pf("%o|%b|%B", 8, 5, 5), "10|101|101");
  EXPECT_EQ(pf("%#x|%#o|%#b|%#x", 255, 8, 5, 0), "0xff|010|0b101|0");
  EXPECT_EQ(pf("%u", -1), "4294967295");
}

TEST(PrintfTest, FlagsWidthPrecision) {
  EXPECT_EQ(pf("[%5d][%-5d][%05d][%+d][% d]", 42, 42, 42, 42, 42), "[   42][42   ][00042][+42][ 42]");
  EXPECT_EQ(pf("[%05d][%.3d][%8.3d][%-8.3d]", -42, 7, 7, 7), "[-0042][007][     007][007     ]");
  EXPECT_EQ(pf("[%.0d][%5.0d]", 0, 0), "[][     ]");
  EXPECT_EQ(pf("[%#06x][%-#6x]", 255, 255), "[0x00ff][0xff  ]");
}

TEST(PrintfTest, StringsAndChars) {
  const std::string s = "world";
  EXPECT_EQ(pf("%s %s %s", "hi", s, microfmt::string_view("sv")), "hi world sv");
  EXPECT_EQ(pf("[%8s][%-8s][%.3s]", "abc", "abc", "abcdef"), "[     abc][abc     ][abc]");
  const char *null_text = nullptr;
  EXPECT_EQ(pf("%s", null_text), "(null)");
  EXPECT_EQ(pf("[%3c][%-3c]", 'a', 'b'), "[  a][b  ]");
}

TEST(PrintfTest, Pointers) {
  int x = 0;
  const std::string text = pf("%p", &x);
  EXPECT_EQ(text.substr(0, 2), "0x");
  EXPECT_EQ(pf("%p", nullptr), "(nil)");
}

TEST(PrintfTest, StarAndPositional) {
  EXPECT_EQ(pf("[%*d][%-*d][%*d]", 5, 1, 5, 2, -4, 3), "[    1][2    ][3   ]");
  EXPECT_EQ(pf("[%.*s]", 2, "abcdef"), "[ab]");
  EXPECT_EQ(pf("%2$s %1$s %2$s", "a", "b"), "b a b");
  EXPECT_EQ(pf("100%%"), "100%");
}

#ifdef RELOCO_ENABLE_FLOAT
TEST(PrintfTest, Floats) {
  EXPECT_EQ(pf("%.2f|%8.3f|%-8.1f|", 3.14159, 2.5, 1.25), "3.14|   2.500|1.2     |");
  EXPECT_EQ(pf("%e %g", 1500.0, 0.5f), "1.500000e+03 0.5");
  EXPECT_EQ(pf("%+.1f %08.2f", 1.0, -3.5), "+1.0 -0003.50");
}
#endif

TEST(PrintfTest, ErrorsAreReportedNotUndefined) {
  std::string out;
  auto sink_to = [](std::string &to, microfmt::string_view fmt, auto... args) {
    to.clear();
    auto it = std::back_inserter(to);
    microfmt::iterator_sink<decltype(it)> s(it);
    return microfmt::printf_to(s.as_sink(), fmt, args...);
  };

  auto r = sink_to(out, "ab %d", "text");
  EXPECT_EQ(r.error, microfmt::printf_errc::type_mismatch);
  EXPECT_EQ(r.offset, 3U);
  EXPECT_EQ(out, "ab ");

  EXPECT_EQ(sink_to(out, "%d %d", 1).error, microfmt::printf_errc::too_few_args);
  r = sink_to(out, "%d", 1, 2);
  EXPECT_EQ(r.error, microfmt::printf_errc::too_many_args);
  EXPECT_EQ(out, "1");
  EXPECT_EQ(sink_to(out, "%n", 1).error, microfmt::printf_errc::unsupported);
  EXPECT_EQ(sink_to(out, "%y", 1).error, microfmt::printf_errc::bad_spec);
  EXPECT_EQ(sink_to(out, "100%").error, microfmt::printf_errc::bad_spec);
  EXPECT_EQ(sink_to(out, "%d %1$d", 1).error, microfmt::printf_errc::bad_spec);
  EXPECT_EQ(sink_to(out, "%s", 1).error, microfmt::printf_errc::type_mismatch);
  EXPECT_EQ(sink_to(out, "%f", 1).error, microfmt::printf_errc::type_mismatch);
#ifdef RELOCO_ENABLE_FLOAT
  EXPECT_EQ(sink_to(out, "%d", 1.5).error, microfmt::printf_errc::type_mismatch);
#endif
}

TEST(PrintfTest, SnprintfTruncatesAndReportsFullLength) {
  std::string storage(8, 'x');
  auto r = microfmt::snprintf(storage.data(), storage.size(), "value=%d", 123456);
  EXPECT_TRUE(r);
  EXPECT_EQ(r.written, 12U);
  EXPECT_STREQ(storage.c_str(), "value=1");

  auto small = microfmt::snprintf(storage.data(), 0, "%d", 5);
  EXPECT_EQ(small.written, 1U);
}

TEST(PrintfTest, CompileTimeCheckedOverload) {
  std::string out;
  auto it = std::back_inserter(out);
  microfmt::iterator_sink<decltype(it)> s(it);
  auto r = microfmt::printf_to(s.as_sink(), MICROFMT_STRING("%-4d|%s|%.3x"), 7, "ok", 0x2AU);
  EXPECT_TRUE(r);
  EXPECT_EQ(out, "7   |ok|02a");
}

TEST(PrintfTest, StdioOverlayWritesToFile) {
  auto file = microfmt::owned_c_file::temporary();
  ASSERT_TRUE(file);
  auto r = microfmt::fprintf(file->borrow(), "%s=%d", "n", 5);
  EXPECT_TRUE(r);
  EXPECT_EQ(r.written, 3U);
  EXPECT_TRUE(microfmt::printf("").error == microfmt::printf_errc::ok);
}
