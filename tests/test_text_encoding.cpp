// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/text_encoding.hpp>
#include <microfmt/microfmt.hpp>

#define EXPECT_FMT(expected, ...)                                                                                      \
  do {                                                                                                                 \
    microfmt::buffer_sink<256> buf_;                                                                                   \
    microfmt::format_to(buf_.as_sink(), __VA_ARGS__);                                                                  \
    EXPECT_EQ(buf_.view(), expected);                                                                                  \
  } while (0)

using microfmt::percent_mode;

TEST(PercentEncodedTest, ComponentKeepsOnlyUnreserved) {
  EXPECT_FMT("AZaz09-._~", "{}", microfmt::percent_encoded("AZaz09-._~"));
  EXPECT_FMT("a%20b%26c%2F%3F%3D%2A", "{}", microfmt::percent_encoded("a b&c/?=*"));
  EXPECT_FMT("%C3%A9%00", "{}", microfmt::percent_encoded(microfmt::string_view("\xC3\xA9\0", 3)));
  EXPECT_FMT("", "{}", microfmt::percent_encoded(""));
}

TEST(PercentEncodedTest, PathKeepsSlashes) {
  EXPECT_FMT("/usr/my%20dir/~x", "{}", microfmt::percent_encoded("/usr/my dir/~x", percent_mode::path));
}

TEST(PercentEncodedTest, FormUsesPlusAndWhatwgSet) {
  EXPECT_FMT("a+b%26c%2F%7E*-._", "{}", microfmt::percent_encoded("a b&c/~*-._", percent_mode::form));
}

TEST(CsvFieldTest, PlainFieldsStayBare) {
  EXPECT_FMT("plain text", "{}", microfmt::csv_field("plain text"));
  EXPECT_FMT("", "{}", microfmt::csv_field(""));
  EXPECT_FMT("a,b", "{}", microfmt::csv_field("a,b", '\t'));
}

TEST(CsvFieldTest, QuotesWhenNeeded) {
  EXPECT_FMT("\"a,b\"", "{}", microfmt::csv_field("a,b"));
  EXPECT_FMT("\"say \"\"hi\"\"\"", "{}", microfmt::csv_field("say \"hi\""));
  EXPECT_FMT("\"two\nlines\"", "{}", microfmt::csv_field("two\nlines"));
  EXPECT_FMT("\"cr\r\"", "{}", microfmt::csv_field("cr\r"));
  EXPECT_FMT("\" pad\"", "{}", microfmt::csv_field(" pad"));
  EXPECT_FMT("\"pad \"", "{}", microfmt::csv_field("pad "));
  EXPECT_FMT("\"a\tb\"", "{}", microfmt::csv_field("a\tb", '\t'));
  EXPECT_FMT("\"x\"", "{}", microfmt::csv_field("x", ',', true));
  EXPECT_FMT("\"\"", "{}", microfmt::csv_field("", ',', true));
}

TEST(ShellQuotedTest, SafeWordsStayBare) {
  EXPECT_FMT("safe/path-1.txt", "{}", microfmt::shell_quoted("safe/path-1.txt"));
  EXPECT_FMT("user@host:80,a=b+c%", "{}", microfmt::shell_quoted("user@host:80,a=b+c%"));
}

TEST(ShellQuotedTest, EverythingElseIsSingleQuoted) {
  EXPECT_FMT("''", "{}", microfmt::shell_quoted(""));
  EXPECT_FMT("'my file'\"'\"'s.txt'", "{}", microfmt::shell_quoted("my file's.txt"));
  EXPECT_FMT("'$HOME'", "{}", microfmt::shell_quoted("$HOME"));
  EXPECT_FMT("'~user'", "{}", microfmt::shell_quoted("~user"));
  EXPECT_FMT("'a\nb'", "{}", microfmt::shell_quoted("a\nb"));
  EXPECT_FMT("''\"'\"''", "{}", microfmt::shell_quoted("'"));
}
