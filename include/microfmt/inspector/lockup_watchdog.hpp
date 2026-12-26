// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file lockup_watchdog.hpp
 * @brief Soft- and hard-lockup detection for a kernel: per-CPU progress stamps and a checker that says which CPU
 * stopped making progress, for how long, on which thread and where.
 *
 * Each CPU owns one `cpu_watchdog_state` and stamps it from three places, with a tick count of the kernel's
 * choosing (jiffies, a 32-bit timer; stamps wrap, so any 32-bit counter will do):
 *
 * - `on_tick(now, pc)` from the timer interrupt: interrupts are on. `pc` is the interrupted program counter, a
 *   cheap sample of where the CPU is.
 * - `on_switch(now, thread)` on each context switch (or from a per-CPU watchdog thread): the scheduler runs.
 * - `touch(now)` around work that is long by design (flash erase, a long copy with interrupts off), which would
 *   otherwise look like a lockup.
 *
 * A checker then compares the stamps with `now`:
 *
 * - **Soft lockup**: ticks arrive but nothing was scheduled for `soft_threshold` ticks. A thread is hogging the
 *   CPU (spinning on a lock, an endless loop with preemption off).
 * - **Hard lockup**: no tick for `hard_threshold` ticks. Interrupts are off on that CPU, or it is wedged.
 *
 * The check runs from another CPU's timer tick (`check_lockups` over all CPUs), or on the stuck CPU itself from
 * an interrupt that still fires: an NMI, a hardware watchdog's early-warning interrupt (`check_cpu_lockup`). In
 * the latter, the interrupt's own frame gives a full backtrace of the stuck code through the unwinders. From
 * another CPU, the report carries the thread and the last sampled PC.
 *
 * @code
 * reloco::array<microfmt::cpu_watchdog_state, MAX_CPUS> watchdog;   // alignas a cache line each, on SMP
 *
 * void timer_isr(frame &f)  { watchdog[cpu()].on_tick(jiffies, f.pc); }
 * void context_switch(task *next) { watchdog[cpu()].on_switch(jiffies, reinterpret_cast<uintptr_t>(next)); }
 * void cpu_online()  { watchdog[cpu()].arm(jiffies); }
 * void cpu_offline() { watchdog[cpu()].disarm(); }                   // and around tickless idle
 *
 * // From CPU 0's tick, every second or so:
 * microfmt::lockup_check_options options{5 * HZ, 2 * HZ};
 * reloco::array<microfmt::lockup_report, MAX_CPUS> found{};
 * const size_t n = microfmt::check_lockups(watchdog.as_span(), jiffies, options, found.as_span());
 * for (size_t i = 0; i < n; ++i) {
 *   MICROFMT_LOG_ERROR("{}", found[i]);  // CPU 1: soft lockup for 5200 ticks, thread 0xc0de1000, pc 0x80012a4
 * }
 * @endcode
 *
 * Everything is lock-free and allocation-free, uses only 32-bit and pointer-sized atomics (so it works on
 * Cortex-M and 32-bit RISC-V), and is safe to call from interrupt and NMI context. Each lockup is reported once
 * (`report_once`), until the CPU makes progress again.
 */

#include "../microfmt.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace microfmt {

/** @brief What `check_cpu_lockup` found. */
enum class lockup_kind : uint8_t {
  none,
  /** @brief Ticks arrive but nothing was scheduled for too long. */
  soft,
  /** @brief No tick for too long: interrupts are off, or the CPU is wedged. */
  hard,
};

/**
 * @brief One CPU's progress stamps. Each CPU writes only its own; any CPU or interrupt may read them. Shared, so
 * every operation is `const` (Rust: `&self` over atomics). Not copyable. On SMP, give each one its own cache line (it
 * is written on every tick and context switch).
 */
class MICROFMT_API_CLASS cpu_watchdog_state {
public:
  static constexpr uint32_t armed_flag = 1U;
  static constexpr uint32_t soft_reported_flag = 2U;
  static constexpr uint32_t hard_reported_flag = 4U;

