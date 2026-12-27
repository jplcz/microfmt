// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file io_log_sink.hpp
 * @brief Sends log records with a `reloco::io` reactor: to a socket, a pipe, a terminal or an encrypted connection,
 * without making the threads that log wait.
 *
 * @code
 * reactor r;
 * microfmt::log::io_log_sink out(r, connection, microfmt::log::json_encoder{});   // a net::tcp_stream, tls_stream, ...
 * microfmt::log::logger log("app", out.as_sink());
 * log.info("started");                                   // any thread: encodes, queues, returns
 * r.run();                                               // sends
 * @endcode
 *
 * The thread that logs encodes the record straight into one of two buffers of `Capacity` bytes, both part of the sink:
 * nothing is allocated, and the stack stays small. It holds the sink's lock meanwhile, so the formatter of a value in a
 * `log::scope` must not log to the same sink. The reactor writes one buffer while the other is filled, so many records
 * go out with one write. When the buffer is full, records are dropped, and once there is room again a warning says how
 * many.
 *
 * The target is what `reloco::io::async_write` takes: a descriptor or socket that does not block, or a stream. It is
 * borrowed. After a write error (`failed()`) nothing more is sent, and records count as dropped. Regular files never
 * make a write wait, and epoll refuses them: use `posix_fd_log_sink` or `rotating_file_sink`.
 *
 * Before the program ends, run the reactor until `pending()` is false. The sink must be destroyed on the reactor's
 * thread, or when none runs it, and no logger may use it any more.
 */

#include "../log/detail/log_batches.hpp"
#include "../log/encoders.hpp"
#include "../log/sink.hpp"

#include <atomic>
#include <cstddef>
#include <reloco/array.hpp>
#include <reloco/error.hpp>
#include <reloco/io/fd_ops.hpp>
#include <reloco/io/reactor.hpp>
#include <reloco/io/stream.hpp>
#include <reloco/mutex.hpp>
#include <reloco/optional.hpp>
#include <reloco/send_sync.hpp>
#include <type_traits>

namespace microfmt::log {

namespace detail {

template <typename Reactor, typename Target, typename = void> struct write_operation_for {
  using type = reloco::io::write_operation<Reactor>;
};
template <typename Reactor, typename Target>
struct write_operation_for<Reactor, Target, std::enable_if_t<reloco::io::is_async_writer_v<Target>>> {
  using type = reloco::io::stream_write_operation<Target>;
};

} // namespace detail

template <typename Sink> struct io_log_sink_tag {};

/**
 * @brief See the file comment.
 *
 * @tparam Encoder Makes the bytes of a record (`log/encoders.hpp`).
 * @tparam Capacity Bytes of each of the two buffers.
 * @tparam RecordCapacity The longest record. A buffer counts as full when less than that is left.
 * @tparam Mutex Guards the buffers while a record is encoded; a spin lock where interrupts log.
 */
template <typename Reactor, typename Target, typename Encoder = line_encoder, std::size_t Capacity = 8192,
          std::size_t RecordCapacity = 512, typename Mutex = reloco::mutex>
class io_log_sink {
public:
  io_log_sink(const Reactor &r RELOCO_LIFETIMEBOUND, const Target &target RELOCO_LIFETIMEBOUND,
              Encoder encoder = Encoder{}, level lvl = level::trace) noexcept
      : target_(target), encoder_(encoder), level_(lvl), strand_(r), wake_(r, strand_), write_(r, strand_),
        closer_(strand_) {
    RELOCO_UNSAFE("the sink does not move, and its completion dies with it, so the handler never runs on a dead one") {
      const reloco::io::detail::pinned_self<io_log_sink> self(this);
      wake_.on_run([self]() noexcept { self->send(); });
    }
  }
  io_log_sink(const io_log_sink &) = delete;
  io_log_sink &operator=(const io_log_sink &) = delete;
  ~io_log_sink() = default;

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(io_log_sink_tag<io_log_sink>{}, *this, level_);
  }

