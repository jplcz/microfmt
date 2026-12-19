// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <microfmt/log/extended_logger.hpp>
#include <microfmt/log/extended_sink.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/scope.hpp>
#include <thread>

namespace {

using namespace microfmt::log;

// Bounded record store behind its own lock, so writers on several threads share it (Sync). A full store
// overwrites its oldest record only for contexts that cannot wait.
struct bounded_store_tag {};

class bounded_store {
public:
  static constexpr std::size_t capacity = 2;

  void push(const extended_log_msg &msg) const noexcept {
    auto s = state_.lock();
    state &st = s.get_mut();
    if (st.count == capacity) {
      if (msg.meta.can_wait())
        return;
      st.head = (st.head + 1) % capacity;
      --st.count;
      ++st.overwritten;
    }
    st.tids[(st.head + st.count) % capacity] = msg.meta.tid;
    ++st.count;
  }

  [[nodiscard]] bool is_full() const noexcept {
    auto s = state_.lock();
    return s.get().count == capacity;
  }

  // Reader side: takes only the store's own lock; the caller notifies afterwards.
  bool pop(std::uint32_t &tid) const noexcept {
    auto s = state_.lock();
    state &st = s.get_mut();
    if (st.count == 0)
      return false;
    tid = st.tids[st.head];
    st.head = (st.head + 1) % capacity;
    --st.count;
    return true;
  }

  [[nodiscard]] std::size_t overwritten() const noexcept {
    auto s = state_.lock();
    return s.get().overwritten;
  }

private:
  struct state {
    reloco::array<std::uint32_t, capacity> tids{};
    std::size_t head{0};
    std::size_t count{0};
    std::size_t overwritten{0};
  };
  reloco::guarded_mutex<state> state_{};
};

struct no_full_tag {};
// Counts records; an atomic, so writers share it.
class counter {
public:
  void bump() const noexcept { n_.fetch_add(1, std::memory_order_relaxed); }
  [[nodiscard]] int n() const noexcept { return n_.load(std::memory_order_relaxed); }

private:
  mutable std::atomic<int> n_{0};
};

} // namespace

template <> struct microfmt::log::extended_log_sink_traits<bounded_store_tag> {
  using context_type = bounded_store;
  static void log(const bounded_store &ctx, const extended_log_msg &msg) noexcept { ctx.push(msg); }
  static bool full(const bounded_store &ctx, const extended_log_msg &) noexcept { return ctx.is_full(); }
};

template <> struct microfmt::log::extended_log_sink_traits<no_full_tag> {
  using context_type = counter;
  static void log(const counter &ctx, const extended_log_msg &) noexcept { ctx.bump(); }
};

namespace {

// Whether the next record on this thread may wait: what an RTOS reads from its current context.
thread_local bool context_can_wait = false;

log_meta fake_context(const log_msg &) noexcept {
  log_meta m;
  m.pid = 7;
  m.tid = 42;
  m.cpu = 3;
  m.set(log_flag::can_wait, context_can_wait);
  m.set_user_flags(0x5);
  return m;
}

class ExtendedLogTest : public ::testing::Test {
protected:
  bounded_store store;
  counter cnt;
};

} // namespace

TEST_F(ExtendedLogTest, MetaFlagsRoundTrip) {
  log_meta m;
  EXPECT_FALSE(m.can_wait());
  EXPECT_EQ(m.cpu, no_cpu);
  m.set(log_flag::can_wait);
  m.set_user_flags(0xABCD);
  EXPECT_TRUE(m.can_wait());
  EXPECT_EQ(m.user_flags(), 0xABCDU);
  m.set(log_flag::can_wait, false);
  EXPECT_FALSE(m.can_wait());
  EXPECT_EQ(m.user_flags(), 0xABCDU);
}

TEST_F(ExtendedLogTest, ExtendedMsgConvertsToBase) {
  log_meta meta;
  meta.pid = 1;
  log_msg base_msg;
  base_msg.payload = "x";
  extended_log_msg ext(base_msg, meta);
  const log_msg &base = ext;
  EXPECT_EQ(base.payload, "x");
  EXPECT_EQ(ext.meta.pid, 1U);
}

TEST_F(ExtendedLogTest, SinkReportsFullness) {
  extended_log_sink s(bounded_store_tag{}, store);
  extended_log_sink plain(no_full_tag{}, cnt);
  EXPECT_TRUE(s.can_report_full());
  EXPECT_FALSE(plain.can_report_full());

  extended_log_msg msg;
  msg.meta.set(log_flag::can_wait);
  EXPECT_FALSE(s.full(msg));
  s.log(msg);
  s.log(msg);
  EXPECT_TRUE(s.full(msg));
  EXPECT_FALSE(plain.full(msg));
}

TEST_F(ExtendedLogTest, LoggerStampsMetadataFromCallback) {
  context_can_wait = false;
  extended_logger<> logger("t", extended_log_sink(bounded_store_tag{}, store));
  logger.set_level(level::trace);
  logger.set_meta_callback(&fake_context);
  logger.info("hello {}", 1);

  std::uint32_t tid = 0;
  ASSERT_TRUE(store.pop(tid));
  EXPECT_EQ(tid, 42U);
}

