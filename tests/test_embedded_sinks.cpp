// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <microfmt/hw/itm_sink.hpp>
#include <microfmt/hw/rtt_sink.hpp>
#include <microfmt/hw/uart_sink.hpp>
#include <microfmt/log/log_msg.hpp>
#include <microfmt/log/sink_adapter.hpp>
#include <microfmt/sinks/chunked_sink.hpp>
#include <reloco/cell.hpp>

namespace {

struct itm_store {
  std::uint32_t value;
  std::uint8_t width;
};

// An ITM port that stays busy for `busy_polls` polls, then records every store.
struct fake_itm {
  std::vector<itm_store> stores;
  std::uint32_t busy_polls{0};

  bool ready(std::uintptr_t) noexcept {
    if (busy_polls > 0) {
      --busy_polls;
      return false;
    }
    return true;
  }
  void store(std::uintptr_t, std::uint32_t value, std::uint8_t width) noexcept { stores.push_back({value, width}); }
};

microfmt::itm_sink itm_over(fake_itm &itm RELOCO_LIFETIMEBOUND, std::uint32_t max_spins = 100000) {
  return microfmt::itm_sink(0, microfmt::itm_sink::ready_fn(reloco::nontype<&fake_itm::ready>, itm),
                            microfmt::itm_sink::store_fn(reloco::nontype<&fake_itm::store>, itm), max_spins);
}

struct fake_uart {
  std::string sent;
  std::uint32_t busy_polls{0};

  bool ready() noexcept {
    if (busy_polls > 0) {
      --busy_polls;
      return false;
    }
    return true;
  }
  void put(std::uint8_t byte) noexcept { sent.push_back(static_cast<char>(byte)); }
};

microfmt::uart_sink uart_over(fake_uart &uart RELOCO_LIFETIMEBOUND, bool translate_crlf = true,
                              std::uint32_t max_spins = 100000) {
  return microfmt::uart_sink(microfmt::uart_sink::tx_ready_fn(reloco::nontype<&fake_uart::ready>, uart),
                             microfmt::uart_sink::put_byte_fn(reloco::nontype<&fake_uart::put>, uart), translate_crlf,
                             max_spins);
}

// Collects the chunks a chunked_sink sends; the test reads them while the sink still holds the log (Rust's
// RefCell shared by the callback and the test).
struct chunk_log {
  reloco::ref_cell<std::vector<std::string>> chunks;

  void add(microfmt::string_view chunk) const noexcept {
    auto all = chunks.borrow_mut();
    all->emplace_back(chunk.to_std());
  }
  [[nodiscard]] std::size_t size() const {
    const auto all = chunks.borrow();
    return all->size();
  }
  [[nodiscard]] std::string at(std::size_t i) const {
    const auto all = chunks.borrow();
    return all->at(i);
  }

  template <std::size_t N>
  [[nodiscard]] typename microfmt::chunked_sink<N>::send_fn sender() const & noexcept RELOCO_LIFETIMEBOUND {
    return typename microfmt::chunked_sink<N>::send_fn(reloco::nontype<&chunk_log::add>, *this);
  }
};

} // namespace

TEST(RttSinkTest, ControlBlockHasSeggerIdAndLayout) {
  microfmt::rtt_sink<16> rtt;
  const auto &cb = rtt.control_block();

  EXPECT_EQ(microfmt::string_view(cb.id.as_span().first(10)).to_std(), "SEGGER RTT");
  EXPECT_EQ(cb.max_up_buffers, 1);
  EXPECT_EQ(cb.max_down_buffers, 0);
  EXPECT_EQ(cb.up.size, 16U);
  EXPECT_EQ(cb.up.buffer, rtt.storage().data());
}

TEST(RttSinkTest, TrimsWhenFullThenWrapsAfterProbeDrains) {
  microfmt::rtt_sink<8> rtt;
  rtt.write("abc");
  EXPECT_EQ(rtt.control_block().up.wr_off, 3U);

  rtt.write("defghij"); // only 4 bytes are free (one slot stays empty)
  EXPECT_EQ(rtt.control_block().up.wr_off, 7U);
  EXPECT_EQ(rtt.dropped_bytes(), 3U);
  EXPECT_EQ(rtt.storage().substr(0, 7), "abcdefg");

  rtt.control_block().up.rd_off = 7; // the probe read everything
  rtt.write("xy");
  EXPECT_EQ(rtt.control_block().up.wr_off, 1U);
  EXPECT_EQ(rtt.storage()[7], 'x');
  EXPECT_EQ(rtt.storage()[0], 'y');
}

