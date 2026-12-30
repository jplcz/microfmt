// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file panic_report.hpp
 * @brief All that is known when a kernel or a firmware dies, by one call: registers, backtrace with source lines, stack
 * usage, who waits for whom, and the last log lines. Nothing is allocated, and every buffer is the caller's.
 *
 * @code
 * namespace panic = microfmt::panic;
 * static panic::progress s_panic;                              // one for the system
 *
 * [[noreturn]] void on_panic(...) {                            // also from the fault handler
 *   panic::print_report(uart, s_panic, {.reason = "page fault", .cpu = 1, .task = "net"},
 *                       panic::registers<microfmt::aarch64_abi_traits>(regs),
 *                       panic::backtrace(frames, resolver, symbols).with_lines(debug, load_bias, work.as_span()),
 *                       panic::stack(space, region, options),
 *                       panic::waits(all_tasks),
 *                       panic::last_lines(log_ring, 20),
 *                       panic::section("heap", [&](const sink &out) { heap.print(out); }));
 *   halt();
 * }
 * @endcode
 *
 * A dying system is likely to fault again while it reports. Let the fault handler make the same call: `progress` knows
 * how far the report got, so that call names the part that failed and goes on with the one after it. Another CPU that
 * panics meanwhile gets false at once and prints nothing.
 *
 * Every line is passed to the sink as soon as it is made: use one that does not buffer or wait for a lock.
 */

#include "../microfmt.hpp"
#include "../sinks/ring_buffer_sink.hpp"
#include "address_space.hpp"
#include "frame_pointer.hpp"
#include "register_view.hpp"
#include "source_locator.hpp"
#include "stack_usage.hpp"
#include "symbol_resolver.hpp"
#include "wait_graph.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/call_location.hpp>
#include <reloco/int_ops.hpp>

namespace microfmt::panic {

/** @brief What the first lines tell. What is empty is left out. */
struct RELOCO_POINTER cause {
  microfmt::string_view reason{};
  reloco::call_location_ref where{};
  std::uint32_t cpu{0};
  microfmt::string_view task{};
  /** @brief The version of the software, to find its symbols by. */
  microfmt::string_view build{};
};

/** @brief How far the system's report is. One object with static lifetime, for all CPUs. */
class progress {
public:
  constexpr progress() noexcept = default;
  progress(const progress &) = delete;
  progress &operator=(const progress &) = delete;

  /** @brief Whether a report was begun. */
  [[nodiscard]] bool begun() const noexcept { return owner_.load(std::memory_order_acquire) != 0; }
  /** @brief For the next report, if the system goes on. */
  void reset() const noexcept {
    next_.store(0, std::memory_order_relaxed);
    owner_.store(0, std::memory_order_release);
  }

  /** @brief Makes @p cpu the one that reports. @return False if another one is. */
  [[nodiscard]] bool claim(std::uint32_t cpu) const noexcept {
    std::uint64_t expected = 0;
    const std::uint64_t mine = std::uint64_t{cpu} + 1;
    return owner_.compare_exchange_strong(expected, mine, std::memory_order_acq_rel) || expected == mine;
  }
  /** @brief The part to print next; more than 0 when a report was begun before. */
  [[nodiscard]] std::uint32_t next() const noexcept { return next_.load(std::memory_order_relaxed); }
  void begin_part(std::uint32_t part) const noexcept { next_.store(part + 1, std::memory_order_relaxed); }

private:
  mutable std::atomic<std::uint64_t> owner_{0};
  mutable std::atomic<std::uint32_t> next_{0};
};

// ---- the parts --------------------------------------------------------------------------------------------------

/** @brief A part of one's own: @p print is called with the sink. */
template <typename Print> struct RELOCO_POINTER custom_section {
  microfmt::string_view name;
  Print print_it;

  [[nodiscard]] microfmt::string_view title() const noexcept { return name; }
  void print(const sink &out) const noexcept { print_it(out); }
};
template <typename Print>
[[nodiscard]] constexpr custom_section<Print> section(microfmt::string_view title RELOCO_LIFETIMEBOUND,
                                                      Print print) noexcept {
  return {title, print};
}

template <typename AbiTraits> struct RELOCO_POINTER registers_section {
  register_context_ref context;

  [[nodiscard]] microfmt::string_view title() const noexcept { return "registers"; }
  void print(const sink &out) const noexcept {
    microfmt::format_to(out, "{}\n", register_context_view<AbiTraits>(context));
  }
};
/** @brief The registers of the architecture @p AbiTraits. */
template <typename AbiTraits>
[[nodiscard]] constexpr registers_section<AbiTraits>
registers(register_context_ref context RELOCO_LIFETIMEBOUND) noexcept {
  return {context};
}

namespace detail {
struct RELOCO_POINTER backtrace_data {
  frame_pointer_iterator frames;
  symbol_resolver_ref resolver;
  const symbol_resolution_cell &symbols;
  std::uint32_t max_depth;
  reloco::optional_ref<const source_locator> debug{};
  std::uintptr_t load_bias{0};
  span<source_frame> work{};
};
} // namespace detail

/** @brief See `backtrace`. */
class RELOCO_POINTER backtrace_section {
public:
  constexpr backtrace_section(frame_pointer_iterator frames RELOCO_LIFETIMEBOUND,
                              symbol_resolver_ref resolver RELOCO_LIFETIMEBOUND,
                              const symbol_resolution_cell &symbols RELOCO_LIFETIMEBOUND,
                              std::uint32_t max_depth) noexcept
      : data_{frames, resolver, symbols, max_depth} {}

