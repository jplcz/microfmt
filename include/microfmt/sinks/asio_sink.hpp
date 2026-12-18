// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

// std-interop-file: opt-in Boost.Asio/std::ostream sink adapters, not pulled in by the default umbrella.

/** @file asio_sink.hpp @brief Boost.Asio buffer and stream sink adapters for zero-allocation formatting. */

#include "../microfmt.hpp"
#include "../reloco.hpp"
#include <boost/asio/buffer.hpp>
#include <boost/asio/streambuf.hpp>
#include <cstddef>
#include <functional>
#include <ostream>

namespace microfmt {

/**
 * @brief A sink adapter that writes formatted output directly into a
 * `boost::asio::mutable_buffer`.
 *
 * Wraps an externally provided buffer view (e.g. a coroutine's stack buffer)
 * and exposes a non-owning, zero-allocation @ref sink interface, mirroring
 * @ref span_sink. Tracks remaining capacity and truncates writes that exceed
 * it instead of overflowing.
 */
class MICROFMT_API_CLASS RELOCO_POINTER asio_mutable_buffer_sink {
public:
  /**
   * @brief Constructs a sink over a Boost.Asio mutable buffer.
   *
   * @param buf Target mutable buffer. The memory it refers to must outlive
   * this sink, and (via @ref written_buffer) any pending async write that
   * consumes its result.
   */
  explicit asio_mutable_buffer_sink(
      boost::asio::mutable_buffer buf RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept {
    RELOCO_UNSAFE("a mutable_buffer describes size() writable bytes at data(), which the caller keeps alive (see "
                  "above)") {
      data_ = span<char>(static_cast<char *>(buf.data()), buf.size());
    }
  }

  asio_mutable_buffer_sink(const asio_mutable_buffer_sink &) = delete;
  asio_mutable_buffer_sink &operator=(const asio_mutable_buffer_sink &) = delete;
  asio_mutable_buffer_sink(asio_mutable_buffer_sink &&) noexcept = default;
  asio_mutable_buffer_sink &operator=(asio_mutable_buffer_sink &&) noexcept = default;

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   */
  [[nodiscard]] sink as_sink() noexcept RELOCO_LIFETIMEBOUND {
    return sink::to<&asio_mutable_buffer_sink::write>(*this);
  }

  /** @brief Appends what still fits of @p str; the rest is dropped. */
  void write(microfmt::string_view str) noexcept {
    const span<char> room = data_.subspan(size_);
    const std::size_t n = str.size() < room.size() ? str.size() : room.size();
    std::size_t i = 0;
    for (char &slot : room.first(n)) {
      slot = str[i++];
    }
    size_ += n;
  }

  /**
   * @brief Returns the total number of bytes written to the buffer so far.
   */
  [[nodiscard]] size_t size() const noexcept { return size_; }

  /**
   * @brief Returns the written prefix of the wrapped buffer as a
   * `boost::asio::const_buffer`, suitable for `boost::asio::write` /
   * `boost::asio::async_write`.
   *
   * The returned buffer aliases this sink's backing storage and must not
   * outlive it.
   */
  [[nodiscard]] boost::asio::const_buffer written_buffer() const noexcept RELOCO_LIFETIMEBOUND {
    const span<const char> written = data_.first(size_);
    return boost::asio::const_buffer(written.data(), written.size());
  }

private:
  span<char> data_;
  size_t size_{0};
};

/**
 * @brief A sink adapter that writes formatted output into a
 * `boost::asio::streambuf` dynamic buffer.
 */
class MICROFMT_API_CLASS RELOCO_POINTER asio_streambuf_sink {
public:
  /**
   * @brief Constructs a sink over an externally owned Boost.Asio streambuf.
   *
   * @param buf Target streambuf; it must outlive this sink.
   * @param max_chars Maximum number of characters accepted before further
   * writes are silently dropped.
   */
  explicit asio_streambuf_sink(boost::asio::streambuf &buf RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS,
                               size_t max_chars = 1024) noexcept
      : streambuf_(buf), max_chars_(max_chars) {}

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   */
  [[nodiscard]] sink as_sink() noexcept RELOCO_LIFETIMEBOUND { return sink::to<&asio_streambuf_sink::write>(*this); }

  /** @brief Appends @p str up to the character limit; the rest is dropped. */
  void write(microfmt::string_view str) noexcept {
    if (written_ >= max_chars_)
      return;
    const microfmt::string_view part = str.substr(0, max_chars_ - written_);

    // Append via std::ostream so Boost.Asio grows the streambuf as needed.
    std::ostream os(std::addressof(streambuf_.get()));
    RELOCO_UNSAFE("os.write reads part.size() characters of part") {
      os.write(part.data(), static_cast<std::streamsize>(part.size()));
    }
    written_ += part.size();
  }

private:
  std::reference_wrapper<boost::asio::streambuf> streambuf_;
  size_t max_chars_ = 0;
  size_t written_{0};
};

} // namespace microfmt
