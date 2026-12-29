// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/log/logger.hpp>
#include <microfmt/sinks/flash_log_sink.hpp>
#include <microfmt/sinks/packed_log_sink.hpp>

#include <reloco/array.hpp>
#include <reloco/cell.hpp>
#include <reloco/flash_log.hpp>
#include <reloco/inflate.hpp>
#include <reloco/span.hpp>

#include <cstddef>
#include <string>

namespace {

namespace log = microfmt::log;

constexpr std::size_t sector = 1024;
constexpr std::size_t sectors = 4;

struct memory {
  reloco::array<std::byte, sector * sectors> cells{};
  reloco::cell<bool> broken{false};
  memory() { cells.as_span().fill(std::byte{0xFF}); }
};

/** NOR flash: programming only clears bits. */
class RELOCO_POINTER driver {
public:
  explicit driver(memory &m RELOCO_LIFETIMEBOUND) noexcept : m_(m) {}
  [[nodiscard]] static reloco::flash_geometry geometry() noexcept { return {sector, sectors, 4}; }
  [[nodiscard]] reloco::result<void> read(std::size_t at, reloco::span<std::byte> out) noexcept {
    out.copy_from(m_.cells.as_span().subspan(at, out.size()));
    return {};
  }
  [[nodiscard]] reloco::result<void> program(std::size_t at, reloco::span<const std::byte> data) noexcept {
    if (m_.broken.get()) {
      return reloco::unexpected(reloco::error::io_error);
    }
    const auto to = m_.cells.as_span().subspan(at, data.size());
    for (std::size_t i = 0; i < data.size(); ++i) {
      to[i] &= data[i];
    }
    return {};
  }
  [[nodiscard]] reloco::result<void> erase(std::size_t n) noexcept {
    m_.cells.as_span().subspan(n * sector, sector).fill(std::byte{0xFF});
    return {};
  }

private:
  memory &m_;
};
using flash_log = reloco::flash_log<driver>;

struct text {
  std::string s{};
  void write(microfmt::string_view v) noexcept {
    for (const char c : v) {
      s += c;
    }
  }
};

} // namespace

TEST(FlashLogSink, KeepsRecords) {
  memory m;
  {
    auto flash = flash_log::open(driver(m));
    ASSERT_TRUE(flash.has_value());
    const log::flash_log_sink keep(*flash, log::line_encoder{}, log::level::warn);
    const log::logger logger("app", keep.as_sink());
    logger.info("not kept");
    logger.warn("low {}", 7);
    logger.error("bad");
    EXPECT_EQ(keep.dropped(), 0U);
  }
  auto flash = flash_log::open(driver(m)); // a restart
  ASSERT_TRUE(flash.has_value());
  const log::flash_log_sink keep(*flash);
  const log::logger logger("app", keep.as_sink());
  reloco::flash_log_position at;
  reloco::array<char, 256> buffer{};
  text out;
  EXPECT_EQ(keep.print(at, out, buffer.as_span()).value_or(0U), 2U);
  EXPECT_EQ(out.s, "WARN  app: low 7\nERROR app: bad\n");
  logger.info("more");
  out.s.clear();
  EXPECT_EQ(keep.print(at, out, buffer.as_span().first(12)).value_or(0U), 1U);
  EXPECT_EQ(out.s, "INFO  app: m");

  for (int i = 0; i < 300; ++i) { // around the ring: those after `at` are gone
    logger.info("record {}", i);
  }
  out.s.clear();
  const auto n = keep.print(at, out, buffer.as_span());
  ASSERT_TRUE(n.has_value());
  EXPECT_GT(*n, 50U);
  EXPECT_EQ(out.s.find("--- " + std::to_string(300 - *n) + " records are missing ---\nINFO  app: record "), 0U)
      << out.s;
  EXPECT_NE(out.s.find("record 299\n"), std::string::npos);
  EXPECT_EQ(keep.dropped(), 0U);

  m.broken.set(true);
  logger.info("lost");
  EXPECT_EQ(keep.dropped(), 1U);
  EXPECT_EQ(keep.last_error(), reloco::error::io_error);
}

TEST(FlashLogSink, Packed) {
  memory m;
  auto flash = flash_log::open(driver(m));
  ASSERT_TRUE(flash.has_value());
  log::flash_log_writer writer(*flash);
  {
    const log::packed_log_sink<decltype(writer), log::gzip_packing<10>, log::no_sealing, log::line_encoder, 900, 100>
        packed(writer);
    const log::logger logger("app", packed.as_sink());
    for (int i = 0; i < 300; ++i) {
      logger.info("record {}", i);
    }
    EXPECT_EQ(packed.dropped(), 0U);
  }
  EXPECT_EQ(writer.dropped_bytes(), 0U);
  std::string all;
  reloco::inflate_workspace work;
  reloco::array<std::byte, 1024> packed{};
  reloco::array<std::byte, 1024> plain{};
  reloco::flash_log_position at;
  for (;;) {
    const auto r = flash->next(at, packed.as_span());
    ASSERT_TRUE(r.has_value());
    if (!r->has_value()) {
      break;
    }
    const auto unpacked = reloco::gzip_decompress((*r)->data, plain.as_span(), work);
    ASSERT_TRUE(unpacked.has_value());
    for (const std::byte b : plain.as_span().first(unpacked->produced)) {
      all += static_cast<char>(b);
    }
  }
  EXPECT_EQ(all.find("INFO  app: record 0\n"), 0U); // all of them, in less room than their text
  EXPECT_NE(all.find("record 299\n"), std::string::npos);
  EXPECT_GT(all.size(), 5000U);

  const std::string large(2000, 'x');
  log::flash_log_writer second(*flash);
  second.write(microfmt::string_view(large));
  EXPECT_EQ(second.dropped_bytes(), 2000U);
  EXPECT_EQ(second.last_error(), reloco::error::message_too_large);
}
