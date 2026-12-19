// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/inspector/wait_graph.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace {

using microfmt::thread_wait_hook;
using microfmt::wait_object_hook;
using microfmt::wait_object_kind;
using microfmt::wait_state;

// A kernel's own objects, with the hooks embedded.
struct task {
  int stack_marker{0};
  thread_wait_hook wait;
};
struct mutex {
  wait_object_hook hook;
};

// The kernel's bookkeeping: `t` holds `m`; `t` waits on `m`.
// Every task and mutex of a test outlives the links made to it.
void hold(task &t, mutex &m) {
  RELOCO_UNSAFE("the test's tasks and mutexes outlive every link") { m.hook.unsafe_set_owner(t.wait); }
}
void wait_on(task &t, mutex &m) {
  RELOCO_UNSAFE("the test's tasks and mutexes outlive every link") { t.wait.unsafe_set_blocked_on(m.hook); }
}
void wait_on(task &t, wait_object_hook &object) {
  RELOCO_UNSAFE("the test's tasks and objects outlive every link") { t.wait.unsafe_set_blocked_on(object); }
}

template <typename Thread> std::string chain(const Thread &t, const microfmt::wait_analysis_options &options = {}) {
  microfmt::buffer_sink<1024> out;
  microfmt::format_to(out.as_sink(), "{}", microfmt::wait_chain_view(t, options));
  return std::string(out.view().to_std());
}

// A kernel's existing structures, read through traits: nothing added to them.
namespace kernel {
enum : uint8_t { MUTEX, SEMAPHORE };
struct task;
// Links are addresses, as a kernel's own structures often keep them (and as Rust's *const T carries no lifetime).
struct lock_object {
  std::uintptr_t holder{0};
  uint8_t type{MUTEX};
  reloco::string_view name{};
};
struct task {
  std::uintptr_t pended_on{0};
  uint8_t prio{0};
  uint8_t base_prio{0};
  reloco::string_view name{};
};
template <typename T> std::uintptr_t addr(const T &object) { return reinterpret_cast<std::uintptr_t>(&object); }
} // namespace kernel

} // namespace

template <> struct microfmt::wait_graph_traits<kernel::task> {
  using thread_type = kernel::task;
  using object_type = kernel::lock_object;
  static reloco::optional_ref<const kernel::lock_object> blocked_on(const kernel::task &t) noexcept {
    RELOCO_UNSAFE("the test's kernel objects outlive every analysis") {
      return microfmt::wait_link(reinterpret_cast<const kernel::lock_object *>(t.pended_on));
    }
  }
  static reloco::optional_ref<const kernel::task> owner(const kernel::lock_object &o) noexcept {
    if (o.type != kernel::MUTEX) {
      return {}; // a semaphore's holder is not an owner
    }
    RELOCO_UNSAFE("the test's kernel objects outlive every analysis") {
      return microfmt::wait_link(reinterpret_cast<const kernel::task *>(o.holder));
    }
  }
  static int32_t effective_priority(const kernel::task &t) noexcept { return t.prio; }
  static int32_t base_priority(const kernel::task &t) noexcept { return t.base_prio; }
  static reloco::string_view thread_name(const kernel::task &t) noexcept { return t.name; }
  static microfmt::wait_object_kind object_kind(const kernel::lock_object &o) noexcept {
    return o.type == kernel::MUTEX ? microfmt::wait_object_kind::mutex : microfmt::wait_object_kind::semaphore;
  }
  static reloco::string_view object_name(const kernel::lock_object &o) noexcept { return o.name; }
};

