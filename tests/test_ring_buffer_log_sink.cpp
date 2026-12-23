// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>
#include <microfmt/log/logger.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/ring_buffer_sink_protocol_sink.hpp>
#include <reloco/ring_buffer.hpp>
#include <string>

namespace {

std::string joined(const microfmt::log::split_string_view &text) {
  std::string out(text.first.begin(), text.first.end());
  out.append(text.second.begin(), text.second.end());
  return out;
}

} // namespace

// A frame read back starting at every offset of the ring: the wrap falls in the header, the name and the payload.
TEST(RingBufferLogSink, FrameRoundTripsAtEveryRingOffset) {
  constexpr std::size_t capacity = 64;
  for (std::size_t offset = 0; offset < capacity; ++offset) {
    reloco::inline_ring_buffer<char, capacity> ring;
    const std::string filler(offset, 'x');
    ASSERT_TRUE(ring.try_write(reloco::span<const char>(filler.data(), filler.size())).has_value());
    ring.consume(offset);

    microfmt::log::ring_buffer_log_sink backend(ring);
    microfmt::log::local_logger log{"net", backend.as_sink()};
    log.warn(MICROFMT_STRING("link {} up"), 7);

    microfmt::log::ring_buffer_log_reader reader(ring);
    auto record = reader.try_read();
    ASSERT_TRUE(record.has_value()) << offset;
    microfmt::log::log_record_tx tx = std::move(*record);
    EXPECT_EQ(tx.get_level(), microfmt::log::level::warn) << offset;
    EXPECT_EQ(joined(tx.logger_name()), "net") << offset;
    EXPECT_EQ(joined(tx.payload()), "link 7 up") << offset;
    const auto shown = microfmt::format<32>("{}", tx.payload());
    EXPECT_EQ(shown.view(), "link 7 up") << offset;
    std::move(tx).commit();
    EXPECT_TRUE(ring.empty()) << offset;
  }
}

TEST(RingBufferLogSink, RollbackKeepsTheRecord) {
  reloco::inline_ring_buffer<char, 64> ring;
  microfmt::log::ring_buffer_log_sink backend(ring);
  microfmt::log::local_logger log{"a", backend.as_sink()};
  log.info(MICROFMT_STRING("one"));

  microfmt::log::ring_buffer_log_reader reader(ring);
  {
    auto record = reader.try_read();
    ASSERT_TRUE(record.has_value());
    std::move(*record).rollback();
  }
  auto again = reader.try_read();
  ASSERT_TRUE(again.has_value());
  EXPECT_EQ(joined(again->payload()), "one");
  std::move(*again).commit();
  EXPECT_FALSE(reader.try_read().has_value());
}

TEST(RingBufferLogSink, MovedTransactionCommitsOnce) {
  reloco::inline_ring_buffer<char, 64> ring;
  microfmt::log::ring_buffer_log_sink backend(ring);
  microfmt::log::local_logger log{"a", backend.as_sink()};
  log.info(MICROFMT_STRING("one"));
  log.info(MICROFMT_STRING("two"));

  microfmt::log::ring_buffer_log_reader reader(ring);
  auto record = reader.try_read();
  ASSERT_TRUE(record.has_value());
  microfmt::log::log_record_tx moved(std::move(*record));
  EXPECT_FALSE(static_cast<bool>(*record));
  std::move(*record).commit(); // empty: consumes nothing
  std::move(moved).commit();
  auto next = reader.try_read();
  ASSERT_TRUE(next.has_value());
  EXPECT_EQ(joined(next->payload()), "two");
}
