// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file rate_limit.hpp
 * @brief Logging that thins itself out at a call site: once, every Nth time, or at most N per period.
 *
 * ```cpp
 * MICROFMT_LOGGER_LOG_ONCE(log, microfmt::log::level::warn, "sensor {} not calibrated", id);
 * MICROFMT_LOGGER_LOG_EVERY_N(log, microfmt::log::level::debug, 1000, "rx queue depth {}", depth);
 * MICROFMT_LOGGER_LOG_RATE_LIMITED(log, microfmt::log::level::err, 5, reloco::duration::from_secs(1),
 *                                  "CRC error on frame {}", seq);
 * ```
 *
 * Each expansion keeps its own state in a function-local static with a `constexpr` constructor (constant
 * initialization: no guard variable, safe before `main` and with `-fno-threadsafe-statics`). The level is checked
 * first, so a disabled level neither logs nor uses up the call site's quota. The `MICROFMT_LOG_*` forms use the
 * default logger, under the same conditions as `MICROFMT_LOG_INFO` and friends.
 *
 * The rate limit lets through `burst` messages at once and then one every `period / burst` (a token bucket: at
 * most `burst` per `period` over any window). When a message gets through after others were dropped, it is
 * preceded by `N similar messages suppressed` at the same level and location. The rate-limited forms need
 * `reloco::instant::now()`; without a clock, call `rate_limiter::try_acquire(now_ns, ...)` with your own time.
 *
 * All state is lock-free and never blocks, so the macros may be used in interrupt handlers (if the logger may):
 * `once_flag` and `every_n_counter` use 32-bit atomics, and `rate_limiter` guards its 64-bit clock with a
 * try-lock flag (an `atomic<bool>`) rather than a 64-bit atomic, which Cortex-M and 32-bit RISC-V lack. A message that
 * finds the limiter busy in another thread counts as suppressed.
 */

#include "macros.hpp"
#include <atomic>
#include <cstdint>
#include <reloco/instant.hpp>
#include <reloco/int_ops.hpp>

namespace microfmt::log {

/** @brief True exactly once, for the first caller. */
class once_flag {
public:
  constexpr once_flag() noexcept = default;
  once_flag(const once_flag &) = delete;
  once_flag &operator=(const once_flag &) = delete;

  /** @brief True for the first call only (across threads). */
  [[nodiscard]] bool first() const noexcept {
    return !done_.load(std::memory_order_relaxed) && !done_.exchange(true, std::memory_order_relaxed);
  }

private:
  mutable std::atomic<bool> done_{false};
};

/** @brief True for the 1st, (n+1)th, (2n+1)th, ... call. */
class every_n_counter {
public:
  constexpr every_n_counter() noexcept = default;
  every_n_counter(const every_n_counter &) = delete;
  every_n_counter &operator=(const every_n_counter &) = delete;

  /** @brief True on every @p n th call, starting with the first; @p n of 0 or 1 means every call. */
  [[nodiscard]] bool next(std::uint32_t n) const noexcept {
    if (n <= 1) {
      return true;
    }
    std::uint32_t seen = count_.load(std::memory_order_relaxed);
    std::uint32_t after = 0;
    do {
      after = reloco::saturating_sum(seen, 1U) >= n ? 0 : seen + 1;
    } while (!count_.compare_exchange_weak(seen, after, std::memory_order_relaxed));
    return seen == 0;
  }

private:
  mutable std::atomic<std::uint32_t> count_{0};
};

/** @brief What `rate_limiter::try_acquire` decided. */
struct rate_decision {
  bool allowed;
  std::uint32_t suppressed; ///< When allowed: how many were refused since the last allowed one (saturating).
};

/**
 * @brief Token-bucket limit of `burst` events per `period`, as a GCRA ("generic cell rate algorithm"): one
 * 64-bit "theoretical arrival time" instead of a token count and refill time.
 * @details The limit is passed on every call, so a default-constructed limiter can be a constant-initialized
 * static. Not a fair queue: under contention a caller that finds the limiter busy is refused.
 */
class rate_limiter {
public:
  constexpr rate_limiter() noexcept = default;
  rate_limiter(const rate_limiter &) = delete;
  rate_limiter &operator=(const rate_limiter &) = delete;

