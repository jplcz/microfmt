// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/asio_sink.hpp>

#include <boost/asio/buffer.hpp>
#include <boost/asio/streambuf.hpp>

#include <string>

namespace {

std::string text_of(boost::asio::const_buffer buffer) {
  RELOCO_UNSAFE("test code: a const_buffer describes size() readable bytes at data()") {
    return std::string(static_cast<const char *>(buffer.data()), buffer.size());
  }
}

} // namespace

TEST(AsioSinkTest, MutableBufferKeepsWhatFits) {
  microfmt::array<char, 8> storage{};
  microfmt::asio_mutable_buffer_sink out(boost::asio::buffer(storage.data(), storage.size()));
  microfmt::format_to(out.as_sink(), "id={} ", 42);
  microfmt::format_to(out.as_sink(), "and more");

  EXPECT_EQ(out.size(), 8U);
  EXPECT_EQ(text_of(out.written_buffer()), "id=42 an");
}

TEST(AsioSinkTest, StreambufStopsAtTheLimit) {
  boost::asio::streambuf buffer;
  microfmt::asio_streambuf_sink out(buffer, 5);
  microfmt::format_to(out.as_sink(), "{}-{}", 123, 456);

  EXPECT_EQ(text_of(buffer.data()), "123-4");
}