namespace {
// Only the required members: printing falls back to addresses.
struct bare_traits {
  using thread_type = kernel::task;
  using object_type = kernel::lock_object;
  static reloco::optional_ref<const kernel::lock_object> blocked_on(const kernel::task &t) noexcept {
    RELOCO_UNSAFE("the test's kernel objects outlive every analysis") {
      return microfmt::wait_link(reinterpret_cast<const kernel::lock_object *>(t.pended_on));
    }
  }
  static reloco::optional_ref<const kernel::task> owner(const kernel::lock_object &o) noexcept {
    RELOCO_UNSAFE("the test's kernel objects outlive every analysis") {
      return microfmt::wait_link(reinterpret_cast<const kernel::task *>(o.holder));
    }
  }
  static int32_t effective_priority(const kernel::task &t) noexcept { return t.prio; }
};
} // namespace

TEST(WaitGraphTest, KernelStructuresThroughTraits) {
  kernel::task net{0, 9, 9, "net"};
  kernel::task log{0, 2, 2, "log"};
  kernel::task uart{0, 9, 1, "uart"};
  kernel::lock_object rx{kernel::addr(log), kernel::MUTEX, "rx_lock"};
  kernel::lock_object tx{kernel::addr(uart), kernel::MUTEX, "tx_lock"};
  kernel::lock_object sem{kernel::addr(uart), kernel::SEMAPHORE, "rx_ready"};

  net.pended_on = kernel::addr(rx);
  log.pended_on = kernel::addr(tx);
  auto r = microfmt::analyze_wait_chain(net);
  EXPECT_EQ(r.state, wait_state::waiting);
  EXPECT_EQ(r.blocker.as_ptr(), &uart);
  EXPECT_TRUE(r.priority_inversion); // log runs at 2 while net (9) waits on it; uart was boosted
  EXPECT_EQ(r.inverted_owner.as_ptr(), &log);
  EXPECT_EQ(chain(net), "net (prio 9) -> mutex rx_lock -> log (prio 2) -> mutex tx_lock -> uart (prio 9, base 1): "
                        "running, priority inversion");

  uart.pended_on = kernel::addr(sem); // the traits say a semaphore has no owner, whatever `holder` holds
  EXPECT_EQ(chain(log), "log (prio 2) -> mutex tx_lock -> uart (prio 9, base 1) -> semaphore rx_ready: no owner");

  uart.pended_on = kernel::addr(rx); // net -> log -> uart -> log: log and uart deadlocked, net behind them
  r = microfmt::analyze_wait_chain(net);
  EXPECT_EQ(r.state, wait_state::behind_deadlock);
  EXPECT_EQ(r.cycle_length, 2U);
  EXPECT_EQ(microfmt::analyze_wait_chain(uart).state, wait_state::deadlocked);

  // Other traits for the same type, without the optional members.
  uart.pended_on = 0;
  const auto bare = microfmt::analyze_wait_chain<kernel::task, bare_traits>(net);
  EXPECT_EQ(bare.blocker.as_ptr(), &uart);
  microfmt::buffer_sink<1024> out;
  microfmt::format_to(out.as_sink(), "{}", microfmt::wait_chain_view<kernel::task, bare_traits>(net));
  const std::string text(out.view().to_std());
  EXPECT_EQ(text.substr(0, 2), "0x"); // no names: addresses
  EXPECT_NE(text.find(" (prio 9) -> object 0x"), std::string::npos);
  const std::string tail = ": running, priority inversion";
  ASSERT_GE(text.size(), tail.size());
  EXPECT_EQ(text.substr(text.size() - tail.size()), tail);
}

