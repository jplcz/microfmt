// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/reloco.hpp>
#include <microfmt/formatters/wide_string.hpp>
#include <microfmt/microfmt.hpp>

#include <cstdint>
#include <string_view>

#define EXPECT_FMT(expected, ...)                                                                                      \
  do {                                                                                                                 \
    microfmt::buffer_sink<256> buf_;                                                                                   \
    microfmt::format_to(buf_.as_sink(), __VA_ARGS__);                                                                  \
    EXPECT_EQ(buf_.view(), expected);                                                                                  \
  } while (0)

using microfmt::as_wide_string;

TEST(WideStringTest, Utf16LiteralBecomesUtf8) {
  EXPECT_FMT("h\xC3\xA9llo \xF0\x9F\x98\x80", "{}", as_wide_string(u"h\u00e9llo \U0001F600"));
}

TEST(WideStringTest, Utf32AndWideLiterals) {
  EXPECT_FMT("z\xC3\x9F", "{}", as_wide_string(U"z\u00df"));
  EXPECT_FMT("wide \xE2\x82\xAC", "{}", as_wide_string(L"wide \u20ac"));
}

TEST(WideStringTest, UnpairedSurrogateIsReplaced) {
  const reloco::array<char16_t, 4> text{u'a', 0xD800, u'b', 0xDC00};
  EXPECT_FMT("a\xEF\xBF\xBD"
             "b\xEF\xBF\xBD",
             "{}", as_wide_string(reloco::span<const char16_t>(text)));
}

TEST(WideStringTest, OutOfRangeUtf32IsReplaced) {
  const reloco::array<char32_t, 3> text{0x110000, U'x', 0xDFFF};
  EXPECT_FMT("\xEF\xBF\xBDx\xEF\xBF\xBD", "{}", as_wide_string(reloco::span<const char32_t>(text)));
}

TEST(WideStringTest, DebugEscapesNonAsciiAndShowsBadUnits) {
  const reloco::array<char16_t, 5> text{u'a', 0xD800, u'"', u'\n', 0x00E9};
  EXPECT_FMT(R"("a\u{d800}\"\n\u{e9}")", "{:?}", as_wide_string(reloco::span<const char16_t>(text)));
  EXPECT_FMT(R"("\u{1f600}")", "{:?}", as_wide_string(u"\U0001F600"));
}

TEST(WideStringTest, PointerLengthAndNull) {
  RELOCO_UNSAFE("p points to a NUL-terminated literal; the null pointer is the documented (null) case") {
    const char16_t *p = u"abc";
    EXPECT_FMT("abc", "{}", as_wide_string(p));
    EXPECT_FMT("(null)", "{}", as_wide_string(static_cast<const char16_t *>(nullptr)));
  }
  EXPECT_FMT("ab", "{}", as_wide_string(microfmt::span<const char16_t>(u"abc").first(2)));
  EXPECT_FMT("", "{}", as_wide_string(u""));
}

TEST(WideStringTest, ExplicitLengthKeepsEmbeddedNul) {
  const reloco::array<char16_t, 3> text{u'a', 0, u'b'};
  EXPECT_FMT(microfmt::string_view("a\0b", 3), "{}", as_wide_string(reloco::span<const char16_t>(text)));
}

TEST(WideStringTest, RelocoViewsAndStrings) {
  EXPECT_FMT("view", "{}", reloco::basic_string_view<char16_t>(u"view"));
  EXPECT_FMT("\xC3\xA9", "{}", reloco::basic_string_view<char32_t>(U"\u00E9"));
  EXPECT_FMT(R"("q")", "{:?}", reloco::basic_string_view<char16_t>(u"q"));
}

TEST(WideStringTest, StdViews) {
  EXPECT_FMT("std16", "{}", std::u16string_view(u"std16"));
  EXPECT_FMT("std32", "{}", std::u32string_view(U"std32"));
#if MICROFMT_HAS_STD_WSTRING_VIEW
  EXPECT_FMT("stdw", "{}", std::wstring_view(L"stdw"));
#endif
}

TEST(WideStringTest, LongTextCrossesTheBatchBuffer) {
  reloco::array<char16_t, 199> text{};
  for (std::size_t i = 0; i < text.size(); ++i) {
    text[i] = (i % 2 == 0) ? u'x' : char16_t{0x00E9};
  }
  microfmt::buffer_sink<512> buf;
  microfmt::format_to(buf.as_sink(), "{}", as_wide_string(microfmt::span<const char16_t>(text)));
  EXPECT_EQ(buf.view().size(), 100U + 99U * 2U);
}

TEST(WideStringTest, SingleWideCharactersKeepNumericFormatting) { EXPECT_FMT("97", "{}", u'a'); }
