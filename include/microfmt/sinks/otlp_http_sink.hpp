// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file otlp_http_sink.hpp
 * @brief Sends log records to an OpenTelemetry collector: OTLP over HTTP, in JSON, with reloco's HTTP client.
 *
 * @code
 * const io::tcp_dialer<reactor> dialer(r, pool);                   // tls_dialer for https
 * const io::http_client client(r, dialer);
 * microfmt::log::otlp_http_options options;
 * options.url = "http://collector:4318/v1/logs";
 * options.resource.service_name = "gateway";
 * microfmt::log::otlp_http_sink out(client, r, options);
 * microfmt::log::logger log("net", out.as_sink());
 * @endcode
 *
 * Any thread logs: it encodes the record straight into one of two buffers of `Capacity` bytes, holding the sink's lock,
 * so the formatter of a value in a `log::scope` must not log to the same sink. The
 * reactor sends what is there `delay` after the first record, or as soon as a buffer is half full. A request that fails
 * for the moment (no connection, 429, 502, 503, 504) is repeated with growing pauses, then given up. When the buffer is
 * full, records are dropped and counted.
 *
 * Do not log to this sink from the HTTP client or its connections: each request would cause the next one. Before the
 * program ends call `flush()` and run the reactor until `pending()` is false. The sink must be destroyed on the
 * reactor's thread, or when none runs it.
 *
 * Empty on platforms where reloco has no sockets.
 */

#include <reloco/io/http_client.hpp>
#if RELOCO_IO_HAS_SOCKETS
#define MICROFMT_HAS_OTLP_HTTP 1

#include "../log/detail/log_batches.hpp"
#include "../log/otlp.hpp"
#include "../log/sink.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/duration.hpp>
#include <reloco/mutex.hpp>
#include <reloco/send_sync.hpp>

namespace microfmt::log {

/** @brief Where and how to send. The texts and headers are borrowed for the life of the sink. */
struct RELOCO_POINTER otlp_http_options {
  microfmt::string_view url{"http://localhost:4318/v1/logs"};
  otlp_resource resource{};
  /** @brief More headers, such as a key for the collector. */
  span<const reloco::http::header> headers{};
#ifdef MICROFMT_HAS_SYSTEM_WALL_CLOCK
  wall_clock clock{&system_wall_clock};
#else
  wall_clock clock{nullptr};
#endif
  reloco::duration delay{reloco::duration::from_secs(1)};       ///< How long a record waits for others.
  reloco::duration retry_after{reloco::duration::from_secs(1)}; ///< The first pause; each is twice the one before.
  unsigned attempts{5};                                         ///< Then the records of a request are dropped.
};

template <typename Sink> struct otlp_http_sink_tag {};

/** @brief See the file comment. @tparam Capacity Bytes of each buffer. @tparam RecordCapacity The longest record. */
template <typename Dialer, std::size_t Capacity = 65536, std::size_t RecordCapacity = 2048,
          typename Mutex = reloco::mutex>
class RELOCO_OWNER otlp_http_sink {
public:
  using client_type = reloco::io::http_client<Dialer>;
  using reactor_type = typename client_type::reactor_type;
  static constexpr std::size_t max_headers = 8;

  otlp_http_sink(const client_type &client RELOCO_LIFETIMEBOUND, const reactor_type &r RELOCO_LIFETIMEBOUND,
                 otlp_http_options options RELOCO_LIFETIMEBOUND) noexcept
      : reactor_(r), options_(options), fetch_(r, client), strand_(r), wake_(r, strand_), fetched_(r, strand_),
        closer_(strand_) {
    RELOCO_ASSERT(options.headers.size() < max_headers, "otlp_http_sink: at most 7 headers of your own");
    headers_[0] = {"Content-Type", "application/json"};
    for (const reloco::http::header &h : options.headers) {
      headers_[++extra_] = h;
    }
    RELOCO_UNSAFE("the sink does not move, and what holds its handlers dies with it, so they never run on a dead one") {
      const reloco::io::detail::pinned_self<otlp_http_sink> self(this);
      wake_.on_run([self]() noexcept { self->woken(); });
      fetched_.on_run([self]() noexcept { self->answered(); });
      timer_.set_strand(strand_);
      timer_.on_expiry([self]() noexcept { self->due(); });
    }
  }
  otlp_http_sink(const otlp_http_sink &) = delete;
  otlp_http_sink &operator=(const otlp_http_sink &) = delete;
  ~otlp_http_sink() = default;

  [[nodiscard]] sync_log_sink as_sink(level lvl = level::trace) const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(otlp_http_sink_tag<otlp_http_sink>{}, *this, lvl);
  }