  /** @brief Adds the functions, inlined ones included, and lines of an image that was loaded @p load_bias above the
   * addresses in its file. @p work has an element for each function that a frame may show. */
  [[nodiscard]] constexpr backtrace_section with_lines(const source_locator &debug RELOCO_LIFETIMEBOUND,
                                                       std::uintptr_t load_bias,
                                                       span<source_frame> work RELOCO_LIFETIMEBOUND) const noexcept {
    backtrace_section s(*this);
    s.data_.debug = debug;
    s.data_.load_bias = load_bias;
    s.data_.work = work;
    return s;
  }

  [[nodiscard]] microfmt::string_view title() const noexcept { return "backtrace"; }
  MICROFMT_API void print(const sink &out) const noexcept;

private:
  detail::backtrace_data data_;
};
/** @brief The calls that led here, from @p frames on. */
[[nodiscard]] constexpr backtrace_section backtrace(frame_pointer_iterator frames RELOCO_LIFETIMEBOUND,
                                                    symbol_resolver_ref resolver RELOCO_LIFETIMEBOUND,
                                                    const symbol_resolution_cell &symbols RELOCO_LIFETIMEBOUND,
                                                    std::uint32_t max_depth = 32) noexcept {
  return {frames, resolver, symbols, max_depth};
}

/** @brief See `stack`. */
struct RELOCO_POINTER stack_section {
  address_space_ref space;
  stack_region region;
  stack_check_options options;

  [[nodiscard]] microfmt::string_view title() const noexcept { return "stack"; }
  MICROFMT_API void print(const sink &out) const noexcept;
};
/** @brief How much of a stack was used, and whether it overflowed. */
[[nodiscard]] constexpr stack_section stack(address_space_ref space RELOCO_LIFETIMEBOUND, const stack_region &region,
                                            const stack_check_options &options = {}) noexcept {
  return {space, region, options};
}

/** @brief See `waits`. */
template <typename Threads> struct RELOCO_POINTER waits_section {
  const Threads &threads;
  wait_analysis_options options;

  [[nodiscard]] microfmt::string_view title() const noexcept { return "waiting threads"; }
  void print(const sink &out) const noexcept {
    wait_graph_summary all;
    for (const auto &thread : threads) {
      const auto report = analyze_wait_chain(thread, options);
      all.add(report);
      if (report.state != wait_state::running) {
        microfmt::format_to(out, "  {}\n", wait_chain_view(thread, options));
      }
    }
    microfmt::format_to(out, "  {} of {} threads, {} deadlocks\n", all.blocked, all.threads, all.deadlocks);
  }
};
/** @brief What each blocked thread of the range @p threads waits for, and deadlocks. The threads are those of
 * `wait_graph_traits`. */
template <typename Threads>
[[nodiscard]] constexpr waits_section<Threads> waits(const Threads &threads RELOCO_LIFETIMEBOUND,
                                                     const wait_analysis_options &options = {}) noexcept {
  return {threads, options};
}

/** @brief See `last_lines`. */
struct RELOCO_POINTER log_section {
  microfmt::string_view older;
  microfmt::string_view newer;
  std::size_t lines;

  [[nodiscard]] microfmt::string_view title() const noexcept { return "log"; }
  MICROFMT_API void print(const sink &out) const noexcept;
};
/** @brief The last @p lines lines of a `ring_buffer_sink` that the log goes to. */
template <std::size_t Capacity>
[[nodiscard]] log_section last_lines(const ring_buffer_sink<Capacity> &ring RELOCO_LIFETIMEBOUND,
                                     std::size_t lines) noexcept {
  const auto text = ring.view();
  return {text.first, text.second, lines};
}

// ---- the report -------------------------------------------------------------------------------------------------

namespace detail {
MICROFMT_API void print_head(const sink &out, const cause &why) noexcept;
MICROFMT_API void print_again(const sink &out, const cause &why) noexcept;
MICROFMT_API void print_title(const sink &out, microfmt::string_view title, bool failed) noexcept;

/** @brief Prints part number @p index unless an earlier call got to it. */
template <typename Part>
MICROFMT_NOINLINE void print_part(const sink &out, const progress &p, std::uint32_t index, const Part &part) noexcept {
  const std::uint32_t next = p.next();
  if (index + 1 == next) {
    print_title(out, part.title(), true);
  } else if (reloco::saturating_sum(index, 1U) > next) {
    p.begin_part(index);
    print_title(out, part.title(), false);
    part.print(out);
  }
}
} // namespace detail

/**
 * @brief Prints the report, or what is left of it (see the file comment).
 * @param parts Made by `registers`, `backtrace`, `stack`, `waits`, `last_lines` and `section`, or anything with
 * `title()` and `print(sink)`. The ones that matter most, and are least likely to fail, should come first.
 * @return False if another CPU is reporting.
 */
template <typename... Parts>
bool print_report(const sink &out, const progress &p, const cause &why, const Parts &...parts) noexcept {
  if (!p.claim(why.cpu)) {
    return false;
  }
  std::uint32_t index = 0;
  if (p.next() == 0) {
    p.begin_part(index);
    detail::print_head(out, why);
  } else {
    detail::print_again(out, why);
  }
  // Those that were begun by an earlier call are only named, the last of them as failed.
  (detail::print_part(out, p, ++index, parts), ...);
  p.begin_part(++index);
  out.write("==== end of report ====\n");
  return true;
}

} // namespace microfmt::panic

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "panic_report.ipp"
#endif
