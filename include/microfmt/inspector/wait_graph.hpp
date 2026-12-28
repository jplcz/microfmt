// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file wait_graph.hpp
 * @brief What each thread is blocked on and who holds it: wait chains, deadlocks and priority inversion, read
 * from the kernel's own thread and lock structures through traits. No allocation, no recursion, constant stack.
 *
 * A kernel already records, in its own structures, which object a blocked thread waits on, who owns a mutex and
 * a thread's (inherited) priority. `wait_graph_traits` tells this header where:
 *
 * @code
 * namespace kernel {
 * struct lock_object { task *holder; uint8_t type; const char *name; ... };   // mutex, semaphore, queue...
 * struct task { lock_object *pended_on; uint8_t prio, base_prio; char name[16]; ... };
 * }
 *
 * template <> struct microfmt::wait_graph_traits<kernel::task> {
 *   using thread_type = kernel::task;
 *   using object_type = kernel::lock_object;
 *
 *   // Required. The kernel's raw links become borrows here: wait_link is unsafe, and the block says why it holds.
 *   static reloco::optional_ref<const kernel::lock_object> blocked_on(const kernel::task &t) noexcept {
 *     RELOCO_UNSAFE("read with the scheduler locked: pended_on is null or a live object") {
 *       return microfmt::wait_link(t.pended_on);
 *     }
 *   }
 *   static reloco::optional_ref<const kernel::task> owner(const kernel::lock_object &o) noexcept {
 *     if (o.type != kernel::MUTEX) {
 *       return {};                                                              // semaphores have no owner
 *     }
 *     RELOCO_UNSAFE("read with the scheduler locked: holder is null or a live task") {
 *       return microfmt::wait_link(o.holder);
 *     }
 *   }
 *   static int32_t effective_priority(const kernel::task &t) noexcept { return t.prio; }
 *
 *   // Optional, for printing (each is detected; without them, addresses are printed).
 *   static int32_t base_priority(const kernel::task &t) noexcept { return t.base_prio; }
 *   static reloco::string_view thread_name(const kernel::task &t) noexcept;
 *   static uintptr_t thread_id(const kernel::task &t) noexcept;
 *   static microfmt::wait_object_kind object_kind(const kernel::lock_object &o) noexcept;
 *   static reloco::string_view object_name(const kernel::lock_object &o) noexcept;
 *   static uintptr_t object_id(const kernel::lock_object &o) noexcept;
 * };
 * @endcode
 *
 * Kernels that keep no such data can embed `thread_wait_hook` and `wait_object_hook`, which come with their
 * traits. A different set of traits for the same type is passed as the second template argument.
 *
 * Each thread waits on at most one object and each object has at most one owner, so following "thread → the
 * object it waits on → that object's owner" from any thread is a chain that either ends or runs into a cycle.
 * `analyze_wait_chain` follows it with Brent's cycle detection in time proportional to its length and constant
 * memory, writing nothing, and reports:
 *
 * - `running` / `waiting`: not blocked, or blocked on a chain that ends: at an owner that is not blocked (the
 *   thread holding everyone up, `blocker`), or at an object nobody owns (a semaphore, a queue: `unowned_object`).
 * - `deadlocked`: the thread is in a cycle. `first_in_cycle` is true for exactly one thread of each cycle, so a
 *   scan over all threads reports each deadlock once.
 * - `behind_deadlock`: blocked on a chain that leads into a cycle.
 * - `priority_inversion`: some owner down the chain runs at a less urgent priority than the waiting thread
 *   (priority inheritance missing or incomplete).
 *
 * @code
 * microfmt::wait_graph_summary summary;
 * for (kernel::task &t : kernel::all_tasks()) {
 *   const auto r = microfmt::analyze_wait_chain(t, options);
 *   summary.add(r);
 *   if ((r.state == microfmt::wait_state::deadlocked && r.first_in_cycle) || r.priority_inversion) {
 *     MICROFMT_LOG_ERROR("{}", microfmt::wait_chain_view(t, options));
 *     // net (prio 5) -> mutex rx_lock -> log (prio 2) -> mutex uart -> net (prio 5): deadlock
 *   }
 * }
 * @endcode
 *
 * Read while the structures cannot change: with the scheduler lock held, from a debugger with the system
 * halted, or in a panic handler with the other CPUs stopped. Every walk stops after `max_steps`, so a torn or
 * corrupted graph cannot loop forever (`chain_too_long`). The walk itself is safe: it reads only the borrows the
 * traits return, and the unsafe step, turning a kernel's raw link into a borrow (`wait_link`), is in the traits,
 * which vouch that the link is null or points at a live object (Rust's `ptr.as_ref()`).
 */

#include "../microfmt.hpp"
#include <reloco/optional_ref.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace microfmt {

enum class wait_object_kind : uint8_t { mutex, semaphore, queue, event, condition, other };

/**
 * @brief How to read the wait graph from threads of type @p Thread: specialize it for the kernel's thread type
 * (see the file comment for the members).
 */
template <typename Thread> struct wait_graph_traits;

/**
 * @brief A kernel's raw wait-graph link as a borrow: empty for null. Unsafe, as Rust's `ptr.as_ref()`: @p link is
 * null or points at an object that stays alive, and is not changed, while the graph is read.
 */
template <typename T>
RELOCO_UNSAFE("link is null or points at an object that stays alive and unchanged while the graph is read")
[[nodiscard]] constexpr reloco::optional_ref<const T> wait_link(value_ptr<const T> link RELOCO_LIFETIMEBOUND) noexcept {
  RELOCO_UNSAFE("link is null or points at an object that stays alive and unchanged while the graph is read") {
    if (!link) {
      return {};
    }
    return reloco::optional_ref<const T>(link.unsafe_deref());
  }
}

/** @brief The same for a plain pointer field. */
template <typename T>
RELOCO_UNSAFE("link is null or points at an object that stays alive and unchanged while the graph is read")
[[nodiscard]] constexpr reloco::optional_ref<const T> wait_link(T *link) noexcept {
  RELOCO_UNSAFE("link is null or points at an object that stays alive and unchanged while the graph is read") {
    return wait_link(value_ptr<const T>(link));
  }
}

// ---- Ready-made hooks, for kernels that keep no such data ---------------------------------------------------

class thread_wait_hook;

/** @brief Embed in each synchronization object, for kernels without their own owner field. */
class MICROFMT_API_CLASS wait_object_hook {
public:
  constexpr wait_object_hook() noexcept = default;
  constexpr explicit wait_object_hook(wait_object_kind object_kind,
                                      reloco::string_view object_name RELOCO_LIFETIMEBOUND = {},
                                      uintptr_t object_id = 0) noexcept
      : kind(object_kind), name(object_name), id(object_id) {}

  /** @brief The thread holding it (mutexes; empty for a free object and for kinds nobody owns). */
  [[nodiscard]] reloco::optional_ref<const thread_wait_hook> owner() const noexcept RELOCO_LIFETIMEBOUND;

  /**
   * @brief Records that @p thread holds it. Unsafe: @p thread stays alive until `clear_owner()` or another
   * `unsafe_set_owner` (the kernel's own bookkeeping, done under its lock).
   */
  RELOCO_UNSAFE("thread stays alive until the owner is cleared or replaced")
  void unsafe_set_owner(const thread_wait_hook &thread) noexcept {
    owner_ = reinterpret_cast<uintptr_t>(std::addressof(thread));
  }
  constexpr void clear_owner() noexcept { owner_ = 0; }

  wait_object_kind kind{wait_object_kind::other};
  reloco::string_view name{};
  uintptr_t id{0};

private:
  // An address, not a pointer: a link borrows nothing (Rust's *const T); only reading it back is unsafe.
  uintptr_t owner_{0};
};

/** @brief Embed in each thread, for kernels without their own blocked-on field. */
class MICROFMT_API_CLASS thread_wait_hook {
public:
  constexpr thread_wait_hook() noexcept = default;
  constexpr explicit thread_wait_hook(reloco::string_view thread_name RELOCO_LIFETIMEBOUND, int32_t priority = 0,
                                      uintptr_t thread_id = 0) noexcept
      : name(thread_name), id(thread_id), base_priority(priority), effective_priority(priority) {}

  /** @brief The object it is blocked on (empty: not blocked). */
  [[nodiscard]] reloco::optional_ref<const wait_object_hook> blocked_on() const noexcept RELOCO_LIFETIMEBOUND {
    RELOCO_UNSAFE("only unsafe_set_blocked_on links an object, which stays alive until it is cleared or replaced") {
      return wait_link(reinterpret_cast<const wait_object_hook *>(blocked_on_));
    }
  }

  /**
   * @brief Records that it blocks on @p object. Unsafe: @p object stays alive until `clear_blocked_on()` or another
   * `unsafe_set_blocked_on` (the kernel's own bookkeeping, done under its lock).
   */
  RELOCO_UNSAFE("object stays alive until the link is cleared or replaced")
  void unsafe_set_blocked_on(const wait_object_hook &object) noexcept {
    blocked_on_ = reinterpret_cast<uintptr_t>(std::addressof(object));
  }
  constexpr void clear_blocked_on() noexcept { blocked_on_ = 0; }

  reloco::string_view name{};
  uintptr_t id{0};
  int32_t base_priority{0};
  /** @brief After inheritance. */
  int32_t effective_priority{0};

private:
  // An address, not a pointer: a link borrows nothing (Rust's *const T); only reading it back is unsafe.
  uintptr_t blocked_on_{0};
};

inline reloco::optional_ref<const thread_wait_hook> wait_object_hook::owner() const noexcept {
  RELOCO_UNSAFE("only unsafe_set_owner links a thread, which stays alive until it is cleared or replaced") {
    return wait_link(reinterpret_cast<const thread_wait_hook *>(owner_));
  }
}

/** @brief Traits for the ready-made hooks. */
template <> struct wait_graph_traits<thread_wait_hook> {
  using thread_type = thread_wait_hook;
  using object_type = wait_object_hook;

  static reloco::optional_ref<const wait_object_hook>
  blocked_on(const thread_wait_hook &t RELOCO_LIFETIMEBOUND) noexcept {
    return t.blocked_on();
  }
  static reloco::optional_ref<const thread_wait_hook> owner(const wait_object_hook &o RELOCO_LIFETIMEBOUND) noexcept {
    return o.owner();
  }
  static constexpr int32_t effective_priority(const thread_wait_hook &t) noexcept { return t.effective_priority; }
  static constexpr int32_t base_priority(const thread_wait_hook &t) noexcept { return t.base_priority; }
  static constexpr reloco::string_view thread_name(const thread_wait_hook &t) noexcept { return t.name; }
  static constexpr uintptr_t thread_id(const thread_wait_hook &t) noexcept { return t.id; }
  static constexpr wait_object_kind object_kind(const wait_object_hook &o) noexcept { return o.kind; }
  static constexpr reloco::string_view object_name(const wait_object_hook &o) noexcept { return o.name; }
  static constexpr uintptr_t object_id(const wait_object_hook &o) noexcept { return o.id; }
};

// ---- Analysis -------------------------------------------------------------------------------------------------

/** @brief How `analyze_wait_chain` reads priorities, and how far it walks. */
struct MICROFMT_API_CLASS wait_analysis_options {
  /** @brief Lower numbers are more urgent (Zephyr, Linux RT, ThreadX); false: higher numbers are (FreeRTOS). */
  bool lower_value_is_more_urgent{false};
  /** @brief Most threads followed along one chain; a longer chain is reported as `chain_too_long`. */
  uint32_t max_steps{256};
};

enum class wait_state : uint8_t {
  /** @brief Not blocked. */
  running,
  /** @brief Blocked on a chain that ends. */
  waiting,
  /** @brief In a cycle of threads each waiting for the next. */
  deadlocked,
  /** @brief Blocked on a chain that leads into a cycle. */
  behind_deadlock,
  /** @brief The chain is longer than `max_steps` (or the structures are corrupted). */
  chain_too_long,
};

/** @brief The result of `analyze_wait_chain`, for threads read through @p Traits. */
template <typename Traits> struct RELOCO_POINTER wait_chain_report {
  using thread_type = typename Traits::thread_type;
  using object_type = typename Traits::object_type;

  wait_state state{wait_state::running};
  /** @brief Threads after this one along the chain, before it ends or enters the cycle. */
  uint32_t depth{0};
  /** @brief Threads in the cycle (deadlocked, behind_deadlock). */
  uint32_t cycle_length{0};
  /** @brief For one thread of each cycle (the one at the lowest address): report the deadlock from here. */
  bool first_in_cycle{false};
  /** @brief The not-blocked owner the chain ends at: the thread everyone along it waits for (waiting). */
  reloco::optional_ref<const thread_type> blocker{};
  /** @brief The object the chain ends at, when nobody owns it (waiting on a semaphore, queue, event). */
  reloco::optional_ref<const object_type> unowned_object{};
  /** @brief Some owner along the chain runs at a less urgent priority than this thread. */
  bool priority_inversion{false};
  /** @brief The first such owner. */
  reloco::optional_ref<const thread_type> inverted_owner{};
};

namespace detail::wait_graph {

template <typename Traits> using thread_t = typename Traits::thread_type;
template <typename Traits> using object_t = typename Traits::object_type;

/** @brief The next thread along the chain: the owner of what @p t waits on (null where the chain ends). */
template <typename Traits>
[[nodiscard]] reloco::optional_ref<const thread_t<Traits>>
next(reloco::optional_ref<const thread_t<Traits>> t) noexcept {
  if (!t) {
    return {};
  }
  const reloco::optional_ref<const object_t<Traits>> object = Traits::blocked_on(*t);
  if (!object) {
    return {};
  }
  return Traits::owner(*object);
}

/** @brief Whether @p a and @p b refer to the same object (compares addresses only). */
template <typename T>
[[nodiscard]] bool same(reloco::optional_ref<const T> a, reloco::optional_ref<const T> b) noexcept {
  return a.as_ptr() == b.as_ptr();
}

[[nodiscard]] constexpr bool more_urgent(int32_t a, int32_t b, const wait_analysis_options &options) noexcept {
  return options.lower_value_is_more_urgent ? a < b : a > b;
}

template <template <typename> class Op, typename Traits, typename = void> struct detected : std::false_type {};
template <template <typename> class Op, typename Traits>
struct detected<Op, Traits, std::void_t<Op<Traits>>> : std::true_type {};

template <typename Tr> using base_priority_t = decltype(Tr::base_priority(std::declval<const thread_t<Tr> &>()));
template <typename Tr> using thread_name_t = decltype(Tr::thread_name(std::declval<const thread_t<Tr> &>()));
template <typename Tr> using thread_id_t = decltype(Tr::thread_id(std::declval<const thread_t<Tr> &>()));
template <typename Tr> using object_kind_t = decltype(Tr::object_kind(std::declval<const object_t<Tr> &>()));
template <typename Tr> using object_name_t = decltype(Tr::object_name(std::declval<const object_t<Tr> &>()));
template <typename Tr> using object_id_t = decltype(Tr::object_id(std::declval<const object_t<Tr> &>()));

/** @brief An object's address, for printing objects that have neither name nor id. */
template <typename T> [[nodiscard]] uintptr_t address_of(const T &object) noexcept {
  return reinterpret_cast<uintptr_t>(std::addressof(object));
}

/** @brief A name if there is one, else the id, else the address. */
inline void write_label(const sink &out, reloco::string_view name, bool has_id, uintptr_t id,
                        uintptr_t address) noexcept {
  if (!name.empty()) {
    out.write(name);
  } else {
    microfmt::format_to(out, "{:#x}", has_id ? id : address);
  }
}

inline void write_kind(const sink &out, wait_object_kind kind) noexcept {
  switch (kind) {
  case wait_object_kind::mutex:
    out.write("mutex");
    return;
  case wait_object_kind::semaphore:
    out.write("semaphore");
    return;
  case wait_object_kind::queue:
    out.write("queue");
    return;
  case wait_object_kind::event:
    out.write("event");
    return;
  case wait_object_kind::condition:
    out.write("condition");
    return;
  case wait_object_kind::other:
    break;
  }
  out.write("object");
}

/** @brief `name (prio 5)`, or `name (prio 5, base 2)` when boosted. */
template <typename Traits> void write_thread(const sink &out, const thread_t<Traits> &t) noexcept {
  reloco::string_view name{};
  if constexpr (detected<thread_name_t, Traits>::value) {
    name = Traits::thread_name(t);
  }
  uintptr_t id = 0;
  if constexpr (detected<thread_id_t, Traits>::value) {
    id = Traits::thread_id(t);
  }
  write_label(out, name, detected<thread_id_t, Traits>::value, id, address_of(t));
  const int32_t effective = Traits::effective_priority(t);
  int32_t base = effective;
  if constexpr (detected<base_priority_t, Traits>::value) {
    base = Traits::base_priority(t);
  }
  if (base != effective) {
    microfmt::format_to(out, " (prio {}, base {})", effective, base);
  } else {
    microfmt::format_to(out, " (prio {})", effective);
  }
}

/** @brief `mutex rx_lock`, or `object 0x1234` without a kind or a name. */
template <typename Traits> void write_object(const sink &out, const object_t<Traits> &o) noexcept {
  wait_object_kind kind = wait_object_kind::other;
  if constexpr (detected<object_kind_t, Traits>::value) {
    kind = Traits::object_kind(o);
  }
  write_kind(out, kind);
  out.write(" ");
  reloco::string_view name{};
  if constexpr (detected<object_name_t, Traits>::value) {
    name = Traits::object_name(o);
  }
  uintptr_t id = 0;
  if constexpr (detected<object_id_t, Traits>::value) {
    id = Traits::object_id(o);
  }
  write_label(out, name, detected<object_id_t, Traits>::value, id, address_of(o));
}

} // namespace detail::wait_graph

/** @brief Follows @p thread's wait chain through @p Traits (see the file comment). */
template <typename Thread, typename Traits = wait_graph_traits<Thread>>
[[nodiscard]] wait_chain_report<Traits> analyze_wait_chain(const Thread &thread RELOCO_LIFETIMEBOUND,
                                                           const wait_analysis_options &options = {}) noexcept {
  static_assert(std::is_same_v<Thread, typename Traits::thread_type>, "Traits::thread_type must be Thread");
  using detail::wait_graph::more_urgent;
  using detail::wait_graph::next;
  wait_chain_report<Traits> report;
  if (!Traits::blocked_on(thread)) {
    return report;
  }
  using thread_ptr = reloco::optional_ref<const Thread>;
  const thread_ptr start = thread;
  const int32_t urgency = Traits::effective_priority(thread);
  // The report is passed in, not captured: it is written between the calls too.
  const auto check_priority = [urgency, &options](auto &into, thread_ptr owner) noexcept {
    if (!into.priority_inversion && more_urgent(urgency, Traits::effective_priority(*owner), options)) {
      into.priority_inversion = true;
      into.inverted_owner = owner;
    }
  };

  // Brent: the hare runs ahead; the tortoise jumps to it at each power of two. They meet only in a cycle.
  uint32_t power = 1;
  uint32_t lambda = 1;
  uint32_t steps = 0;
  thread_ptr tortoise = start;
  thread_ptr hare = next<Traits>(start);
  while (hare && !detail::wait_graph::same(hare, tortoise)) {
    if (++steps > options.max_steps) {
      report.state = wait_state::chain_too_long;
      return report;
    }
    if (power == lambda) {
      tortoise = hare;
      power *= 2;
      lambda = 0;
    }
    hare = next<Traits>(hare);
    ++lambda;
  }

  if (!hare) {
    // The chain ends (within max_steps): find its last thread, checking priorities on the way.
    report.state = wait_state::waiting;
    thread_ptr last = start;
    for (thread_ptr t = next<Traits>(start); t; t = next<Traits>(t)) {
      ++report.depth;
      check_priority(report, t);
      last = t;
    }
    const reloco::optional_ref<const typename Traits::object_type> object = Traits::blocked_on(*last);
    if (object) {
      report.unowned_object = object; // the chain ends at an object nobody owns
    } else {
      report.blocker = last; // the chain ends at an owner that is not blocked
    }
    return report;
  }

  // A cycle of `lambda` threads. Its first thread is `mu` steps from the start: move a pointer `lambda` ahead,
  // then advance both until they meet.
  report.cycle_length = lambda;
  thread_ptr ahead = start;
  for (uint32_t i = 0; i < lambda; ++i) {
    ahead = next<Traits>(ahead);
  }
  thread_ptr behind = start;
  uint32_t mu = 0;
  while (!detail::wait_graph::same(behind, ahead)) {
    behind = next<Traits>(behind);
    ahead = next<Traits>(ahead);
    ++mu;
  }
  report.depth = mu;
  report.state = mu == 0 ? wait_state::deadlocked : wait_state::behind_deadlock;

  bool lowest = true;
  thread_ptr t = start;
  for (uint32_t i = 0; i < mu + lambda; ++i) {
    t = next<Traits>(t);
    check_priority(report, t);
    if (mu == 0 && i + 1 < lambda && std::less<const Thread *>()(t.as_ptr(), start.as_ptr())) {
      lowest = false;
    }
  }
  report.first_in_cycle = mu == 0 && lowest;
  return report;
}

/** @brief Counts over a scan of all threads (`add` each thread's report). */
struct MICROFMT_API_CLASS wait_graph_summary {
  uint32_t threads{0};
  uint32_t blocked{0};
  /** @brief Distinct cycles. */
  uint32_t deadlocks{0};
  /** @brief Threads in a cycle or behind one. */
  uint32_t deadlocked_threads{0};
  uint32_t priority_inversions{0};
  uint32_t too_long{0};

  template <typename Traits> constexpr void add(const wait_chain_report<Traits> &r) noexcept {
    ++threads;
    blocked += r.state != wait_state::running ? 1U : 0U;
    deadlocks += r.first_in_cycle ? 1U : 0U;
    deadlocked_threads += (r.state == wait_state::deadlocked || r.state == wait_state::behind_deadlock) ? 1U : 0U;
    priority_inversions += r.priority_inversion ? 1U : 0U;
    too_long += r.state == wait_state::chain_too_long ? 1U : 0U;
  }
};

/** @brief Formats a thread's wait chain (see `formatter<wait_chain_view>`). */
template <typename Thread, typename Traits = wait_graph_traits<Thread>> struct RELOCO_POINTER wait_chain_view {
  constexpr explicit wait_chain_view(const Thread &thread_ref RELOCO_LIFETIMEBOUND,
                                     const wait_analysis_options &analysis = {}) noexcept
      : thread(thread_ref), options(analysis) {}

  const Thread &thread;
  wait_analysis_options options;
};

template <typename Thread> wait_chain_view(const Thread &) -> wait_chain_view<Thread>;
template <typename Thread> wait_chain_view(const Thread &, const wait_analysis_options &) -> wait_chain_view<Thread>;

template <> struct formatter<wait_object_kind> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(wait_object_kind kind, const sink &out) const noexcept { detail::wait_graph::write_kind(out, kind); }
};

