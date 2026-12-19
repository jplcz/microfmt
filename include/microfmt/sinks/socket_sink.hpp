// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file socket_sink.hpp
 * @brief Sink and log adapter that send to a connected POSIX socket
 * (UDP = User Datagram Protocol, or TCP = Transmission Control Protocol).
 *
 * Use it to ship output to a remote collector (for example a `syslog` or
 * `netcat` listener). The caller creates and `connect(2)`s the socket; the
 * sink only sends on it.
 */

#include "../log/detail/record_line.hpp"
#include "../log/sink.hpp"
#include "../microfmt.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/c_fd.hpp>

#if RELOCO_HAS_POSIX_FD
#include <cerrno>
#include <reloco/error_errno.hpp>
#include <sys/socket.h>
#include <sys/types.h>
#endif

namespace microfmt {

/** @brief How `socket_sink` maps `write()` calls onto the transport. */
enum class socket_sink_mode : std::uint8_t {
  stream,   ///< TCP-like: short sends are continued until all bytes are sent.
  datagram, ///< UDP-like: each `write()` is exactly one packet; it is sent once or dropped.
};

#if RELOCO_HAS_POSIX_FD
/**
 * @brief Sends formatted output on a borrowed, already connected socket.
 *
 * The sink does not own or close the socket, and may not outlive it. Data that cannot be sent is
 * dropped and counted in `dropped_bytes()`; it never blocks beyond what the
 * socket itself does and never raises `SIGPIPE` (uses `MSG_NOSIGNAL` where available).
 */
class MICROFMT_API_CLASS RELOCO_POINTER socket_sink {
public:
  /** @brief Signature of the platform send: the bytes sent, or the error (`error::interrupted` is tried again). */
  using send_fn_t = reloco::result<std::size_t> (*)(reloco::c_fd socket, string_view data) noexcept;

  /** @brief Constructs a sink over the connected socket @p socket using POSIX `send(2)`. */
  explicit socket_sink(reloco::c_fd socket RELOCO_LIFETIMEBOUND,
                       socket_sink_mode mode = socket_sink_mode::datagram) noexcept
      : socket_(socket), mode_(mode), send_fn_(&send_on_socket) {}

  /** @brief Constructs a sink with a custom send function (used by tests and other socket APIs). */
  socket_sink(reloco::c_fd socket RELOCO_LIFETIMEBOUND, send_fn_t send_fn,
              socket_sink_mode mode = socket_sink_mode::datagram) noexcept
      : socket_(socket), mode_(mode), send_fn_(send_fn) {}

  /** @brief Another sink on the same socket, starting from this one's dropped-byte count. */
  socket_sink(const socket_sink &other) noexcept
      : socket_(other.socket_), mode_(other.mode_), send_fn_(other.send_fn_), dropped_(other.dropped_bytes()) {}
  socket_sink &operator=(const socket_sink &) = delete;

  /** @brief Returns a type-erased `microfmt::sink` view over this instance. */
  [[nodiscard]] sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&socket_sink::write>(*this); }

  /**
   * @brief Sends @p data according to the configured mode; retries only interrupted sends. Threads may share the
   * sink: each send is one system call on the descriptor, and the count is an atomic.
   */
  void write(string_view data) const noexcept {
    if (data.empty()) {
      return;
    }
    while (!data.empty()) {
      const reloco::result<std::size_t> sent = send_fn_(socket_, data);
      if (!sent && sent.error() == reloco::error::interrupted) {
        continue;
      }
      if (!sent || *sent == 0 || *sent > data.size()) {
        break;
      }
      if (mode_ == socket_sink_mode::datagram) {
        return;
      }
      data.remove_prefix(*sent);
    }
    dropped_.fetch_add(data.size(), std::memory_order_relaxed);
  }

  /** @brief Number of bytes that could not be sent so far. */
  [[nodiscard]] std::size_t dropped_bytes() const noexcept { return dropped_.load(std::memory_order_relaxed); }

  /** @brief The borrowed socket descriptor. */
  [[nodiscard]] reloco::c_fd socket() const noexcept { return socket_; }

private:
  static reloco::result<std::size_t> send_on_socket(reloco::c_fd socket, string_view data) noexcept {
#if defined(MSG_NOSIGNAL)
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    ssize_t sent = 0;
    RELOCO_UNSAFE("send reads at most data.size() bytes of data") {
      sent = ::send(socket.as_raw(), data.data(), data.size(), flags);
    }
    if (sent < 0) {
      return reloco::unexpected(reloco::from_errno(errno));
    }
    return static_cast<std::size_t>(sent);
  }

  reloco::c_fd socket_;
  socket_sink_mode mode_{socket_sink_mode::datagram};
  send_fn_t send_fn_{nullptr};
  mutable std::atomic<std::size_t> dropped_{0};
};
#endif // RELOCO_HAS_POSIX_FD

} // namespace microfmt

#if RELOCO_HAS_POSIX_FD
namespace microfmt::log {

template <std::size_t Capacity> class socket_log_sink;

/** @brief Tag selecting `socket_log_sink<Capacity>` as a `log_sink` backend. */
template <std::size_t Capacity> struct socket_log_sink_tag {};

/**
 * @brief Log adapter that sends each record as one `[logger] payload` message.
 *
 * No trailing newline is added in datagram mode (a packet already delimits the
 * record); stream mode appends `\n` so the receiver can split records.
 */
template <std::size_t Capacity = 256> class RELOCO_POINTER socket_log_sink {
  static_assert(Capacity > 1, "Capacity must leave room for the trailing newline");

public:
  explicit socket_log_sink(const socket_sink &target, bool newline = true) noexcept
      : target_(target), newline_(newline) {}

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(socket_log_sink_tag<Capacity>{}, *this);
  }

  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl == level::off) {
      return;
    }
    buffer_sink<Capacity> buffer;
    detail::format_record_line(buffer, msg, newline_);
    target_.write(buffer.view());
  }

  /** @brief The underlying sink, e.g. to read `dropped_bytes()`. */
  [[nodiscard]] const socket_sink &target() const & noexcept RELOCO_LIFETIMEBOUND { return target_; }
  const socket_sink &target() const && = delete;

private:
  socket_sink target_;
  bool newline_;
};

template <std::size_t Capacity> struct log_sink_traits<socket_log_sink_tag<Capacity>> {
  using context_type = socket_log_sink<Capacity>;

  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

} // namespace microfmt::log
#endif // RELOCO_HAS_POSIX_FD
