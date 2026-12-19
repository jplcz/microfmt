// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file journald_native_sink.hpp
 * @brief Structured log sink speaking journald's native datagram protocol,
 * without linking libsystemd.
 *
 * Why: `systemd_sink` needs libsystemd. On minimal images or static builds
 * that library may be missing, but the journal itself only needs one
 * datagram sent to the Unix socket `/run/systemd/journal/socket`. The datagram
 * is plain text, `FIELD=value` lines; a value that contains a newline uses the
 * binary form `FIELD\n<8-byte little-endian length><value>\n`.
 *
 * How: create the socket once with `journald_native_open()` (or pass your own
 * datagram socket), build a `journald_native_sink`, and use `as_sink()` as a
 * log backend. Each record becomes one datagram carrying `PRIORITY`,
 * `SYSLOG_IDENTIFIER` (the logger name) and `MESSAGE`. Messages that do not
 * fit `Capacity` are truncated, never sent partially-formed. Failures are
 * counted in `dropped_records()`.
 *
 * journald exists only on Linux, so `journald_native_open()` and the socket
 * constructor are declared only there (they also use the Linux-only
 * `SOCK_CLOEXEC` and `MSG_NOSIGNAL`). The constructor taking a send function
 * works wherever `reloco::c_fd` does (`RELOCO_HAS_POSIX_FD`), e.g. to build journal datagrams for another
 * transport.
 */

#include "../log/sink.hpp"
#include "../microfmt.hpp"
#include <reloco/c_fd.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>

#if RELOCO_HAS_POSIX_FD && defined(__linux__)
#include <reloco/error_errno.hpp>
#include <cerrno>
#include <sys/socket.h>
#include <sys/un.h>
#endif

#if RELOCO_HAS_POSIX_FD

namespace microfmt::log {

template <std::size_t Capacity> class journald_native_sink;

/** @brief Tag selecting `journald_native_sink<Capacity>` as a `log_sink` backend. */
template <std::size_t Capacity> struct journald_native_sink_tag {};

#if defined(__linux__)
/** @brief Creates an unbound `AF_UNIX` datagram socket for the journal, closed when the result is destroyed. */
[[nodiscard]] inline reloco::result<reloco::owned_c_fd> journald_native_open() noexcept {
  const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return reloco::unexpected(reloco::from_errno(errno));
  }
  RELOCO_UNSAFE("socket returned a new descriptor that only the owned_c_fd will close") {
    return reloco::owned_c_fd::from_raw(fd);
  }
}
#endif

/** @brief Log adapter that sends each record to journald as one native-protocol datagram. */
template <std::size_t Capacity = 1024> class RELOCO_POINTER journald_native_sink {
  static_assert(Capacity >= 64, "Capacity must hold the field headers plus some message text");

public:
  /** @brief Sends one datagram on @p socket. */
  using send_fn_t = reloco::result<void> (*)(reloco::c_fd socket, string_view datagram) noexcept;

#if defined(__linux__)
  /** @brief Borrows @p socket (see `journald_native_open()`); sends with `sendto(2)` to the journal socket. */
  explicit journald_native_sink(reloco::c_fd socket RELOCO_LIFETIMEBOUND) noexcept
      : socket_(socket), send_fn_(&send_to_journal) {}
#endif

  /** @brief Uses a custom send function (used by tests and other transports). */
  journald_native_sink(reloco::c_fd socket RELOCO_LIFETIMEBOUND, send_fn_t send_fn) noexcept
      : socket_(socket), send_fn_(send_fn) {}

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(journald_native_sink_tag<Capacity>{}, *this);
  }

  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl == level::off) {
      return;
    }
    buffer_sink<Capacity> datagram;
    const auto out = datagram.as_sink();
    microfmt::format_to(out, "PRIORITY={}\n", priority_for(msg.lvl));
    if (!msg.logger_name.empty()) {
      microfmt::format_to(out, "SYSLOG_IDENTIFIER={}\n", msg.logger_name);
    }
    const std::size_t room = Capacity - datagram.view().size();
    if (msg.payload.find('\n') == microfmt::string_view::npos) {
      constexpr std::size_t overhead = 9; // "MESSAGE=" and the final newline
      if (room <= overhead) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      out.write("MESSAGE=");
      out.write(msg.payload.substr(0, room - overhead));
      out.write("\n");
    } else {
      constexpr std::size_t overhead = 8 + 8 + 1; // "MESSAGE\n", length field, final newline
      if (room <= overhead) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      const microfmt::string_view body = msg.payload.substr(0, room - overhead);
      out.write("MESSAGE\n");
      std::uint64_t len = body.size();
      for (int i = 0; i < 8; ++i) {
        // a length byte 0..255 is deliberately reinterpreted as a raw char
        out.put(static_cast<char>(len & 0xFFU));
        len >>= 8;
      }
      out.write(body);
      out.write("\n");
    }
    if (!send_fn_(socket_, datagram.view())) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  /** @brief Records that could not be sent (error, or no room for the message). */
  [[nodiscard]] std::size_t dropped_records() const noexcept { return dropped_.load(std::memory_order_relaxed); }

private:
#if defined(__linux__)
  static reloco::result<void> send_to_journal(reloco::c_fd socket, string_view datagram) noexcept {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    constexpr string_view path = "/run/systemd/journal/socket";
    static_assert(path.size() < sizeof(addr.sun_path), "the journal path fits sun_path");
    ssize_t sent = 0;
    RELOCO_UNSAFE("path fits sun_path (asserted above); sendto reads datagram.size() bytes of datagram and addr as "
                  "the sockaddr_un it is") {
      for (std::size_t i = 0; i < path.size(); ++i) {
        addr.sun_path[i] = path[i];
      }
      sent = ::sendto(socket.as_raw(), datagram.data(), datagram.size(), MSG_NOSIGNAL,
                      reinterpret_cast<const sockaddr *>(&addr), sizeof(addr));
    }
    if (sent < 0) {
      return reloco::unexpected(reloco::from_errno(errno));
    }
    return {};
  }
#endif

  static int priority_for(level lvl) noexcept {
    switch (lvl) {
    case level::trace:
    case level::debug:
      return 7;
    case level::info:
      return 6;
    case level::warn:
      return 4;
    case level::err:
      return 3;
    case level::critical:
      return 2;
    case level::off:
      return 7;
    }
    return 7;
  }

  reloco::c_fd socket_;
  send_fn_t send_fn_{nullptr};
  mutable std::atomic<std::size_t> dropped_{0};
};

template <std::size_t Capacity> struct log_sink_traits<journald_native_sink_tag<Capacity>> {
  using context_type = journald_native_sink<Capacity>;

  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

} // namespace microfmt::log

#endif // RELOCO_HAS_POSIX_FD
