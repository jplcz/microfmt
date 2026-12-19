// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstdint>

#include <gtest/gtest.h>

#include <microfmt/formatters/base_views.hpp>
#include <microfmt/microfmt.hpp>

TEST(BaseViewsTest, EncodesBase64WithPadding) {
  const reloco::array<uint8_t, 1> one{'M'};
  const reloco::array<uint8_t, 2> two{'M', 'a'};
  const reloco::array<uint8_t, 3> three{'M', 'a', 'n'};
  microfmt::buffer_sink<16> buffer;

  microfmt::format_to(buffer.as_sink(), "{}", microfmt::base64(one));
  EXPECT_EQ(buffer.view(), "TQ==");

  buffer.reset();
  microfmt::format_to(buffer.as_sink(), "{}", microfmt::base64(two));
  EXPECT_EQ(buffer.view(), "TWE=");

  buffer.reset();
  microfmt::format_to(buffer.as_sink(), "{}", microfmt::base64(three));
  EXPECT_EQ(buffer.view(), "TWFu");
}

TEST(BaseViewsTest, GroupsBinaryWithCustomSeparators) {
  microfmt::buffer_sink<32> buffer;

  microfmt::format_to(buffer.as_sink(), "{}", microfmt::bin_grouped(uint8_t{0xa5}, 2, ':'));
  EXPECT_EQ(buffer.view(), "0b10:10:01:01");

  buffer.reset();
  microfmt::format_to(buffer.as_sink(), "{}", microfmt::bin_grouped(uint8_t{0xa5}, 0));
  EXPECT_EQ(buffer.view(), "0b10100101");
}

namespace {
microfmt::span<const uint8_t> foobar_prefix(std::size_t n) {
  static constexpr reloco::array<uint8_t, 6> foobar = {'f', 'o', 'o', 'b', 'a', 'r'};
  return microfmt::span<const uint8_t>(foobar).first(n);
}
} // namespace

TEST(Base32Test, Rfc4648Vectors) {
  constexpr reloco::array<const char *, 7> expected = {
      "", "MY======", "MZXQ====", "MZXW6===", "MZXW6YQ=", "MZXW6YTB", "MZXW6YTBOI======"};
  for (std::size_t n = 0; n <= 6; ++n) {
    microfmt::buffer_sink<64> buf;
    microfmt::format_to(buf.as_sink(), "{}", microfmt::base32(foobar_prefix(n)));
    EXPECT_EQ(buf.view(), expected[n]) << n;
  }
}

TEST(Base32Test, Rfc4648ExtendedHexVectors) {
  constexpr reloco::array<const char *, 7> expected = {
      "", "CO======", "CPNG====", "CPNMU===", "CPNMUOG=", "CPNMUOJ1", "CPNMUOJ1E8======"};
  for (std::size_t n = 0; n <= 6; ++n) {
    microfmt::buffer_sink<64> buf;
    microfmt::format_to(buf.as_sink(), "{}", microfmt::base32hex(foobar_prefix(n)));
    EXPECT_EQ(buf.view(), expected[n]) << n;
  }
}

TEST(Base32Test, WithoutPadding) {
  microfmt::buffer_sink<64> buf;
  microfmt::format_to(buf.as_sink(), "{} {}", microfmt::base32(foobar_prefix(1), false),
                      microfmt::base32hex(foobar_prefix(6), false));
  EXPECT_EQ(buf.view(), "MY CPNMUOJ1E8");
}