TEST(WaitGraphTest, ChainsEndAtARunningOwnerOrAnUnownedObject) {
  task net{0, thread_wait_hook{"net", 5}};
  task log{0, thread_wait_hook{"log", 5}};
  task idle{0, thread_wait_hook{"idle", 5}};
  mutex rx{wait_object_hook{wait_object_kind::mutex, "rx_lock"}};
  wait_object_hook sem{wait_object_kind::semaphore, "", 0x2000};

  EXPECT_EQ(microfmt::analyze_wait_chain(idle.wait).state, wait_state::running);
  EXPECT_EQ(chain(idle.wait), "idle (prio 5): running");

  hold(log, rx);
  wait_on(net, rx);
  auto r = microfmt::analyze_wait_chain(net.wait);
  EXPECT_EQ(r.state, wait_state::waiting);
  EXPECT_EQ(r.depth, 1U);
  EXPECT_EQ(r.blocker.as_ptr(), &log.wait);
  EXPECT_FALSE(r.unowned_object);
  EXPECT_FALSE(r.priority_inversion);
  EXPECT_EQ(chain(net.wait), "net (prio 5) -> mutex rx_lock -> log (prio 5): running");

  // log now waits on a semaphore: the chain ends there, with nobody to blame.
  wait_on(log, sem);
  r = microfmt::analyze_wait_chain(net.wait);
  EXPECT_EQ(r.depth, 1U);
  EXPECT_FALSE(r.blocker);
  EXPECT_EQ(r.unowned_object.as_ptr(), &sem);
  EXPECT_EQ(chain(net.wait), "net (prio 5) -> mutex rx_lock -> log (prio 5) -> semaphore 0x2000: no owner");

  wait_on(idle, sem);
  EXPECT_EQ(chain(idle.wait), "idle (prio 5) -> semaphore 0x2000: no owner");
}

TEST(WaitGraphTest, DeadlocksAreFoundAndReportedOncePerCycle) {
  reloco::array<task, 5> t{};
  reloco::array<mutex, 5> m{};
  const reloco::array<reloco::string_view, 5> names{"a", "b", "c", "d", "e"};
  for (std::size_t i = 0; i < t.size(); ++i) {
    t[i].wait = thread_wait_hook{names[i], 3};
    m[i].hook = wait_object_hook{wait_object_kind::mutex, names[i]};
    hold(t[i], m[i]);
  }
  // a -> b -> c -> a, and d -> e -> b (behind the cycle).
  wait_on(t[0], m[1]);
  wait_on(t[1], m[2]);
  wait_on(t[2], m[0]);
  wait_on(t[3], m[4]);
  wait_on(t[4], m[1]);

  microfmt::wait_graph_summary summary;
  uint32_t reported = 0;
  for (const task &k : t) {
    const auto r = microfmt::analyze_wait_chain(k.wait);
    summary.add(r);
    reported += r.first_in_cycle ? 1U : 0U;
  }
  EXPECT_EQ(reported, 1U);
  EXPECT_EQ(summary.deadlocks, 1U);
  EXPECT_EQ(summary.deadlocked_threads, 5U);
  EXPECT_EQ(summary.blocked, 5U);

  const auto in = microfmt::analyze_wait_chain(t[1].wait);
  EXPECT_EQ(in.state, wait_state::deadlocked);
  EXPECT_EQ(in.cycle_length, 3U);
  EXPECT_EQ(in.depth, 0U);
  const auto behind = microfmt::analyze_wait_chain(t[3].wait);
  EXPECT_EQ(behind.state, wait_state::behind_deadlock);
  EXPECT_EQ(behind.depth, 2U); // d -> e -> b, where the cycle starts
  EXPECT_EQ(behind.cycle_length, 3U);

  EXPECT_EQ(chain(t[0].wait), "a (prio 3) -> mutex b -> b (prio 3) -> mutex c -> c (prio 3) -> mutex a -> a (prio 3): "
                              "deadlock");
  EXPECT_EQ(chain(t[3].wait), "d (prio 3) -> mutex e -> e (prio 3) -> mutex b -> b (prio 3) -> mutex c -> c (prio 3) "
                              "-> mutex a -> a (prio 3) -> mutex b -> b (prio 3): deadlock");

  // A thread waiting on a mutex it holds itself: a cycle of one.
  task self{0, thread_wait_hook{"self", 1}};
  mutex own{};
  hold(self, own);
  wait_on(self, own);
  const auto one = microfmt::analyze_wait_chain(self.wait);
  EXPECT_EQ(one.state, wait_state::deadlocked);
  EXPECT_EQ(one.cycle_length, 1U);
  EXPECT_TRUE(one.first_in_cycle);
  EXPECT_EQ(chain(self.wait), "self (prio 1) -> object 0x0 -> self (prio 1): deadlock");
}

