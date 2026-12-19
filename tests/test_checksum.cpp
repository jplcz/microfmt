// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/checksum.hpp>
#include <microfmt/microfmt.hpp>

#include <cstddef>
#include <cstdint>

#define EXPECT_FMT(expected, ...)                                                                                      \
  do {                                                                                                                 \
    microfmt::buffer_sink<128> buf_;                                                                                   \
    microfmt::format_to(buf_.as_sink(), __VA_ARGS__);                                                                  \
    EXPECT_EQ(buf_.view(), expected);                                                                                  \
  } while (0)

TEST(ChecksumTest, CrcCheckValues) {
  EXPECT_FMT("cbf43926", "{}", microfmt::crc32_of("123456789"));
  EXPECT_FMT("e3069283", "{}", microfmt::crc32c_of("123456789"));
  EXPECT_FMT("4b37", "{}", microfmt::checksum_of<reloco::crc16_modbus>("123456789"));
  EXPECT_FMT("f4", "{}", microfmt::checksum_of<reloco::crc8>("123456789"));
  EXPECT_FMT("995dc9bbdf1939fa", "{}", microfmt::checksum_of<reloco::crc64_xz>("123456789"));
}

TEST(ChecksumTest, TableCrcMatchesBitwise) {
  using table_crc32 = reloco::crc<reloco::crc32_params, reloco::crc_mode::table>;
  EXPECT_FMT("cbf43926", "{}", microfmt::checksum_of<table_crc32>("123456789"));
}

TEST(ChecksumTest, ByteSpans) {
  const reloco::array<uint8_t, 9> digits{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_FMT("cbf43926", "{}", microfmt::crc32_of(microfmt::span<const uint8_t>(digits)));
  EXPECT_FMT("cbf43926", "{}", microfmt::crc32_of(microfmt::span<const uint8_t>(digits).as_bytes()));
  EXPECT_FMT("00000000", "{}", microfmt::crc32_of(""));
}

TEST(ChecksumTest, Xxh64) {
  EXPECT_FMT("ef46db3751d8e999", "{}", microfmt::xxh64_of(""));
  EXPECT_FMT("d24ec4f1a98c6e5b", "{}", microfmt::xxh64_of("a"));
}

TEST(ChecksumTest, Presentation) {
  EXPECT_FMT("0xcbf43926", "{:#}", microfmt::crc32_of("123456789"));
  EXPECT_FMT("CBF43926", "{:X}", microfmt::crc32_of("123456789"));
  EXPECT_FMT("0XCBF43926", "{:#X}", microfmt::crc32_of("123456789"));
  EXPECT_FMT("000000ff", "{}", microfmt::as_digest(0xFF, 32));
  EXPECT_FMT("5", "{}", microfmt::as_digest(5, 0));
  EXPECT_FMT("0000000000000005", "{}", microfmt::as_digest(5, 99));
}