  cpu_watchdog_state() noexcept = default;
  cpu_watchdog_state(const cpu_watchdog_state &) = delete;
  cpu_watchdog_state &operator=(const cpu_watchdog_state &) = delete;

  /** @brief Starts watching this CPU, as if it had just made progress (CPU online, leaving tickless idle). */
  void arm(uint32_t now) const noexcept {
    tick_stamp_.store(now, std::memory_order_relaxed);
    sched_stamp_.store(now, std::memory_order_relaxed);
    flags_.store(armed_flag, std::memory_order_release);
  }
  /** @brief Stops watching this CPU (CPU offline, entering tickless idle, a debugger halt). */
  void disarm() const noexcept { flags_.store(0, std::memory_order_release); }

  /** @brief From the timer interrupt: interrupts are on. @p pc is the interrupted program counter (0: unknown). */
  void on_tick(uint32_t now, uintptr_t pc = 0) const noexcept {
    tick_stamp_.store(now, std::memory_order_relaxed);
    sample_pc_.store(pc, std::memory_order_relaxed);
    clear(hard_reported_flag);
  }
  /** @brief On a context switch to @p thread (any handle: a pointer, an id): the scheduler runs. */
  void on_switch(uint32_t now, uintptr_t thread) const noexcept {
    sched_stamp_.store(now, std::memory_order_relaxed);
    thread_.store(thread, std::memory_order_relaxed);
    clear(soft_reported_flag);
  }
  /** @brief Around work that is long by design: counts as both kinds of progress. */
  void touch(uint32_t now) const noexcept {
    tick_stamp_.store(now, std::memory_order_relaxed);
    sched_stamp_.store(now, std::memory_order_relaxed);
    clear(soft_reported_flag | hard_reported_flag);
  }

  [[nodiscard]] bool armed() const noexcept { return (flags_.load(std::memory_order_acquire) & armed_flag) != 0; }
  [[nodiscard]] uint32_t tick_stamp() const noexcept { return tick_stamp_.load(std::memory_order_relaxed); }
  [[nodiscard]] uint32_t sched_stamp() const noexcept { return sched_stamp_.load(std::memory_order_relaxed); }
  [[nodiscard]] uintptr_t thread() const noexcept { return thread_.load(std::memory_order_relaxed); }
  [[nodiscard]] uintptr_t sample_pc() const noexcept { return sample_pc_.load(std::memory_order_relaxed); }

  /** @brief Marks @p flag reported; true if it was not already (and the CPU is still armed). */
  [[nodiscard]] bool latch(uint32_t flag) const noexcept {
    uint32_t seen = flags_.load(std::memory_order_relaxed);
    while ((seen & armed_flag) != 0 && (seen & flag) == 0) {
      if (flags_.compare_exchange_weak(seen, seen | flag, std::memory_order_relaxed)) {
        return true;
      }
    }
    return false;
  }

private:
  void clear(uint32_t flags) const noexcept {
    // A plain load first: the common case (nothing reported) costs no read-modify-write on every tick.
    if ((flags_.load(std::memory_order_relaxed) & flags) != 0) {
      flags_.fetch_and(~flags, std::memory_order_relaxed);
    }
  }

  mutable std::atomic<uint32_t> tick_stamp_{0};
  mutable std::atomic<uint32_t> sched_stamp_{0};
  mutable std::atomic<uint32_t> flags_{0};
  mutable std::atomic<uintptr_t> thread_{0};
  mutable std::atomic<uintptr_t> sample_pc_{0};
};

/** @brief Thresholds for `check_cpu_lockup`, in the stamps' ticks (0 turns that check off; keep both below 2^31). */
struct MICROFMT_API_CLASS lockup_check_options {
  uint32_t soft_threshold{0};
  uint32_t hard_threshold{0};
  /** @brief Report each lockup once, until the CPU makes progress again (the checker then writes the state). */
  bool report_once{true};
};

/** @brief One CPU found locked up. */
struct MICROFMT_API_CLASS lockup_report {
  uint32_t cpu{0};
  lockup_kind kind{lockup_kind::none};
  /** @brief Ticks since the last progress of the kind that stopped. */
  uint32_t stalled{0};
  /** @brief The thread last switched to on that CPU. */
  uintptr_t thread{0};
  /** @brief The program counter sampled at that CPU's last tick (0: unknown). */
  uintptr_t pc{0};
};