  /**
   * @brief Takes one event at @p now_ns (any monotonic nanosecond clock), allowing at most @p burst per
   * @p period_ns. A @p burst of 0 refuses everything; a @p period_ns of 0 allows everything.
   */
  [[nodiscard]] rate_decision try_acquire(std::uint64_t now_ns, std::uint32_t burst,
                                          std::uint64_t period_ns) const noexcept {
    if (burst == 0 || busy_.exchange(true, std::memory_order_acquire)) {
      count_suppressed();
      return {false, 0};
    }
    const std::uint64_t interval = period_ns / burst;
    const std::uint64_t tolerance = reloco::saturating_product(interval, burst - 1U);
    // busy_ (acquire/release) orders tat_ns_ between holders; relaxed is enough inside.
    const std::uint64_t tat = tat_ns_.load(std::memory_order_relaxed);
    const std::uint64_t earliest = tat > now_ns ? tat : now_ns;
    const bool allowed = earliest - now_ns <= tolerance;
    if (allowed) {
      tat_ns_.store(earliest + interval, std::memory_order_relaxed);
    }
    busy_.store(false, std::memory_order_release);
    if (!allowed) {
      count_suppressed();
      return {false, 0};
    }
    return {true, suppressed_.exchange(0, std::memory_order_relaxed)};
  }

#if RELOCO_DETAIL_INSTANT_HAS_NOW
  /** @brief As above, at `reloco::instant::now()`, with the period as a `reloco::duration`. */
  [[nodiscard]] rate_decision try_acquire(std::uint32_t burst, reloco::duration period) const noexcept {
    const reloco::duration since = reloco::instant::now().saturating_duration_since(reloco::instant());
    return try_acquire(to_nanos(since), burst, to_nanos(period));
  }
#endif

private:
  static std::uint64_t to_nanos(reloco::duration d) noexcept {
    constexpr std::uint64_t max_secs = UINT64_MAX / 1'000'000'000U - 1;
    const std::uint64_t secs = d.as_secs() > max_secs ? max_secs : d.as_secs();
    return secs * 1'000'000'000U + d.subsec_nanos();
  }

  void count_suppressed() const noexcept {
    std::uint32_t seen = suppressed_.load(std::memory_order_relaxed);
    while (seen != UINT32_MAX && !suppressed_.compare_exchange_weak(seen, seen + 1, std::memory_order_relaxed)) {
    }
  }

  // All atomic, so call sites share one limiter from any thread (Sync), through a `static const`.
  mutable std::atomic<bool> busy_{false};
  mutable std::atomic<std::uint64_t> tat_ns_{0};
  mutable std::atomic<std::uint32_t> suppressed_{0};
};

} // namespace microfmt::log

// ============================================================================
// Targeted logger forms
// ============================================================================

/** @brief Logs at @p lvl the first time this line runs with @p lvl enabled, never again. */
#define MICROFMT_LOGGER_LOG_ONCE(logger_instance, lvl, ...)                                                            \
  do {                                                                                                                 \
    if ((logger_instance).should_log(lvl)) {                                                                           \
      static const ::microfmt::log::once_flag microfmt_once_flag_;                                                     \
      if (microfmt_once_flag_.first()) {                                                                               \
        (logger_instance).log_loc(::reloco::call_location_ref::current(), lvl, __VA_ARGS__);                           \
      }                                                                                                                \
    }                                                                                                                  \
  } while (0)

/** @brief Logs at @p lvl the 1st, (n+1)th, (2n+1)th, ... time this line runs with @p lvl enabled. */
#define MICROFMT_LOGGER_LOG_EVERY_N(logger_instance, lvl, n, ...)                                                      \
  do {                                                                                                                 \
    if ((logger_instance).should_log(lvl)) {                                                                           \
      static const ::microfmt::log::every_n_counter microfmt_every_n_counter_;                                         \
      if (microfmt_every_n_counter_.next(n)) {                                                                         \
        (logger_instance).log_loc(::reloco::call_location_ref::current(), lvl, __VA_ARGS__);                           \
      }                                                                                                                \
    }                                                                                                                  \
  } while (0)

