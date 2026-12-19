// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file extended_sink.hpp
 * @brief "Advanced" log sinks that see @ref extended_log_msg metadata and can
 * report being full, plus a fixed-capacity fan-out sink that applies
 * back-pressure across several of them.
 *
 * These sinks intentionally do *not* mirror the legacy @ref log_sink API:
 * their `log` takes an @ref extended_log_msg and they may expose `full`.
 *
 * They are written from several threads and interrupt contexts at once, so they are Sync, as a Rust
 * `&(dyn Sink + Sync)`: a backend's entry points take its context by `const &` and the context guards its own
 * state (a lock, atomics). A context that is not Sync goes through the unsafe @ref extended_log_sink::unsynchronized.
 *
 * @code
 * // A backend: tag + traits. `context_type` holds the state.
 * struct my_ring_tag {};
 * struct my_ring { / * ring buffer behind its own lock (reloco::guarded_mutex), ... * / };
 *
 * template <> struct microfmt::log::extended_log_sink_traits<my_ring_tag> {
 *   using context_type = my_ring;
 *
 *   // Mandatory. msg.meta.can_wait() == false (IRQ): overwrite the oldest
 *   // data when full. == true (thread): the fan-out already waited for
 *   // space, so just append, and drop only if that raced.
 *   static void log(const my_ring &ctx, const microfmt::log::extended_log_msg &msg) noexcept;
 *
 *   // Optional. true when `msg` would not fit without waiting/overwriting.
 *   static bool full(const my_ring &ctx, const microfmt::log::extended_log_msg &msg) noexcept;
 *
 *   // Optional.
 *   static void flush(const my_ring &ctx) noexcept;
 * };
 * @endcode
 */

#include "../microfmt.hpp"
#include "extended_msg.hpp"
#include "sink.hpp"
#include "sync.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/send_sync.hpp>
#include <type_traits>

namespace microfmt::log {

/**
 * @brief Customization point for @ref extended_log_sink backends.
 *
 * Requires a non-void, Sync `context_type` and `log(const context_type &, const
 * extended_log_msg &) noexcept`; `full(const context_type &, const
 * extended_log_msg &) -> bool` and `flush(const context_type &)` are optional.
 */
template <typename Tag> struct extended_log_sink_traits;

namespace detail {

template <typename Tag, typename = void> struct has_extended_full_impl : std::false_type {};
template <typename Tag>
struct has_extended_full_impl<Tag, std::enable_if_t<std::is_convertible_v<
                                       decltype(extended_log_sink_traits<Tag>::full(
                                           std::declval<const typename extended_log_sink_traits<Tag>::context_type &>(),
                                           std::declval<const extended_log_msg &>())),
                                       bool>>> : std::true_type {};
template <typename Tag> inline constexpr bool has_extended_full = has_extended_full_impl<Tag>::value;

template <typename Tag, typename = void> struct has_extended_flush_impl : std::false_type {};
template <typename Tag>
struct has_extended_flush_impl<Tag, std::void_t<decltype(extended_log_sink_traits<Tag>::flush(
                                        std::declval<const typename extended_log_sink_traits<Tag>::context_type &>()))>>
    : std::true_type {};
template <typename Tag> inline constexpr bool has_extended_flush = has_extended_flush_impl<Tag>::value;

} // namespace detail

/**
 * @brief Type-erased handle to an advanced log sink backend, with a severity
 * threshold. Same two-word-plus-vtable shape as @ref log_sink. Sync and Send: it is built only from Sync
 * contexts (or through the unsafe @ref unsynchronized), and every entry takes the context by `const &`.
 */
class MICROFMT_API_CLASS RELOCO_POINTER extended_log_sink {
public:
  struct vtable {
    void (*log)(const void *ctx, const extended_log_msg &msg) noexcept = nullptr;
    /** @brief `nullptr` when the backend cannot report fullness. */
    bool (*full)(const void *ctx, const extended_log_msg &msg) noexcept = nullptr;
    /** @brief `nullptr` when the backend cannot flush. */
    void (*flush)(const void *ctx) noexcept = nullptr;
  };

  constexpr extended_log_sink() noexcept = default;

  /** @brief Binds the Sync context @p ctx, which every thread holding a copy of the handle shares. */
  template <typename Tag, typename Context, typename Traits = extended_log_sink_traits<Tag>,
            std::enable_if_t<std::is_convertible_v<const Context *, const typename Traits::context_type *> &&
                                 reloco::is_sync_v<typename Traits::context_type>,
                             int> = 0>
  constexpr extended_log_sink(Tag, const Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS,
                              level lvl = level::trace) noexcept
      : extended_log_sink(Tag{}, static_cast<const typename Traits::context_type *>(&ctx), lvl) {}

