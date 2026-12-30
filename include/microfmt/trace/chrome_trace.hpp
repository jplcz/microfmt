// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file chrome_trace.hpp
 * @brief Writes what happened when as a file for https://ui.perfetto.dev or `chrome://tracing`: spans, task switches,
 * interrupts, counters and moments, in the Trace Event Format (JSON).
 *
 * @code
 * microfmt::trace::chrome_trace trace(file_sink);
 * trace.name_track({1, 7}, "net rx");
 * {
 *   const auto span = trace.span({1, 7}, "parse", microfmt::log::field("bytes", n));
 *   ...
 * }                                                                 // written when it ends
 * trace.counter(now, {1, 0}, "queue", microfmt::log::field("used", used));
 * trace.task_switch(now, cpu, prev->id, next->id, next->name);      // one track for each CPU
 * trace.finish();
 * @endcode
 *
 * Events go to the sink as they come, each in a single write of at most `Capacity` bytes, built in a
 * buffer of the writer; one that does not fit is counted in `lost()`. Nothing is allocated. A file cut short, without
 * `finish`, still opens. Use one writer from one thread at a time.
 */

#include "../detail/utf8_text.hpp"
#include "../log/scope.hpp"
#include "../log/structured_sink.hpp"
#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/instant.hpp>
#include <reloco/json.hpp>
#include <reloco/tuple.hpp>