TEST(RttSinkTest, FormatsThroughTypeErasedSink) {
  microfmt::rtt_sink<32> rtt;
  microfmt::format_to(rtt.as_sink(), "v={}", 42);

  EXPECT_EQ(rtt.storage().substr(0, 4), "v=42");
}

TEST(ItmSinkTest, UsesWidestAlignedStoresLittleEndian) {
  fake_itm port;
  {
    auto itm = itm_over(port);
    itm.write("ABCDEFG");
  }

  ASSERT_EQ(port.stores.size(), 3U);
  EXPECT_EQ(port.stores.at(0).width, 4);
  EXPECT_EQ(port.stores.at(0).value, 0x44434241U);
  EXPECT_EQ(port.stores.at(1).width, 2);
  EXPECT_EQ(port.stores.at(1).value, 0x4645U);
  EXPECT_EQ(port.stores.at(2).width, 1);
  EXPECT_EQ(port.stores.at(2).value, 0x47U);
}

TEST(ItmSinkTest, PortAddressIsBasePlusFourPerPort) {
  EXPECT_EQ(microfmt::itm_sink::port_address(0), 0xE0000000U);
  EXPECT_EQ(microfmt::itm_sink::port_address(3), 0xE000000CU);
}

TEST(ItmSinkTest, WaitsForFifoThenDropsAfterSpinLimit) {
  fake_itm slow;
  slow.busy_polls = 3;
  size_t dropped = 0;
  {
    auto waiting = itm_over(slow, 10);
    waiting.write("AB");
    dropped = waiting.dropped_bytes();
  }
  EXPECT_EQ(slow.stores.size(), 1U);
  EXPECT_EQ(dropped, 0U);

  fake_itm busy;
  busy.busy_polls = 1000;
  {
    auto stuck = itm_over(busy, 2);
    stuck.write("ABCD");
    dropped = stuck.dropped_bytes();
  }
  EXPECT_TRUE(busy.stores.empty());
  EXPECT_EQ(dropped, 4U);
}

TEST(UartSinkTest, ExpandsNewlineWhenRequested) {
  fake_uart uart;
  uart_over(uart).write("a\nb");
  EXPECT_EQ(uart.sent, "a\r\nb");

  fake_uart raw;
  uart_over(raw, false).write("a\nb");
  EXPECT_EQ(raw.sent, "a\nb");
}

TEST(UartSinkTest, DropsRemainderWhenTransmitterStaysBusy) {
  fake_uart uart;
  uart.busy_polls = 1000;
  size_t dropped = 0;
  {
    auto sink = uart_over(uart, true, 5);
    sink.write("hello");
    dropped = sink.dropped_bytes();
  }

  EXPECT_TRUE(uart.sent.empty());
  EXPECT_EQ(dropped, 5U);
}

TEST(ChunkedSinkTest, SendsFullChunksAndKeepsRemainderUntilFlush) {
  const chunk_log log;
  microfmt::chunked_sink<4> sink(log.sender<4>());
  sink.write("abcdefghij");

  ASSERT_EQ(log.size(), 2U);
  EXPECT_EQ(log.at(0), "abcd");
  EXPECT_EQ(log.at(1), "efgh");
  EXPECT_EQ(sink.pending(), 2U);

  sink.flush();
  ASSERT_EQ(log.size(), 3U);
  EXPECT_EQ(log.at(2), "ij");
  sink.flush(); // nothing pending: no empty packet
  EXPECT_EQ(log.size(), 3U);
}

TEST(ChunkedSinkTest, FlushOnNewlineSendsShortChunk) {
  const chunk_log log;
  microfmt::chunked_sink<8> sink(log.sender<8>(), true);
  sink.write("hi\nyo");

  ASSERT_EQ(log.size(), 1U);
  EXPECT_EQ(log.at(0), "hi\n");
  EXPECT_EQ(sink.pending(), 2U);
}

TEST(SinkLogAdapterTest, WritesOneLinePerRecordToBorrowedSink) {
  const chunk_log log;
  microfmt::chunked_sink<64> target(log.sender<64>(), true);
  microfmt::log::sink_log_adapter<64> adapter(target.as_sink());
  auto output = adapter.as_sink();
  output.log(microfmt::log::log_msg{.logger_name = "usb", .lvl = microfmt::log::level::info, .payload = "ready"});

  ASSERT_EQ(log.size(), 1U);
  EXPECT_EQ(log.at(0), "[usb] ready\n");
}
