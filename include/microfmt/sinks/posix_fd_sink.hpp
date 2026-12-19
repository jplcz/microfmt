// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file posix_fd_sink.hpp
 * @brief Stateful sink and log adapter for a borrowed file descriptor (`reloco::basic_c_fd`) with
 * short-write/interruption handling and dropped-byte accounting.
 *
 * `microfmt::fd_sink(fd)` (in `stdio.hpp`) is the minimal stateless helper:
 * it gives up on the first short write or error and reports nothing. Use
 * `posix_fd_sink` instead when the descriptor is non-blocking (`try_again`),
 * or when you want to know how many bytes were lost.
 *
 * `basic_fd_sink<System>` writes through the system traits of `reloco::basic_c_fd` (see `reloco/c_fd.hpp`), so a
 * kernel can supply its own calls; `posix_fd_sink` is the POSIX one (`RELOCO_HAS_POSIX_FD`).
 */

#include "../log/detail/record_line.hpp"
#include "../log/sink.hpp"
#include "../microfmt.hpp"
#include <cstddef>
#include <atomic>
#include <cstdint>
#include <reloco/c_fd.hpp>

namespace microfmt {

/** @brief What `basic_fd_sink` does when the descriptor reports "try again" (`error::try_again`, `EAGAIN`). */
enum class posix_fd_policy : std::uint8_t {
  drop,  ///< Discard the unwritten bytes and count them in `dropped_bytes()` (never blocks).
  retry, ///< Spin until the descriptor accepts the bytes (may block the caller).
};

/**
 * @brief Writes formatted output to a borrowed file descriptor.
 *
 * The sink does not own or close the descriptor, and may not outlive it. Bytes that cannot be delivered (an error,
 * or `try_again` under `posix_fd_policy::drop`) are dropped and counted instead of failing, so logging never throws
 * or blocks unexpectedly. Writes interrupted by a signal are tried again.
 */
template <typename System> class RELOCO_POINTER basic_fd_sink {
public:
  using fd_type = reloco::basic_c_fd<System>;

  /** @brief Constructs a sink over @p fd. */
  explicit basic_fd_sink(fd_type fd RELOCO_LIFETIMEBOUND, posix_fd_policy policy = posix_fd_policy::drop) noexcept
      : fd_(fd), policy_(policy) {}

  /** @brief Another sink over the same descriptor, starting from this one's dropped-byte count. */
  basic_fd_sink(const basic_fd_sink &other) noexcept
      : fd_(other.fd_), policy_(other.policy_), dropped_(other.dropped_bytes()) {}
  basic_fd_sink &operator=(const basic_fd_sink &) = delete;

  /** @brief Returns a type-erased `microfmt::sink` view over this instance. */
  [[nodiscard]] sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sink::to<&basic_fd_sink::write>(*this);
  }

  /**
   * @brief Writes @p data, continuing short writes and interrupted ones. Threads may share the sink, as Rust's
   * `impl Write for &File`: each `write(2)` is atomic for the descriptor, and the count is an atomic.
   */
  void write(string_view data) const noexcept {
    span<const std::byte> rest = span<const char>(data).as_bytes();
    while (!rest.empty()) {
      const reloco::result<std::size_t> written = fd_.write(rest);
      if (written && *written > 0 && *written <= rest.size()) {
        rest = rest.subspan(*written);
        continue;
      }
      if (!written && written.error() == reloco::error::interrupted) {
        continue;
      }
      if (!written && policy_ == posix_fd_policy::retry && written.error() == reloco::error::try_again) {
        continue;
      }
      dropped_.fetch_add(rest.size(), std::memory_order_relaxed);
      return;
    }
  }

  /** @brief Number of bytes that could not be delivered so far. */
  [[nodiscard]] std::size_t dropped_bytes() const noexcept { return dropped_.load(std::memory_order_relaxed); }

  /** @brief The borrowed descriptor. */
  [[nodiscard]] fd_type fd() const noexcept { return fd_; }

private:
  fd_type fd_;
  posix_fd_policy policy_{posix_fd_policy::drop};
  mutable std::atomic<std::size_t> dropped_{0};
};

#if RELOCO_HAS_POSIX_FD
/** @brief `basic_fd_sink` over POSIX `write(2)`. */
using posix_fd_sink = basic_fd_sink<reloco::posix_fd_system>;
#endif

} // namespace microfmt

namespace microfmt::log {

template <typename System, std::size_t Capacity> class basic_fd_log_sink;

/** @brief Tag selecting `basic_fd_log_sink<System, Capacity>` as a `log_sink` backend. */
template <typename System, std::size_t Capacity> struct basic_fd_log_sink_tag {};

/** @brief Log adapter that writes each record as one `[logger] payload\n` line to a descriptor. */
template <typename System, std::size_t Capacity = 256> class RELOCO_POINTER basic_fd_log_sink {
  static_assert(Capacity > 1, "Capacity must leave room for the trailing newline");

public:
  explicit basic_fd_log_sink(const basic_fd_sink<System> &target) noexcept : target_(target) {}

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(basic_fd_log_sink_tag<System, Capacity>{}, *this);
  }

  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl == level::off) {
      return;
    }
    buffer_sink<Capacity> buffer;
    detail::format_record_line(buffer, msg, true);
    target_.write(buffer.view());
  }

  /** @brief The underlying sink, e.g. to read `dropped_bytes()`. */
  [[nodiscard]] const basic_fd_sink<System> &target() const & noexcept RELOCO_LIFETIMEBOUND { return target_; }
  const basic_fd_sink<System> &target() const && = delete;

private:
  basic_fd_sink<System> target_;
};

template <typename System, std::size_t Capacity> struct log_sink_traits<basic_fd_log_sink_tag<System, Capacity>> {
  using context_type = basic_fd_log_sink<System, Capacity>;

  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

#if RELOCO_HAS_POSIX_FD
/** @brief `basic_fd_log_sink` over POSIX `write(2)`. */
template <std::size_t Capacity = 256> using posix_fd_log_sink = basic_fd_log_sink<reloco::posix_fd_system, Capacity>;
#endif

} // namespace microfmt::log
