// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// Demonstrates the zero-allocation Boost.Asio sink adapters: formatting
// directly into a `boost::asio::mutable_buffer` (e.g. a stack buffer ready
// for `boost::asio::write`/`async_write`), and into a growable
// `boost::asio::streambuf` for larger or variable-length payloads.

#include <boost/asio/buffer.hpp>
#include <boost/asio/streambuf.hpp>

#include <microfmt/sinks/asio_sink.hpp>
#include <microfmt/sinks/stdio.hpp>

namespace {

// The bytes an asio buffer describes, as text. An asio buffer is a raw pointer and a size, so reading it is unsafe.
reloco::string_view text_of(boost::asio::const_buffer buffer RELOCO_LIFETIMEBOUND) noexcept {
  RELOCO_UNSAFE("an asio buffer describes size() readable bytes at data(), alive as long as its storage") {
    return reloco::string_view(static_cast<const char *>(buffer.data()), buffer.size());
  }
}

} // namespace

int main() {
  // --- Fixed-size stack buffer, ready for a single write()/async_write() ---
  std::array<char, 64> stack_buffer{};
  microfmt::asio_mutable_buffer_sink buffer_sink(boost::asio::buffer(stack_buffer));
  microfmt::format_to(buffer_sink.as_sink(), "PING id={:04x} seq={}", 0x2a, 7);

  const auto written = buffer_sink.written_buffer();

  microfmt::println("mutable_buffer: {} (bytes={})", text_of(written), buffer_sink.size());

  // --- Growable streambuf, useful when the payload size is not known up front ---
  boost::asio::streambuf dynamic_buffer;
  microfmt::asio_streambuf_sink stream_sink(dynamic_buffer, /*max_chars=*/256);
  microfmt::format_to(stream_sink.as_sink(), "telemetry: temperature={} C, humidity={}%", 24, 55);

  const auto data = dynamic_buffer.data();

  microfmt::println("streambuf: {}", text_of(data));
}