#if RELOCO_DETAIL_INSTANT_HAS_NOW
/**
 * @brief Logs at @p lvl at most @p burst times per @p period (a `reloco::duration`) from this line, prefixed by a
 * count of the messages dropped since the last one that got through.
 */
#define MICROFMT_LOGGER_LOG_RATE_LIMITED(logger_instance, lvl, burst, period, ...)                                     \
  do {                                                                                                                 \
    if ((logger_instance).should_log(lvl)) {                                                                           \
      static const ::microfmt::log::rate_limiter microfmt_rate_limiter_;                                               \
      const ::microfmt::log::rate_decision microfmt_rate_decision_ =                                                   \
          microfmt_rate_limiter_.try_acquire(burst, period);                                                           \
      if (microfmt_rate_decision_.allowed) {                                                                           \
        const ::reloco::call_location_ref microfmt_rate_loc_ = ::reloco::call_location_ref::current();                 \
        if (microfmt_rate_decision_.suppressed != 0) {                                                                 \
          (logger_instance)                                                                                            \
              .log_loc(microfmt_rate_loc_, lvl, "{} similar messages suppressed", microfmt_rate_decision_.suppressed); \
        }                                                                                                              \
        (logger_instance).log_loc(microfmt_rate_loc_, lvl, __VA_ARGS__);                                               \
      }                                                                                                                \
    }                                                                                                                  \
  } while (0)
#endif

// ============================================================================
// Default logger forms
// ============================================================================

#if defined(MICROFMT_DEFAULT_LOGGER)

#define MICROFMT_LOG_ONCE(lvl, ...) MICROFMT_LOGGER_LOG_ONCE(MICROFMT_DEFAULT_LOGGER, lvl, __VA_ARGS__)
#define MICROFMT_LOG_EVERY_N(lvl, n, ...) MICROFMT_LOGGER_LOG_EVERY_N(MICROFMT_DEFAULT_LOGGER, lvl, n, __VA_ARGS__)
#if RELOCO_DETAIL_INSTANT_HAS_NOW
#define MICROFMT_LOG_RATE_LIMITED(lvl, burst, period, ...)                                                             \
  MICROFMT_LOGGER_LOG_RATE_LIMITED(MICROFMT_DEFAULT_LOGGER, lvl, burst, period, __VA_ARGS__)
#endif

#elif defined(MICROFMT_ENABLE_DEFAULT_LOGGER)

#define MICROFMT_LOG_ONCE(lvl, ...)                                                                                    \
  do {                                                                                                                 \
    if (const auto microfmt_default_logger = ::microfmt::log::detail::default_logger_ref()) {                          \
      MICROFMT_LOGGER_LOG_ONCE(microfmt_default_logger.value(), lvl, __VA_ARGS__);                                     \
    }                                                                                                                  \
  } while (0)
#define MICROFMT_LOG_EVERY_N(lvl, n, ...)                                                                              \
  do {                                                                                                                 \
    if (const auto microfmt_default_logger = ::microfmt::log::detail::default_logger_ref()) {                          \
      MICROFMT_LOGGER_LOG_EVERY_N(microfmt_default_logger.value(), lvl, n, __VA_ARGS__);                               \
    }                                                                                                                  \
  } while (0)
#if RELOCO_DETAIL_INSTANT_HAS_NOW
#define MICROFMT_LOG_RATE_LIMITED(lvl, burst, period, ...)                                                             \
  do {                                                                                                                 \
    if (const auto microfmt_default_logger = ::microfmt::log::detail::default_logger_ref()) {                          \
      MICROFMT_LOGGER_LOG_RATE_LIMITED(microfmt_default_logger.value(), lvl, burst, period, __VA_ARGS__);              \
    }                                                                                                                  \
  } while (0)
#endif

#endif