/**
 * @brief Formats the chain: `net (prio 5) -> mutex rx_lock -> log (prio 2)`, then how it ends: `: running`
 * (the last thread holds everyone up), `-> semaphore s: no owner`, `: deadlock` (back at the cycle's first
 * thread, printed again), `: ...` (too long), then `, priority inversion` when there is one.
 */
template <typename Thread, typename Traits> struct formatter<wait_chain_view<Thread, Traits>> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const wait_chain_view<Thread, Traits> &v, const sink &out) const noexcept {
    using detail::wait_graph::write_object;
    using detail::wait_graph::write_thread;
    const wait_chain_report<Traits> r = analyze_wait_chain<Thread, Traits>(v.thread, v.options);
    // Threads to print after the first: up to the end, or around the cycle back to its first thread.
    uint32_t count = r.depth;
    if (r.state == wait_state::deadlocked || r.state == wait_state::behind_deadlock) {
      count = r.depth + r.cycle_length;
    } else if (r.state == wait_state::chain_too_long) {
      count = v.options.max_steps < 8U ? v.options.max_steps : 8U;
    }
    reloco::optional_ref<const Thread> t = v.thread;
    write_thread<Traits>(out, *t);
    for (uint32_t i = 0; i < count; ++i) {
      const reloco::optional_ref<const typename Traits::object_type> object = Traits::blocked_on(*t);
      const reloco::optional_ref<const Thread> owner = detail::wait_graph::next<Traits>(t);
      if (!object || !owner) {
        break;
      }
      out.write(" -> ");
      write_object<Traits>(out, *object);
      out.write(" -> ");
      write_thread<Traits>(out, *owner);
      t = owner;
    }
    switch (r.state) {
    case wait_state::running:
      out.write(": running");
      break;
    case wait_state::waiting:
      if (r.unowned_object) {
        out.write(" -> ");
        write_object<Traits>(out, *r.unowned_object);
        out.write(": no owner");
      } else {
        out.write(": running");
      }
      break;
    case wait_state::deadlocked:
    case wait_state::behind_deadlock:
      out.write(": deadlock");
      break;
    case wait_state::chain_too_long:
      out.write(": ...");
      break;
    }
    if (r.priority_inversion) {
      out.write(", priority inversion");
    }
  }
};

} // namespace microfmt
