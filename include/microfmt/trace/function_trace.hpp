// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file function_trace.hpp
 * @brief Records which functions were called, and how long they took, with `-finstrument-functions` of GCC and Clang.
 *
 * @code
 * static const microfmt::trace::function_recorder<4096> recorder;             // one for each CPU, or thread
 *
 * MICROFMT_NO_INSTRUMENT static const auto &recorder_here() noexcept {
 *   RELOCO_UNSAFE("there is one CPU") { return recorder; }
 * }
 * MICROFMT_FUNCTION_TRACE_HOOKS(recorder_here)                                // in one file of the program
 *
 * recorder_here().start();
 * work();                                                                     // compiled with -finstrument-functions
 * recorder_here().stop();
 *
 * static microfmt::trace::function_calls<> calls;                             // for the analysis
 * microfmt::trace::print_function_graph(console, recorder_here(), calls, names);     // or write_function_trace(...)
 * @endcode
 *
 * @code
 *      TIME us    DURATION us
 *        0.000          3.120  work {
 *        0.110          0.080    parse;
 *        0.310          2.700    send {
 * @endcode
 *
 * - The hooks only store the time and the function: some 25 ns with a cycle counter, if the file that has them is
 *   compiled without the option. They do nothing while the recorder is stopped, also before constructors have run. A
 * record takes 16 bytes.
 * - The newest records stay, or with `keep_first` the oldest. `shortest` leaves out calls that took less, if they
 *   called nothing that was recorded; that makes the memory last much longer.
 * - A recorder has no lock. It belongs to one CPU, or one thread, with its interrupts. Functions that an interrupt
 *   calls just while a hook is at work are left out as a whole.
 * - Which files, or functions, are traced, is up to the build: `-finstrument-functions` for some files only,
 *   `-finstrument-functions-exclude-file-list=`, or `MICROFMT_NO_INSTRUMENT` before a function. Clang's
 *   `-finstrument-functions-after-inlining` leaves out what was inlined.
 * - GCC also calls the hook when an exception leaves a function; Clang does not, and then the function ends with the
 *   next one around it that does.
 * - Code that patches functions at run time can call `enter` and `exit` itself.
 */

#include "../microfmt.hpp"
#include "chrome_trace.hpp"
#include "ctf_trace.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/cell.hpp>
#include <reloco/detail/assert.hpp>
#include <reloco/duration.hpp>
#include <reloco/instant.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/span.hpp>

/** @brief Before a function: the compiler does not call the hooks for it. */
#if defined(__GNUC__) || defined(__clang__)
#define MICROFMT_NO_INSTRUMENT __attribute__((no_instrument_function))
#else
#define MICROFMT_NO_INSTRUMENT
#endif

namespace microfmt::trace {

/** @brief A function was entered, or left. */
struct function_record {
  /** @brief When, in units of the clock, times two; and 1 for the end. */
  std::uint64_t when{0};
  std::uintptr_t function{0};

  [[nodiscard]] constexpr bool is_exit() const noexcept { return (when & 1U) != 0; }
};

#if RELOCO_DETAIL_INSTANT_HAS_NOW
/** @brief The clock of `reloco::instant`. A cycle counter is faster: any type that gives a `std::uint64_t` when it is
 * called, and does not go back. */
struct function_clock {
  [[nodiscard]] MICROFMT_NO_INSTRUMENT std::uint64_t operator()() const noexcept {
    return static_cast<std::uint64_t>(reloco::instant::now().duration_since(reloco::instant()).as_nanos());
  }
};
#else
struct function_clock;
#endif

struct function_trace_options {
  /** @brief How often the clock counts in a second. */
  std::uint64_t frequency{1'000'000'000};
  /** @brief Calls that took less, in units of the clock, are forgotten. */
  std::uint64_t shortest{0};
  /** @brief Stops when the memory is full, rather than to overwrite the oldest. */
  bool keep_first{false};
};

/** @brief See the file comment. The last @p Records records stay, a power of two. */
template <std::size_t Records = 4096, typename Clock = function_clock> class function_recorder {
  static_assert(Records != 0 && (Records & (Records - 1U)) == 0, "function_recorder: a power of two");

public:
  constexpr explicit function_recorder(function_trace_options how = {}, Clock clock = {}) noexcept
      : how_(how), clock_(clock) {
    RELOCO_ASSERT(how.frequency != 0, "function trace: a clock that runs");
  }
  function_recorder(const function_recorder &) = delete;
  function_recorder &operator=(const function_recorder &) = delete;
  ~function_recorder() = default;

  /** @brief Forgets what there is, and records from now on. */
  MICROFMT_NO_INSTRUMENT void start() const noexcept {
    stop();
    first_.set(0);
    next_.set(0);
    std::atomic_signal_fence(std::memory_order_seq_cst);
    running_ = true;
  }
  MICROFMT_NO_INSTRUMENT void stop() const noexcept {
    running_ = false;
    std::atomic_signal_fence(std::memory_order_seq_cst);
  }
  [[nodiscard]] MICROFMT_NO_INSTRUMENT bool running() const noexcept { return running_; }

  /** @brief For the hooks. */
  MICROFMT_NO_INSTRUMENT void enter(std::uintptr_t function) const noexcept {
    // Until busy_ is set, this must not call anything: it might be instrumented, and come back to here.
    if (!running_ || busy_) {
      return;
    }
    busy_ = true;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    put({clock_() << 1U, function});
    std::atomic_signal_fence(std::memory_order_seq_cst);
    busy_ = false;
  }
  MICROFMT_NO_INSTRUMENT void exit(std::uintptr_t function) const noexcept {
    if (!running_ || busy_) {
      return;
    }
    busy_ = true;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    leave(clock_(), function);
    std::atomic_signal_fence(std::memory_order_seq_cst);
    busy_ = false;
  }

  /** @brief The records there are, while it is stopped. */
  [[nodiscard]] std::size_t size() const noexcept { return static_cast<std::size_t>(next_.get() - first_.get()); }
  /** @brief How many older ones were overwritten. */
  [[nodiscard]] std::uint64_t overwritten() const noexcept { return first_.get(); }
  /** @brief One of them, from the oldest. */
  [[nodiscard]] function_record at(std::size_t i) const noexcept {
    RELOCO_ASSERT(!running() && i < size(), "function trace: a record, after stop()");
    return slot(first_.get() + i).get();
  }
  /** @brief The time of a record. */
  [[nodiscard]] reloco::instant time_of(function_record record) const noexcept {
    const std::uint64_t t = record.when >> 1U;
    return reloco::instant() + reloco::duration::from_nanos(t / how_.frequency * 1'000'000'000U +
                                                            t % how_.frequency * 1'000'000'000U / how_.frequency);
  }

private:
  [[nodiscard]] MICROFMT_NO_INSTRUMENT const reloco::cell<function_record> &
  slot(std::uint64_t i) const noexcept RELOCO_LIFETIMEBOUND {
    RELOCO_UNSAFE("the size is a power of two, so the mask gives less") {
      return records_.as_span().unchecked_at(static_cast<std::size_t>(i) & (Records - 1U));
    }
  }
  MICROFMT_NO_INSTRUMENT void put(function_record record) const noexcept {
    const std::uint64_t next = next_.get();
    if (next - first_.get() == Records) {
      if (how_.keep_first) {
        running_ = false;
        return;
      }
      first_.set(first_.get() + 1U);
    }
    slot(next).set(record);
    next_.set(next + 1U);
  }
  MICROFMT_NO_INSTRUMENT void leave(std::uint64_t now, std::uintptr_t function) const noexcept {
    const std::uint64_t next = next_.get();
    if (how_.shortest != 0 && next != first_.get()) {
      const function_record last = slot(next - 1U).get();
      if (!last.is_exit() && last.function == function && now - (last.when >> 1U) < how_.shortest) {
        next_.set(next - 1U);
        return;
      }
    }
    put({now << 1U | 1U, function});
  }

  function_trace_options how_;
  Clock clock_;
  reloco::cell<std::uint64_t> first_{0};
  reloco::cell<std::uint64_t> next_{0};
  reloco::array<reloco::cell<function_record>, Records> records_{};
  RELOCO_UNSAFE("one CPU or thread reaches it, and the compiler takes no liberties")
  mutable volatile bool running_{false};
  RELOCO_UNSAFE("one CPU or thread reaches it, and the compiler takes no liberties")
  mutable volatile bool busy_{false};
};

namespace detail {
struct open_call {
  reloco::instant from{};
  std::uintptr_t function{0};
};
} // namespace detail

/** @brief Memory for the analysis: calls inside of each other, up to @p Depth. Deeper ones are left out. */
template <std::size_t Depth = 64> class function_calls {
public:
  /** @brief Goes through the records, and calls `to.enter(at, function, depth)` and, for each of them,
   * `to.exit(at, function, depth, duration)`. What was entered before the first record is left out. What has not
   * returned at the end, or was left without a record, ends with the next one that can tell. */
  template <std::size_t Records, typename Clock, typename Visitor>
  void walk(const function_recorder<Records, Clock> &from, Visitor &to) noexcept {
    depth_ = 0;
    std::size_t deeper = 0;
    reloco::instant at{};
    for (std::size_t i = 0; i < from.size(); ++i) {
      const function_record r = from.at(i);
      at = from.time_of(r);
      if (!r.is_exit()) {
        if (depth_ == Depth) {
          ++deeper;
          continue;
        }
        open_[depth_] = {at, r.function};
        to.enter(at, r.function, depth_);
        ++depth_;
        continue;
      }
      if (deeper != 0) {
        --deeper;
        continue;
      }
      std::size_t which = depth_;
      while (which != 0 && open_[which - 1U].function != r.function) {
        --which;
      }
      while (which != 0 && depth_ >= which) {
        leave(at, to);
      }
    }
    while (depth_ != 0) {
      leave(at, to);
    }
  }

private:
  template <typename Visitor> void leave(reloco::instant at, Visitor &to) noexcept {
    --depth_;
    const detail::open_call c = open_[depth_];
    to.exit(at, c.function, depth_, at.duration_since(c.from));
  }

  reloco::array<detail::open_call, Depth> open_{};
  std::size_t depth_{0};
};

/** @brief Writes a function as its address, for where nobody knows its name. `names` of the functions below are like
 * this: a call operator that gets a sink and an address, and writes a name. */
struct function_address {
  void operator()(const sink &out, std::uintptr_t function) const noexcept {
    microfmt::format_to(out, "0x{:x}", function);
  }
};

namespace detail {
/** @brief The lines of `print_function_graph`. The function that was entered last is held back: without calls of its
 * own it is one line. */
template <typename Names> class RELOCO_POINTER graph_printer {
public:
  graph_printer(const sink &out, reloco::instant zero, const Names &names RELOCO_LIFETIMEBOUND) noexcept
      : out_(out), names_(names), zero_(zero) {}

  MICROFMT_NOINLINE void enter(reloco::instant at, std::uintptr_t function, std::size_t depth) noexcept {
    if (held_) {
      micros(held_call_.from.duration_since(zero_));
      out_.write("               ");
      indent(held_depth_);
      names_(out_, held_call_.function);
      out_.write(" {\n");
    }
    held_ = true;
    held_call_ = {at, function};
    held_depth_ = depth;
  }
  MICROFMT_NOINLINE void exit(reloco::instant at, std::uintptr_t function, std::size_t depth,
                              reloco::duration took) noexcept {
    micros((held_ ? held_call_.from : at).duration_since(zero_));
    out_.write("   ");
    micros(took);
    indent(depth);
    out_.write(held_ ? microfmt::string_view("") : microfmt::string_view("} "));
    names_(out_, function);
    out_.write(held_ ? microfmt::string_view(";\n") : microfmt::string_view("\n"));
    held_ = false;
  }

private:
  void micros(reloco::duration d) const noexcept {
    microfmt::format_to(out_, "{:8}.{:03}", d.as_micros(), d.subsec_nanos() % 1000U);
  }
  void indent(std::size_t depth) const noexcept {
    for (std::size_t i = 0; i <= depth; ++i) {
      out_.write("  ");
    }
  }

  sink out_;
  const Names &names_;
  reloco::instant zero_;
  open_call held_call_{};
  std::size_t held_depth_{0};
  bool held_{false};
};
} // namespace detail

/** @brief Prints the calls as text, each as deep as it was, with its beginning and how long it took. */
template <std::size_t Records, typename Clock, std::size_t Depth, typename Names = function_address>
void print_function_graph(const sink &out, const function_recorder<Records, Clock> &from, function_calls<Depth> &work,
                          const Names &names = {}) noexcept {
  if (from.overwritten() != 0) {
    microfmt::format_to(out, "({} earlier records were overwritten)\n", from.overwritten());
  }
  out.write("     TIME us    DURATION us\n");
  if (from.size() == 0) {
    return;
  }
  detail::graph_printer<Names> lines(out, from.time_of(from.at(0)), names);
  work.walk(from, lines);
}

namespace detail {
template <std::size_t Capacity, typename Names> struct RELOCO_POINTER chrome_calls {
  chrome_trace<Capacity> &out;
  track on;
  const Names &names;

  void enter(reloco::instant at, std::uintptr_t function, std::size_t) noexcept {
    buffer_sink<128> name;
    names(name.as_sink(), function);
    out.begin(at, on, name.view());
  }
  void exit(reloco::instant at, std::uintptr_t, std::size_t, reloco::duration) noexcept { out.end(at, on); }
};
} // namespace detail

/** @brief Writes the calls as spans of a track, for Perfetto. */
template <std::size_t Capacity, std::size_t Records, typename Clock, std::size_t Depth,
          typename Names = function_address>
void write_function_trace(chrome_trace<Capacity> &out, track on, const function_recorder<Records, Clock> &from,
                          function_calls<Depth> &work, const Names &names = {}) noexcept {
  detail::chrome_calls<Capacity, Names> to{out, on, names};
  work.walk(from, to);
}

/** @brief The events of the function below, for `write_ctf_metadata`; as LTTng calls them. */
inline constexpr ctf_event<ctf_hex<std::uint64_t>> ctf_function_entry(0xFFFFFF04U, "lttng_ust_cyg_profile:func_entry",
                                                                      "addr");
inline constexpr ctf_event<ctf_hex<std::uint64_t>> ctf_function_exit(0xFFFFFF05U, "lttng_ust_cyg_profile:func_exit",
                                                                     "addr");

/** @brief Writes the records as they are, for babeltrace2 and Trace Compass. */
template <typename Target, std::size_t Packet, std::size_t Records, typename Clock>
void write_function_trace(ctf_stream<Target, Packet> &out, const function_recorder<Records, Clock> &from) noexcept {
  for (std::size_t i = 0; i < from.size(); ++i) {
    const function_record r = from.at(i);
    out.event(from.time_of(r), r.is_exit() ? ctf_function_exit : ctf_function_entry,
              ctf_hex<std::uint64_t>{r.function});
  }
}

} // namespace microfmt::trace

/** @brief Defines the functions that GCC and Clang call with `-finstrument-functions`. @p find names a function without
 * arguments that gives the recorder of this CPU, or thread; it needs `MICROFMT_NO_INSTRUMENT`, and so does all that it
 * calls. */
#define MICROFMT_FUNCTION_TRACE_HOOKS(find)                                                                            \
  extern "C" {                                                                                                         \
  RELOCO_UNSAFE_ATTR("the compiler calls it by this name")                                                             \
  MICROFMT_NO_INSTRUMENT void __cyg_profile_func_enter(void *function, void *site) noexcept;                           \
  RELOCO_UNSAFE_ATTR("the compiler calls it by this name")                                                             \
  MICROFMT_NO_INSTRUMENT void __cyg_profile_func_exit(void *function, void *site) noexcept;                            \
  RELOCO_UNSAFE_ATTR("the compiler calls it by this name")                                                             \
  MICROFMT_NO_INSTRUMENT void __cyg_profile_func_enter(void *function, void *) noexcept {                              \
    RELOCO_UNSAFE("only the address counts") { find().enter(reinterpret_cast<std::uintptr_t>(function)); }             \
  }                                                                                                                    \
  RELOCO_UNSAFE_ATTR("the compiler calls it by this name")                                                             \
  MICROFMT_NO_INSTRUMENT void __cyg_profile_func_exit(void *function, void *) noexcept {                               \
    RELOCO_UNSAFE("only the address counts") { find().exit(reinterpret_cast<std::uintptr_t>(function)); }              \
  }                                                                                                                    \
  }