  /** @brief Queues a record. Any thread. */
  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl == level::off) {
      return;
    }
    const typename batches::outcome o = batches_.template add<RecordCapacity>(
        [this, &msg](span<char> room) noexcept { return encode_otlp_record(room, msg, options_.clock); }, ",");
    if (o == batches::outcome::full) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
    }
    if (o == batches::outcome::first || batches_.waiting() >= Capacity / 2) {
      (void)wake_.post();
    }
  }
  /** @brief Sends what is there now rather than after the delay. Any thread. */
  void flush() const noexcept {
    hurry_.store(true, std::memory_order_release);
    (void)wake_.post();
  }

  /** @brief Records that did not fit into the buffer. */
  [[nodiscard]] std::size_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
  /** @brief Requests given up, each with all its records. */
  [[nodiscard]] std::size_t failed_requests() const noexcept { return given_up_.load(std::memory_order_relaxed); }
  /** @brief Whether records wait or are on their way. */
  [[nodiscard]] bool pending() const noexcept {
    return sending_.load(std::memory_order_acquire) || batches_.waiting() != 0;
  }

private:
  static constexpr std::size_t front = 1024; // for the prefix
  using batches = detail::log_batches<Capacity, Mutex, front, otlp_suffix.size()>;

  // All of these run on the strand.
  void woken() noexcept {
    if (sending_.load(std::memory_order_relaxed)) {
      return;
    }
    if (hurry_.exchange(false, std::memory_order_acquire) || batches_.waiting() >= Capacity / 2) {
      (void)timer_.cancel();
      send_batch();
    } else if (!timer_.pending() && batches_.waiting() != 0) {
      timer_.start_after(reactor_, options_.delay);
    }
  }
  void due() noexcept {
    if (sending_.load(std::memory_order_relaxed)) {
      send(); // again, after a pause
    } else {
      send_batch();
    }
  }
  void send_batch() noexcept {
    sending_.store(true, std::memory_order_release);
    span<char> batch = batches_.take();
    if (batch.empty()) {
      sending_.store(false, std::memory_order_release);
      return;
    }
    // The prefix is built at the start of its room, then moved up against the records.
    const std::size_t size = otlp_prefix(batch.first(front), options_.resource).size();
    for (std::size_t i = size; i-- != 0;) {
      batch[front - size + i] = batch[i];
    }
    batch.last(otlp_suffix.size()).copy_from(otlp_suffix.as_span());
    request_.method = "POST";
    request_.url = options_.url;
    RELOCO_UNSAFE("the request points into the sink, which does not move; nothing changes the headers, nor the batch "
                  "until the next take(), after the answer") {
      const reloco::io::detail::pinned_self<otlp_http_sink> self(this);
      self->request_.headers = self->headers_.as_span().first(extra_ + 1);
      self->request_.body = batch.subspan(front - size).as_bytes();
    }
    request_.repeatable = true; // a collector may get a record twice, rather than never
    attempt_ = 0;
    pause_ = options_.retry_after;
    send();
  }
  void send() noexcept {
    ++attempt_;
    RELOCO_UNSAFE("the sink does not move, and its fetch dies with it, so the handler never runs on a dead one") {
      const reloco::io::detail::pinned_self<otlp_http_sink> self(this);
      fetch_.start(request_, [self](reloco::result<reloco::io::http_response> got) noexcept {
        self->status_ = got ? got->status() : 0U;
        (void)self->fetched_.post(); // to the strand; publishes status_
      });
    }
  }
  void answered() noexcept {
    const bool later = status_ == 0 || status_ == 429 || (status_ >= 502 && status_ <= 504);
    if (later && attempt_ < options_.attempts) {
      timer_.start_after(reactor_, pause_);
      pause_ = pause_ + pause_;
      return;
    }
    if (status_ < 200 || status_ > 299) {
      given_up_.fetch_add(1, std::memory_order_relaxed);
    }
    sending_.store(false, std::memory_order_release);
    woken();
  }

  const reactor_type &reactor_;
  otlp_http_options options_;
  batches batches_{};
  reloco::array<reloco::http::header, max_headers> headers_{};
  std::size_t extra_{0};
  reloco::io::http_request request_{};
  unsigned status_{0};
  unsigned attempt_{0};
  reloco::duration pause_{};
  std::atomic<bool> sending_{false};
  mutable std::atomic<bool> hurry_{false};
  mutable std::atomic<std::size_t> dropped_{0};
  std::atomic<std::size_t> given_up_{0};
  reloco::io::http_fetch<Dialer> fetch_;
  typename reactor_type::strand strand_;
  typename reactor_type::completion wake_;
  typename reactor_type::completion fetched_;
  typename reactor_type::timer timer_{};
  typename reactor_type::strand_closer closer_; // destroyed first: the callbacks use several members
};

template <typename Dialer, std::size_t Capacity, std::size_t RecordCapacity, typename Mutex>
struct log_sink_traits<otlp_http_sink_tag<otlp_http_sink<Dialer, Capacity, RecordCapacity, Mutex>>> {
  using context_type = otlp_http_sink<Dialer, Capacity, RecordCapacity, Mutex>;
  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
  static void flush(const context_type &ctx) noexcept { ctx.flush(); }
};

} // namespace microfmt::log

template <typename Dialer, std::size_t Capacity, std::size_t RecordCapacity, typename Mutex>
struct RELOCO_UNSAFE("shared access queues records under the lock, uses atomics, reads options that never change, and "
                     "posts the completion, which is lock-free")
    reloco::is_sync<microfmt::log::otlp_http_sink<Dialer, Capacity, RecordCapacity, Mutex>> : std::true_type {};

#endif // RELOCO_IO_HAS_SOCKETS