  /** @brief Queues a record. Any thread. */
  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl == level::off) {
      return;
    }
    if (failed_.load(std::memory_order_acquire)) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (const std::size_t lost = unreported_.exchange(0, std::memory_order_relaxed); lost != 0 && !report(lost, msg)) {
      unreported_.fetch_add(lost, std::memory_order_relaxed);
    }
    if (!queue(msg)) {
      unreported_.fetch_add(1, std::memory_order_relaxed);
      dropped_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  /** @brief Records that were not sent: no room, too long, or after an error. */
  [[nodiscard]] std::size_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
  /** @brief Whether something waits or is being written. */
  [[nodiscard]] bool pending() const noexcept {
    return !failed_.load(std::memory_order_acquire) &&
           (sending_.load(std::memory_order_acquire) || batches_.waiting() != 0);
  }
  /** @brief The write error that ended the sending, if there was one. */
  [[nodiscard]] reloco::optional<reloco::error> failed() const noexcept {
    return failed_.load(std::memory_order_acquire) ? reloco::optional<reloco::error>(error_)
                                                   : reloco::optional<reloco::error>();
  }

private:
  using batches = detail::log_batches<Capacity, Mutex>;

  [[nodiscard]] bool queue(const log_msg &msg) const noexcept {
    const typename batches::outcome o =
        batches_.template add<RecordCapacity>([this, &msg](span<char> room) noexcept { return encoder_(room, msg); });
    if (o == batches::outcome::first) {
      (void)wake_.post();
    }
    return o != batches::outcome::full;
  }
  MICROFMT_NOINLINE bool report(std::size_t lost, const log_msg &like) const noexcept {
    const buffer_sink<44> text = microfmt::format<44>("{} log records were dropped", lost);
    log_msg note;
    note.lvl = level::warn;
    note.time = like.time;
    note.payload = text.view();
    return queue(note);
  }

  // On the strand.
  void send() noexcept {
    if (sending_.load(std::memory_order_relaxed) || failed_.load(std::memory_order_relaxed)) {
      return; // wrote() goes on
    }
    // Set first, so that pending() never sees neither the batch nor the write.
    sending_.store(true, std::memory_order_release);
    const span<char> batch = batches_.take();
    if (batch.empty()) {
      sending_.store(false, std::memory_order_release);
      return;
    }
    RELOCO_UNSAFE("the sink does not move, and its operation dies with it, so the handler never runs on a dead one") {
      const reloco::io::detail::pinned_self<io_log_sink> self(this);
      reloco::io::async_write(write_, target_, batch.as_bytes(),
                              [self](reloco::result<std::size_t> n) noexcept { self->wrote(n); });
    }
  }
  void wrote(const reloco::result<std::size_t> &n) noexcept {
    if (!n) {
      error_ = n.error();
      failed_.store(true, std::memory_order_release);
    }
    sending_.store(false, std::memory_order_release);
    send();
  }

  const Target &target_;
  Encoder encoder_;
  level level_;
  batches batches_{};
  reloco::error error_{reloco::error::operation_canceled}; // written before failed_
  std::atomic<bool> failed_{false};
  std::atomic<bool> sending_{false};
  mutable std::atomic<std::size_t> dropped_{0};
  mutable std::atomic<std::size_t> unreported_{0};
  typename Reactor::strand strand_;
  typename Reactor::completion wake_;
  typename detail::write_operation_for<Reactor, Target>::type write_;
  typename Reactor::strand_closer closer_; // destroyed first: the callbacks use several members
};

template <typename Reactor, typename Target, std::size_t Capacity, std::size_t RecordCapacity, typename Encoder,
          typename Mutex>
struct log_sink_traits<io_log_sink_tag<io_log_sink<Reactor, Target, Encoder, Capacity, RecordCapacity, Mutex>>> {
  using context_type = io_log_sink<Reactor, Target, Encoder, Capacity, RecordCapacity, Mutex>;
  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

} // namespace microfmt::log

template <typename Reactor, typename Target, typename Encoder, std::size_t Capacity, std::size_t RecordCapacity,
          typename Mutex>
struct RELOCO_UNSAFE("shared access queues records under the lock, reads atomics, and posts the completion, which is "
                     "lock-free; error_ is read only after failed_ published it")
    reloco::is_sync<microfmt::log::io_log_sink<Reactor, Target, Encoder, Capacity, RecordCapacity, Mutex>>
    : std::bool_constant<reloco::is_sync_v<Encoder>> {};
template <typename Reactor, typename Target, typename Encoder, std::size_t Capacity, std::size_t RecordCapacity,
          typename Mutex>
struct RELOCO_UNSAFE(
    "it never moves: what goes to another thread is its handlers, which the reactor runs one at a time; "
    "its raw pointers are to its own members")
    reloco::is_send<microfmt::log::io_log_sink<Reactor, Target, Encoder, Capacity, RecordCapacity, Mutex>>
    : std::bool_constant<reloco::is_send_v<Reactor> && reloco::is_sync_v<Target> && reloco::is_send_v<Encoder>> {};
