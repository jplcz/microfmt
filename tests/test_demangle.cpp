// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/inspector/demangle.hpp>
#include <microfmt/microfmt.hpp>

#include <string>

namespace {

template <typename Fn> std::string render(Fn fn, microfmt::string_view in) {
  microfmt::buffer_sink<256> buf;
  fn(in, buf.as_sink());
  return std::string(buf.view().to_std());
}

#define EXPECT_TYPE(expected, mangled)                                                                                 \
  EXPECT_EQ(render(microfmt::itanium_demangler::format_type, mangled), std::string(expected))
#define EXPECT_SYMBOL(expected, mangled)                                                                               \
  EXPECT_EQ(render(microfmt::itanium_demangler::format_symbol, mangled), std::string(expected))

TEST(DemangleTest, TypeNamesAsTypeInfoReturnsThem) {
  EXPECT_TYPE("ns::Derived", "N2ns7DerivedE");
  EXPECT_TYPE("Plain", "5Plain");
  EXPECT_TYPE("ns::in::X", "N2ns2in1XE");
  EXPECT_TYPE("std::exception", "St9exception");
  EXPECT_TYPE("int", "i");
  EXPECT_TYPE("Local", "*5Local"); // GCC's compare-by-address marker is skipped
  EXPECT_TYPE("(anonymous namespace)::Hidden", "*N12_GLOBAL__N_16HiddenE");
}

TEST(DemangleTest, LiteralTemplateArguments) {
  EXPECT_TYPE("ns::Tmpl<int, 3>", "N2ns4TmplIiLi3EEE");
  EXPECT_TYPE("A<true, -2u, (char)65>", "N1AILb1ELjn2ELc65EEE");
  EXPECT_TYPE("A<false, 7ul, 9ll>", "1AILb0ELm7ELx9EE");
}

TEST(DemangleTest, UnsupportedOrMalformedTypesFallBackToTheRawName) {
  EXPECT_TYPE("PKN2ns4TmplIPNS_2in1XELi1EEE", "PKN2ns4TmplIPNS_2in1XELi1EEE"); // back-reference S_
  EXPECT_TYPE("N2ns7Derived", "N2ns7Derived");                                 // unterminated
  EXPECT_TYPE("5Plainjunk", "5Plainjunk");                                     // trailing input
  EXPECT_TYPE("", "");
}

// 2^64 - 20: a name of that length led back to its own start, and was printed for ever.
TEST(DemangleTest, LengthsThatWrapAroundAreRefused) {
  EXPECT_SYMBOL("_ZN18446744073709551596aE", "_ZN18446744073709551596aE");
  EXPECT_SYMBOL("_ZN4294967276aE", "_ZN4294967276aE");
  EXPECT_SYMBOL("_ZN99999999999999999999999999aE", "_ZN99999999999999999999999999aE");
}

TEST(DemangleTest, SymbolsFallBackWithoutPartialOutput) {
  EXPECT_SYMBOL("ns::foo(int)", "_ZN2ns3fooEi");
  EXPECT_SYMBOL("_ZN2ns3fooE?", "_ZN2ns3fooE?");
  EXPECT_SYMBOL("not_mangled", "not_mangled");
  EXPECT_SYMBOL("(anonymous namespace)::f()", "_ZN12_GLOBAL__N_11fEv");
}

} // namespace