TEST_F(ExtendedLogTest, FanoutDiscardsWhenWaitTimesOut) {
  fanout_log_sink<2> fan;
  ASSERT_TRUE(fan.add_sink(extended_log_sink(bounded_store_tag{}, store)));
  ASSERT_TRUE(fan.add_sink(extended_log_sink(no_full_tag{}, cnt)));

  extended_log_msg msg;
  msg.meta.set(log_flag::can_wait);
  auto sink = fan.as_sink();
  sink.log(msg);
  sink.log(msg);
  EXPECT_EQ(cnt.n(), 2);

  sink.log(msg); // store is full and the null channel cannot wait
  EXPECT_EQ(fan.dropped(), 1U);
  EXPECT_EQ(cnt.n(), 2);
  EXPECT_TRUE(sink.full(msg));
}

TEST_F(ExtendedLogTest, FanoutWritesThroughWhenContextCannotWait) {
  fanout_log_sink<2> fan;
  ASSERT_TRUE(fan.add_sink(extended_log_sink(bounded_store_tag{}, store)));
  auto sink = fan.as_sink();

  extended_log_msg msg; // can_wait clear: IRQ-like
  sink.log(msg);
  sink.log(msg);
  sink.log(msg);
  EXPECT_EQ(fan.dropped(), 0U);
  EXPECT_EQ(store.overwritten(), 1U);
}

TEST_F(ExtendedLogTest, FanoutRefusesSinksBeyondCapacity) {
  fanout_log_sink<1> fan;
  EXPECT_TRUE(fan.add_sink(extended_log_sink(no_full_tag{}, cnt)));
  EXPECT_FALSE(fan.add_sink(extended_log_sink(no_full_tag{}, cnt)));
}

// Threads share only what the test owns: the store is a local, not a fixture member behind `this`.
TEST(ExtendedLogThreads, WaiterIsWokenByReader) {
  bounded_store store;
  fanout_log_sink<1, condition_variable_wait_channel> fan;
  ASSERT_TRUE(fan.add_sink(extended_log_sink(bounded_store_tag{}, store)));
  fan.set_wait_timeout_us(5'000'000);
  auto sink = fan.as_sink();

  extended_log_msg msg;
  msg.meta.set(log_flag::can_wait);
  sink.log(msg);
  sink.log(msg); // now full

  auto threads = reloco::scope([&](reloco::thread_scope &s) noexcept {
    auto reader = s.spawn([&]() noexcept {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      std::uint32_t tid = 0;
      EXPECT_TRUE(store.pop(tid));
      fan.notifier().notify();
    });
    ASSERT_TRUE(reader.has_value());
    sink.log(msg); // blocks until the reader frees a slot
  });
  ASSERT_TRUE(threads.has_value());
  EXPECT_EQ(fan.dropped(), 0U);
  EXPECT_TRUE(store.is_full());
}

// Threads share only what the test owns: the store is a local, not a fixture member behind `this`.
TEST(ExtendedLogThreads, ThreadWritersAreOrderedFifo) {
  bounded_store store;
  fanout_log_sink<1, condition_variable_wait_channel> fan;
  ASSERT_TRUE(fan.add_sink(extended_log_sink(bounded_store_tag{}, store)));
  fan.set_wait_timeout_us(5'000'000);
  auto sink = fan.as_sink();

  auto make = [](std::uint32_t tid) {
    extended_log_msg m;
    m.meta.tid = tid;
    m.meta.set(log_flag::can_wait);
    return m;
  };
  sink.log(make(1));
  sink.log(make(2)); // full

  std::uint32_t tid = 0;
  auto threads = reloco::scope([&](reloco::thread_scope &s) noexcept {
    // A blocks on space; B (arriving later) blocks on its turn.
    auto a = s.spawn([&]() noexcept { sink.log(make(10)); });
    ASSERT_TRUE(a.has_value());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto b = s.spawn([&]() noexcept { sink.log(make(11)); });
    ASSERT_TRUE(b.has_value());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    for (int i = 0; i < 2; ++i) {
      ASSERT_TRUE(store.pop(tid));
      fan.notify_space();
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
  });
  ASSERT_TRUE(threads.has_value());

  for (std::uint32_t want : {10U, 11U}) {
    ASSERT_TRUE(store.pop(tid));
    EXPECT_EQ(tid, want);
  }
  EXPECT_EQ(fan.dropped(), 0U);
}

// Threads share only what the test owns: the store is a local, not a fixture member behind `this`.
TEST(ExtendedLogThreads, PriorityWriterNeverWaitsBehindBlockedThreadWriter) {
  bounded_store store;
  fanout_log_sink<1, condition_variable_wait_channel> fan;
  ASSERT_TRUE(fan.add_sink(extended_log_sink(bounded_store_tag{}, store)));
  fan.set_wait_timeout_us(5'000'000);
  auto sink = fan.as_sink();

  extended_log_msg thread_msg;
  thread_msg.meta.set(log_flag::can_wait);
  sink.log(thread_msg);
  sink.log(thread_msg); // full

  auto threads = reloco::scope([&](reloco::thread_scope &s) noexcept {
    auto blocked = s.spawn([&]() noexcept { sink.log(thread_msg); });
    ASSERT_TRUE(blocked.has_value());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    extended_log_msg irq; // can_wait clear
    sink.log(irq);        // returns immediately and overwrites
    EXPECT_EQ(store.overwritten(), 1U);

    std::uint32_t tid = 0;
    ASSERT_TRUE(store.pop(tid));
    fan.notify_space();
  });
  ASSERT_TRUE(threads.has_value());
  EXPECT_EQ(fan.dropped(), 0U);
}