  /**
   * @brief Binds a context that is not Sync. Unsafe: the caller keeps the handle, and every copy of it, on one
   * thread at a time (as with `allocator_ref::unsynchronized`).
   */
  template <typename Tag, typename Context, typename Traits = extended_log_sink_traits<Tag>,
            std::enable_if_t<std::is_convertible_v<const Context *, const typename Traits::context_type *>, int> = 0>
  RELOCO_UNSAFE("callers keep the handle and its copies on one thread at a time: the context is not synchronized")
  [[nodiscard]] static constexpr extended_log_sink
      unsynchronized(Tag, const Context &ctx RELOCO_LIFETIMEBOUND, level lvl = level::trace) noexcept {
    return extended_log_sink(Tag{}, static_cast<const typename Traits::context_type *>(&ctx), lvl);
  }

  // A temporary context would dangle immediately.
  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr extended_log_sink(Tag, Context &&, level = level::trace) = delete;

  /** @brief Emits @p msg unless it is below this sink's threshold. */
  void log(const extended_log_msg &msg) const noexcept {
    if (static_cast<bool>(vtbl_) && msg.lvl >= lvl_) {
      vtbl_->log(ctx_.get(), msg);
    }
  }

  /** @brief Reports whether the backend can say it is full. */
  [[nodiscard]] constexpr bool can_report_full() const noexcept {
    return static_cast<bool>(vtbl_) && vtbl_->full != nullptr;
  }

  /**
   * @brief Whether @p msg could not be accepted right now without waiting or
   * overwriting. `false` for backends that cannot report fullness and for
   * records the threshold would drop anyway.
   */
  [[nodiscard]] bool full(const extended_log_msg &msg) const noexcept {
    return can_report_full() && msg.lvl >= lvl_ && vtbl_->full(ctx_.get(), msg);
  }

  [[nodiscard]] constexpr bool can_flush() const noexcept {
    return static_cast<bool>(vtbl_) && vtbl_->flush != nullptr;
  }

  void flush() const noexcept {
    if (can_flush()) {
      vtbl_->flush(ctx_.get());
    }
  }

  void set_level(level l) noexcept { lvl_ = l; }
  [[nodiscard]] constexpr bool should_log(level l) const noexcept { return l >= lvl_; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return static_cast<bool>(vtbl_); }

private:
  template <typename Tag>
  constexpr extended_log_sink(Tag, const typename extended_log_sink_traits<Tag>::context_type *ctx RELOCO_LIFETIMEBOUND,
                              level lvl) noexcept
      : ctx_(ctx), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()), lvl_(lvl) {}

  template <typename Tag> using ctx_t = typename extended_log_sink_traits<Tag>::context_type;

  template <typename Tag> static void log_entry(const void *ctx, const extended_log_msg &msg) noexcept {
    extended_log_sink_traits<Tag>::log(context_as<ctx_t<Tag>>(ctx), msg);
  }

  template <typename Tag> [[nodiscard]] static constexpr auto full_entry() noexcept {
    if constexpr (detail::has_extended_full<Tag>) {
      return +[](const void *ctx, const extended_log_msg &msg) noexcept -> bool {
        return extended_log_sink_traits<Tag>::full(context_as<ctx_t<Tag>>(ctx), msg);
      };
    } else {
      return static_cast<bool (*)(const void *, const extended_log_msg &) noexcept>(nullptr);
    }
  }

  template <typename Tag> [[nodiscard]] static constexpr auto flush_entry() noexcept {
    if constexpr (detail::has_extended_flush<Tag>) {
      return +[](const void *ctx) noexcept { extended_log_sink_traits<Tag>::flush(context_as<ctx_t<Tag>>(ctx)); };
    } else {
      return static_cast<void (*)(const void *) noexcept>(nullptr);
    }
  }

  // The context a constructor stored next to Tag's table: entries of s_vtbl<Tag> run only on it.
  template <typename Context>
  [[nodiscard]] static const Context &context_as(const void *context RELOCO_LIFETIMEBOUND) noexcept {
    RELOCO_UNSAFE("s_vtbl<Tag> is paired only with a context of Tag's context_type, stored by the constructor, which "
                  "keeps it borrowed for as long as the handle lives") {
      return *static_cast<const Context *>(context);
    }
  }

