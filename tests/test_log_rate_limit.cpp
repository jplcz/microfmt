// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/log/logger.hpp>
#include <microfmt/log/rate_limit.hpp>

#include <atomic>
#include <cstdint>
#include <reloco/scope.hpp>
#include <string>
#include <utility>
#include <vector>

namespace {

// The capture backend is stateless (a plain function), so what it receives goes to a per-thread record
// (Rust: thread_local!): each test reads only what its own thread logged.
thread_local std::vector<std::string> captured;

struct capture_tag {};

} // namespace

namespace microfmt::log {
template <> struct log_sink_traits<capture_tag> {
  using context_type = void;

  static void log(const log_msg &msg) noexcept { captured.emplace_back(msg.payload.to_std()); }
};
} // namespace microfmt::log

namespace {

using microfmt::log::level;

microfmt::log::logger make_logger() {
  return microfmt::log::logger("rate", microfmt::log::sync_log_sink(capture_tag{}, level::trace));
}

void log_once(microfmt::log::logger &log, int i) { MICROFMT_LOGGER_LOG_ONCE(log, level::warn, "once {}", i); }

void log_every_3(microfmt::log::logger &log, int i) { MICROFMT_LOGGER_LOG_EVERY_N(log, level::info, 3, "every {}", i); }

} // namespace

TEST(LogRateLimitTest, OnceLogsOnlyTheFirstCall) {
  captured.clear();
  auto log = make_logger();
  for (int i = 0; i < 5; ++i) {
    log_once(log, i);
  }
  ASSERT_EQ(captured.size(), 1U);
  EXPECT_EQ(captured.at(0), "once 0");
}

TEST(LogRateLimitTest, EveryNLogsFirstAndEveryNth) {
  captured.clear();
  auto log = make_logger();
  for (int i = 0; i < 7; ++i) {
    log_every_3(log, i);
  }
  EXPECT_EQ(captured, (std::vector<std::string>{"every 0", "every 3", "every 6"}));
}

TEST(LogRateLimitTest, DisabledLevelDoesNotUseTheQuota) {
  captured.clear();
  auto log = make_logger();
  log.set_level(level::err);
  auto site = [&log](int i) { MICROFMT_LOGGER_LOG_ONCE(log, level::warn, "late {}", i); };
  site(1);
  log.set_level(level::trace);
  site(2);
  site(3);
  EXPECT_EQ(captured, (std::vector<std::string>{"late 2"}));
}

TEST(LogRateLimitTest, EveryNCounterEdgeCases) {
  microfmt::log::every_n_counter c;
  EXPECT_TRUE(c.next(0));
  EXPECT_TRUE(c.next(1));
  EXPECT_TRUE(c.next(2));
  EXPECT_FALSE(c.next(2));
  EXPECT_TRUE(c.next(2));
}

TEST(LogRateLimitTest, LimiterAllowsBurstThenSteadyRate) {
  microfmt::log::rate_limiter rl;
  constexpr std::uint64_t second = 1'000'000'000;
  // 4 per second: a burst of 4, then one every 250 ms.
  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(rl.try_acquire(10 * second, 4, second).allowed) << i;
  }
  EXPECT_FALSE(rl.try_acquire(10 * second, 4, second).allowed);
  EXPECT_FALSE(rl.try_acquire(10 * second + 249'000'000, 4, second).allowed);
  const auto d = rl.try_acquire(10 * second + 250'000'000, 4, second);
  EXPECT_TRUE(d.allowed);
  EXPECT_EQ(d.suppressed, 2U);
  EXPECT_FALSE(rl.try_acquire(10 * second + 250'000'000, 4, second).allowed);
  // After a long quiet spell the full burst is available again, and no more.
  int allowed = 0;
  for (int i = 0; i < 10; ++i) {
    allowed += rl.try_acquire(100 * second, 4, second).allowed ? 1 : 0;
  }
  EXPECT_EQ(allowed, 4);
}

TEST(LogRateLimitTest, LimiterZeroBurstAndZeroPeriod) {
  microfmt::log::rate_limiter none;
  EXPECT_FALSE(none.try_acquire(0, 0, 1000).allowed);
  microfmt::log::rate_limiter all;
  for (int i = 0; i < 100; ++i) {
    EXPECT_TRUE(all.try_acquire(5, 3, 0).allowed);
  }
}

TEST(LogRateLimitTest, LimiterNeverExceedsBurstAcrossThreads) {
  microfmt::log::rate_limiter rl;
  std::atomic<int> allowed{0};
  auto threads_scope = reloco::scope([&](reloco::thread_scope &s) noexcept {
    std::vector<reloco::scoped_join_handle<void>> threads; // a dropped handle joins: keep them to run together
    for (int t = 0; t < 8; ++t) {
      auto h = s.spawn([&rl, &allowed]() noexcept {
        for (int i = 0; i < 1000; ++i) {
          if (rl.try_acquire(1'000'000, 10, 1'000'000'000'000ULL).allowed) {
            allowed.fetch_add(1, std::memory_order_relaxed);
          }
        }
      });
      ASSERT_TRUE(h.has_value());
      threads.push_back(std::move(*h));
    }
  });
  ASSERT_TRUE(threads_scope.has_value());
  EXPECT_LE(allowed.load(), 10);
  EXPECT_GE(allowed.load(), 1);
}

#if RELOCO_DETAIL_INSTANT_HAS_NOW
TEST(LogRateLimitTest, RateLimitedMacroReportsSuppressedMessages) {
  captured.clear();
  auto log = make_logger();
  auto site = [&log](int i) {
    MICROFMT_LOGGER_LOG_RATE_LIMITED(log, level::err, 2, reloco::duration::from_secs(3600), "error {}", i);
  };
  for (int i = 0; i < 5; ++i) {
    site(i);
  }
  EXPECT_EQ(captured, (std::vector<std::string>{"error 0", "error 1"}));
}
#endif