namespace detail {

/** @brief Ticks from @p stamp to @p now, wrap-safe; a stamp written after `now` was read counts as 0. */
[[nodiscard]] constexpr uint32_t ticks_since(uint32_t stamp, uint32_t now) noexcept {
  const uint32_t elapsed = now - stamp;
  return elapsed > 0x7FFFFFFFU ? 0U : elapsed;
}

} // namespace detail

/**
 * @brief Checks one CPU's stamps against @p options at @p now. A hard lockup wins over a soft one (a CPU without
 * interrupts schedules nothing either). With `report_once`, a lockup already reported returns `none` until the
 * CPU makes progress again. A disarmed CPU is never locked up.
 */
[[nodiscard]] inline lockup_report check_cpu_lockup(const cpu_watchdog_state &state, uint32_t cpu, uint32_t now,
                                                    const lockup_check_options &options) noexcept {
  lockup_report report;
  report.cpu = cpu;
  if (!state.armed()) {
    return report;
  }
  const uint32_t since_tick = detail::ticks_since(state.tick_stamp(), now);
  const uint32_t since_switch = detail::ticks_since(state.sched_stamp(), now);
  uint32_t flag = 0;
  if (options.hard_threshold != 0 && since_tick >= options.hard_threshold) {
    report.kind = lockup_kind::hard;
    report.stalled = since_tick;
    flag = cpu_watchdog_state::hard_reported_flag;
  } else if (options.soft_threshold != 0 && since_switch >= options.soft_threshold) {
    report.kind = lockup_kind::soft;
    report.stalled = since_switch;
    flag = cpu_watchdog_state::soft_reported_flag;
  } else {
    return report;
  }
  if (options.report_once && !state.latch(flag)) {
    return lockup_report{cpu};
  }
  report.thread = state.thread();
  report.pc = state.sample_pc();
  return report;
}

/**
 * @brief Checks every CPU in @p cpus (index = CPU number) and writes those locked up to @p out, in CPU order.
 * @return How many were written; more locked-up CPUs than @p out holds are left for the next check (with
 * `report_once`, they are not marked reported).
 */
[[nodiscard]] inline size_t check_lockups(span<const cpu_watchdog_state> cpus, uint32_t now,
                                          const lockup_check_options &options, span<lockup_report> out) noexcept {
  size_t found = 0;
  for (size_t i = 0; i < cpus.size() && found < out.size(); ++i) {
    const lockup_report r = check_cpu_lockup(cpus[i], static_cast<uint32_t>(i), now, options);
    if (r.kind != lockup_kind::none) {
      out[found++] = r;
    }
  }
  return found;
}

/** @brief Formats a `lockup_kind`: `none`, `soft lockup`, `hard lockup`. */
template <> struct formatter<lockup_kind> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(lockup_kind kind, const sink &out) const noexcept {
    switch (kind) {
    case lockup_kind::soft:
      out.write("soft lockup");
      return;
    case lockup_kind::hard:
      out.write("hard lockup");
      return;
    case lockup_kind::none:
      break;
    }
    out.write("none");
  }
};

/**
 * @brief Formats a `lockup_report`: `CPU 1: soft lockup for 5200 ticks, thread 0xc0de1000, pc 0x80012a4`
 * (thread and pc only when known), or `CPU 1: ok`.
 */
template <> struct formatter<lockup_report> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const lockup_report &r, const sink &out) const noexcept {
    if (r.kind == lockup_kind::none) {
      microfmt::format_to(out, "CPU {}: ok", r.cpu);
      return;
    }
    microfmt::format_to(out, "CPU {}: {} for {} ticks", r.cpu, r.kind, r.stalled);
    if (r.thread != 0) {
      microfmt::format_to(out, ", thread {:#x}", r.thread);
    }
    if (r.pc != 0) {
      microfmt::format_to(out, ", pc {:#x}", r.pc);
    }
  }
};

} // namespace microfmt