namespace microfmt::trace {

/** @brief The row an event is on: a thread of a process. The numbers are yours; `name_track` names them. */
struct track {
  std::uint32_t process{1};
  std::uint32_t thread{0};
};

/** @brief The process whose tracks `task_switch` and `interrupt_*` use, one for each CPU. */
inline constexpr std::uint32_t cpu_process = 0x7FFF0000U;
/** @brief The same for interrupts, which happen while a task runs. */
inline constexpr std::uint32_t interrupt_process = 0x7FFF0001U;

template <std::size_t Capacity = 512> class RELOCO_POINTER chrome_trace {
public:
  template <typename... T> class scoped_span;

  explicit chrome_trace(sink out RELOCO_LIFETIMEBOUND) noexcept : out_(out) {}
  chrome_trace(const chrome_trace &) = delete;
  chrome_trace &operator=(const chrome_trace &) = delete;
  ~chrome_trace() = default;

  /** @brief Something begins on @p on; `end` ends the one that began last. */
  template <typename... T>
  void begin(reloco::instant at, track on, microfmt::string_view name, const log::log_field<T> &...args) noexcept {
    event("B", &at, on, name, [](auto &) noexcept {}, args...);
  }
  void end(reloco::instant at, track on) noexcept {
    event("E", &at, on, {}, [](auto &) noexcept {});
  }
  /** @brief Something that began at @p from and took @p length. */
  template <typename... T>
  void complete(reloco::instant from, reloco::duration length, track on, microfmt::string_view name,
                const log::log_field<T> &...args) noexcept {
    event("X", &from, on, name, [length](auto &w) noexcept { micros(w, "dur", length); }, args...);
  }
  /** @brief A moment. */
  template <typename... T>
  void instant(reloco::instant at, track on, microfmt::string_view name, const log::log_field<T> &...args) noexcept {
    event("i", &at, on, name, [](auto &w) noexcept { w.key("s").value(microfmt::string_view("t")); }, args...);
  }
  /** @brief A graph of @p values, which must be integers. */
  template <typename... T>
  void counter(reloco::instant at, track on, microfmt::string_view name, const log::log_field<T> &...values) noexcept {
    static_assert(sizeof...(T) != 0 && (std::is_integral_v<T> && ...), "chrome_trace: a counter has integer values");
    event("C", &at, on, name, [](auto &) noexcept {}, values...);
  }

  void name_track(track on, microfmt::string_view name) noexcept { metadata("thread_name", on, name); }
  void name_process(std::uint32_t process, microfmt::string_view name) noexcept {
    metadata("process_name", {process, 0}, name);
  }

  /** @brief @p cpu goes from the task @p from to @p to. Task 0 is idle and leaves a gap. */
  void task_switch(reloco::instant at, std::uint32_t cpu, std::uint64_t from, std::uint64_t to,
                   microfmt::string_view name) noexcept {
    const track on{cpu_process, cpu};
    if (from != 0) {
      end(at, on);
    }
    if (to != 0) {
      begin(at, on, name, log::field("task", to));
    }
  }
  void interrupt_begin(reloco::instant at, std::uint32_t cpu, std::uint32_t irq, microfmt::string_view name) noexcept {
    begin(at, {interrupt_process, cpu}, name, log::field("irq", irq));
  }
  void interrupt_end(reloco::instant at, std::uint32_t cpu) noexcept { end(at, {interrupt_process, cpu}); }

#if RELOCO_DETAIL_INSTANT_HAS_NOW
  /** @brief A span from now until the result is destroyed. Texts are borrowed until then. */
  template <typename... T>
  [[nodiscard]] scoped_span<T...> span(track on, microfmt::string_view name RELOCO_LIFETIMEBOUND,
                                       log::log_field<T>... args RELOCO_LIFETIMEBOUND) noexcept RELOCO_LIFETIMEBOUND {
    return scoped_span<T...>(*this, on, name, args...);
  }
#endif

  /** @brief Ends the file. Nothing may follow. */
  void finish() noexcept { out_.write(first_ ? microfmt::string_view("[]\n") : microfmt::string_view("\n]\n")); }
  /** @brief Events that did not fit into `Capacity` bytes. */
  [[nodiscard]] std::size_t lost() const noexcept { return lost_; }

private:
  /** @brief Microseconds with three decimals, which is how the format has nanoseconds. */
  template <typename W>
  MICROFMT_NOINLINE static void micros(W &w, microfmt::string_view key, reloco::duration d) noexcept {
    const buffer_sink<40> text = microfmt::format<40>("{}.{:03}", d.as_micros(), d.subsec_nanos() % 1000U);
    w.key(key).number_text(text.view());
  }

  template <typename Extra, typename... T>
  MICROFMT_NOINLINE void event(microfmt::string_view phase, const reloco::instant *at, track on,
                               microfmt::string_view name, const Extra &extra,
                               const log::log_field<T> &...args) noexcept {
    reloco::buffer_sink out(buffer_.as_span().subspan(2).as_writable_bytes());
    reloco::json_writer w(out);
    w.begin_object();
    w.key("ph").value(phase);
    RELOCO_UNSAFE("null, or the caller's argument") {
      if (at != nullptr) {
        micros(w, "ts", at->duration_since(reloco::instant()));
      }
    }
    w.key("pid").value(on.process);
    w.key("tid").value(on.thread);
    if (!name.empty()) {
      w.key("name");
      microfmt::detail::write_utf8(w, name);
    }
    extra(w);
    if constexpr (sizeof...(T) != 0) {
      w.key("args").begin_object();
      const auto one = [&w](const log::field_ref &f) noexcept {
        w.key(f.name());
        log::detail::write_field_value(w, f);
      };
      (log::detail::visit_field(args, one), ...);
      w.end_object();
    }
    w.end_object();
    emit(w.finish().has_value(), out.text().size());
  }
  void metadata(microfmt::string_view what, track on, microfmt::string_view name) noexcept {
    event("M", nullptr, on, what, [](auto &) noexcept {}, log::field("name", name));
  }
  void emit(bool ok, std::size_t size) noexcept {
    if (!ok || size > buffer_.size() - 2) {
      ++lost_;
      return;
    }
    buffer_[0] = first_ ? '[' : ',';
    buffer_[1] = '\n';
    first_ = false;
    out_.write(microfmt::string_view(microfmt::span<const char>(buffer_.as_span().first(size + 2))));
  }

  sink out_;
  reloco::array<char, Capacity> buffer_{};
  std::size_t lost_{0};
  bool first_{true};
};

#if RELOCO_DETAIL_INSTANT_HAS_NOW
/** @brief See `chrome_trace::span`. */
template <std::size_t Capacity> template <typename... T> class RELOCO_POINTER chrome_trace<Capacity>::scoped_span {
public:
  scoped_span(const scoped_span &) = delete;
  scoped_span &operator=(const scoped_span &) = delete;
  ~scoped_span() {
    const reloco::duration took = reloco::instant::now().duration_since(from_);
    args_.apply([&out = out_, from = from_, took, on = on_, name = name_](const log::log_field<T> &...args) noexcept {
      out.complete(from, took, on, name, args...);
    });
  }

private:
  friend class chrome_trace;
  scoped_span(chrome_trace &out RELOCO_LIFETIMEBOUND, track on, microfmt::string_view name RELOCO_LIFETIMEBOUND,
              const log::log_field<T> &...args) noexcept
      : out_(out), name_(name), args_(args...), from_(reloco::instant::now()), on_(on) {}

  chrome_trace &out_;
  microfmt::string_view name_;
  reloco::tuple<log::log_field<T>...> args_;
  reloco::instant from_;
  track on_;
};
#endif

} // namespace microfmt::trace