TEST(WaitGraphTest, PriorityInversion) {
  task high{0, thread_wait_hook{"high", 9}};
  task mid{0, thread_wait_hook{"mid", 5}};
  task low{0, thread_wait_hook{"low", 1}};
  mutex a{wait_object_hook{wait_object_kind::mutex, "a"}};
  mutex b{wait_object_hook{wait_object_kind::mutex, "b"}};
  hold(mid, a);
  hold(low, b);
  wait_on(high, a);
  wait_on(mid, b);

  auto r = microfmt::analyze_wait_chain(high.wait);
  EXPECT_TRUE(r.priority_inversion);
  EXPECT_EQ(r.inverted_owner.as_ptr(), &mid.wait);
  EXPECT_EQ(r.blocker.as_ptr(), &low.wait);
  EXPECT_EQ(r.depth, 2U);
  EXPECT_EQ(chain(high.wait), "high (prio 9) -> mutex a -> mid (prio 5) -> mutex b -> low (prio 1): running, "
                              "priority inversion");

  // Inheritance boosts both owners: no inversion.
  mid.wait.effective_priority = 9;
  low.wait.effective_priority = 9;
  r = microfmt::analyze_wait_chain(high.wait);
  EXPECT_FALSE(r.priority_inversion);
  EXPECT_EQ(chain(high.wait), "high (prio 9) -> mutex a -> mid (prio 9, base 5) -> mutex b -> low (prio 9, base 1): "
                              "running");

  // Only `low` boosted, under the other convention (lower is more urgent): `mid` is inverted again.
  microfmt::wait_analysis_options zephyr;
  zephyr.lower_value_is_more_urgent = true;
  high.wait.effective_priority = 1;
  mid.wait.effective_priority = 5;
  low.wait.effective_priority = 1;
  r = microfmt::analyze_wait_chain(high.wait, zephyr);
  EXPECT_TRUE(r.priority_inversion);
  EXPECT_EQ(r.inverted_owner.as_ptr(), &mid.wait);
  EXPECT_FALSE(microfmt::analyze_wait_chain(high.wait).priority_inversion); // 1 is the least urgent by default
}

TEST(WaitGraphTest, LongChainsAreBounded) {
  constexpr std::size_t n = 40;
  reloco::array<task, n> t{};
  reloco::array<mutex, n> m{};
  for (std::size_t i = 0; i < n; ++i) {
    t[i].wait.id = 0x100 + i;
    hold(t[i], m[i]);
    if (i + 1 < n) {
      wait_on(t[i], m[i + 1]);
    }
  }
  EXPECT_EQ(microfmt::analyze_wait_chain(t[0].wait).depth, n - 1);

  microfmt::wait_analysis_options shallow;
  shallow.max_steps = 10;
  microfmt::wait_graph_summary summary;
  summary.add(microfmt::analyze_wait_chain(t[0].wait, shallow));
  EXPECT_EQ(summary.too_long, 1U);
  EXPECT_EQ(chain(t[0].wait, shallow).substr(0, 30), "0x100 (prio 0) -> object 0x0 -");
  EXPECT_EQ(chain(t[0].wait, shallow).substr(chain(t[0].wait, shallow).size() - 5), ": ...");

  // A long cycle is still found exactly.
  wait_on(t[n - 1], m[0]);
  const auto r = microfmt::analyze_wait_chain(t[17].wait);
  EXPECT_EQ(r.state, wait_state::deadlocked);
  EXPECT_EQ(r.cycle_length, n);
  uint32_t first = 0;
  for (const task &k : t) {
    first += microfmt::analyze_wait_chain(k.wait).first_in_cycle ? 1U : 0U;
  }
  EXPECT_EQ(first, 1U);
}