  template <typename Tag> static constexpr vtable s_vtbl{&log_entry<Tag>, full_entry<Tag>(), flush_entry<Tag>()};

  value_ptr<const void> ctx_{};
  reloco::static_ptr<const vtable> vtbl_{};
  level lvl_{level::trace};
};

} // namespace microfmt::log

template <>
struct RELOCO_UNSAFE("built only from Sync contexts, or through unsynchronized(), whose callers keep it on one thread; "
                     "every entry takes the context by const &") reloco::is_send<microfmt::log::extended_log_sink>
    : std::true_type {};
template <>
struct RELOCO_UNSAFE("built only from Sync contexts, or through unsynchronized(), whose callers keep it on one thread; "
                     "every entry takes the context by const &") reloco::is_sync<microfmt::log::extended_log_sink>
    : std::true_type {};

namespace microfmt::log {

template <std::size_t MaxSinks, typename Channel> struct fanout_log_sink_tag {};

/**
 * @brief Fixed-capacity sink that forwards each record to up to `MaxSinks`
 * advanced sinks ("pins"), applies back-pressure when one is full, and keeps
 * thread-context writers in FIFO order. Nothing here busy-waits.
 *
 * Two classes of writer:
 *
 *  - **Priority writers** (`meta.can_wait()` clear: IRQ, NMI, ...) never
 *    queue and never sleep. They write straight to every pin, which
 *    overwrites its oldest data or drops. They take no fan-out lock at all,
 *    so a sleeping thread writer can never delay them.
 *  - **Thread writers** (`meta.can_wait()` set) take a ticket under the
 *    channel lock and sleep on the channel until it is their turn (strict
 *    arrival order, one writer at a time). The turn holder then, if any pin
 *    is full, sleeps up to @ref set_wait_timeout_us for space and otherwise
 *    discards the record (counted in @ref dropped). It writes outside the
 *    channel lock and hands the turn on, waking the queue.
 *
 * Readers take only their pin's own lock; afterwards they call
 * @ref notify_space (thread context: it takes the channel lock) to wake the
 * writers. Lock order: channel lock, then pin lock. Call @ref notify_space
 * after releasing the pin lock.
 *
 * Pins must make `log` safe against concurrent priority writers (their own
 * short lock). A priority writer may refill a pin after the turn holder
 * saw space; the pin then drops that thread record (its `can_wait` is set).
 *
 * @code
 * // Two pins; thread writers sleep on a condition variable, FIFO.
 * microfmt::log::fanout_log_sink<2, microfmt::log::condition_variable_wait_channel> fan;
 * fan.add_sink(uart_ring_sink);          // advanced sinks, bound to their own contexts
 * fan.add_sink(flash_ring_sink);
 * fan.set_wait_timeout_us(5000);         // a thread waits up to 5 ms for space, per record
 *
 * microfmt::log::extended_logger<> logger("kern", fan.as_sink());
 *
 * // Consumer thread: drain one pin (under that pin's own lock), then:
 * fan.notify_space();                    // or hand fan.notifier() to the pin's reader
 * @endcode
 *
 * @tparam MaxSinks Capacity of the sink table.
 * @tparam Channel Outer lock + sleep/wake primitive, see `sync.hpp`.
 */
template <std::size_t MaxSinks, typename Channel = null_wait_channel> class fanout_log_sink {
  static_assert(MaxSinks > 0, "fanout_log_sink needs room for at least one sink");

  struct RELOCO_POINTER channel_guard {
    explicit channel_guard(const Channel &c RELOCO_LIFETIMEBOUND) noexcept : c_(c) { c_.lock(); }
    ~channel_guard() noexcept {
      RELOCO_UNSAFE("the constructor took the lock, and this guard holds it until now") { c_.unlock(); }
    }
    // Waits on the channel; the guard is the proof the lock is held (as Condvar::wait takes the MutexGuard).
    template <typename Pred> [[nodiscard]] bool wait_for(std::uint64_t timeout_us, Pred pred) noexcept {
      RELOCO_UNSAFE("this guard holds the channel's lock") { return c_.wait_for(timeout_us, pred); }
    }
    channel_guard(const channel_guard &) = delete;
    channel_guard &operator=(const channel_guard &) = delete;
    const Channel &c_;
  };

public:
  using tag = fanout_log_sink_tag<MaxSinks, Channel>;

  fanout_log_sink() noexcept = default;
  fanout_log_sink(const fanout_log_sink &) = delete;
  fanout_log_sink &operator=(const fanout_log_sink &) = delete;

  /**
   * @brief Appends @p s; returns `false` when the table is full. Thread
   * context only. Safe against concurrent writers of both classes.
   */
  bool add_sink(extended_log_sink s RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept {
    channel_guard g(channel_);
    const std::size_t n = count_.load(std::memory_order_relaxed);
    if (n >= MaxSinks) {
      return false;
    }
    sinks_[n] = s;
    count_.store(n + 1, std::memory_order_release); // publish to lock-free priority writers
    return true;
  }

  /** @brief Longest a turn holder sleeps for space, per record. */
  void set_wait_timeout_us(std::uint64_t us) const noexcept { timeout_us_.store(us, std::memory_order_relaxed); }

  /** @brief Handle for use as a sink (e.g. by `extended_logger`). */
  [[nodiscard]] extended_log_sink as_sink(level lvl = level::trace) const & noexcept RELOCO_LIFETIMEBOUND {
    return extended_log_sink(tag{}, *this, lvl);
  }
  extended_log_sink as_sink(level = level::trace) const && = delete;

  /** @brief Reader side: tells waiting writers that space may have been freed. Thread context. */
  void notify_space() const noexcept {
    channel_guard g(channel_);
    channel_.wake_all();
  }

  /** @brief @ref notify_space as a callback for a pin's consumer. */
  [[nodiscard]] space_notifier notifier() const & noexcept RELOCO_LIFETIMEBOUND {
    return space_notifier(reloco::function_ref<void()>(reloco::nontype<&fanout_log_sink::notify_space>, *this));
  }

  /** @brief Thread records discarded because a pin stayed full for the whole wait. */
  [[nodiscard]] std::size_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }

  void log_impl(const extended_log_msg &msg) const noexcept {
    if (!msg.meta.can_wait()) {
      write_through(msg);
      return;
    }

    bool accepted = false;
    {
      channel_guard g(channel_);
      const std::uint32_t ticket = next_ticket_.fetch_add(1, std::memory_order_relaxed);
      // Strict arrival order: sleep (never spin) until every earlier writer finished.
      (void)g.wait_for(wait_forever, [this, ticket] { return serving_.load(std::memory_order_relaxed) == ticket; });
      accepted = !any_full(msg) ||
                 g.wait_for(timeout_us_.load(std::memory_order_relaxed), [this, &msg] { return !any_full(msg); });
    }

    if (accepted) {
      write_through(msg);
    } else {
      dropped_.fetch_add(1, std::memory_order_relaxed);
    }

    channel_guard g(channel_);
    serving_.fetch_add(1, std::memory_order_relaxed);
    channel_.wake_all();
  }

  [[nodiscard]] bool full_impl(const extended_log_msg &msg) const noexcept { return any_full(msg); }

  void flush_impl() const noexcept {
    const std::size_t n = count_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < n; ++i) {
      sinks_[i].flush();
    }
  }

private:
  [[nodiscard]] bool any_full(const extended_log_msg &msg) const noexcept {
    const std::size_t n = count_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < n; ++i) {
      if (sinks_[i].full(msg)) {
        return true;
      }
    }
    return false;
  }

  void write_through(const extended_log_msg &msg) const noexcept {
    const std::size_t n = count_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < n; ++i) {
      sinks_[i].log(msg);
    }
  }

  Channel channel_{};
  microfmt::array<extended_log_sink, MaxSinks> sinks_{};
  std::atomic<std::size_t> count_{0};
  // Changed only under channel_; atomic (relaxed) so shared writers need no other cell.
  mutable std::atomic<std::uint32_t> next_ticket_{0};
  mutable std::atomic<std::uint32_t> serving_{0};
  mutable std::atomic<std::uint64_t> timeout_us_{0};
  mutable std::atomic<std::size_t> dropped_{0};
};

template <std::size_t MaxSinks, typename Channel>
struct extended_log_sink_traits<fanout_log_sink_tag<MaxSinks, Channel>> {
  using context_type = fanout_log_sink<MaxSinks, Channel>;

  static void log(const context_type &ctx, const extended_log_msg &msg) noexcept { ctx.log_impl(msg); }
  static bool full(const context_type &ctx, const extended_log_msg &msg) noexcept { return ctx.full_impl(msg); }
  static void flush(const context_type &ctx) noexcept { ctx.flush_impl(); }
};

} // namespace microfmt::log
