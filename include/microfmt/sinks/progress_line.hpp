// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file progress_line.hpp
 * @brief How far something is, on a line of a `live_area`: a bar, the speed, and the time that is left.
 *
 * @code
 * microfmt::terminal_target terminal(reloco::c_fd::err());
 * microfmt::live_area area(terminal);
 * microfmt::progress_line copy(area, 0, "copying", size, microfmt::progress_unit::bytes);
 * while (...) copy.advance(n);                   // any thread; cheap: draws some 20 times a second
 * copy.finish();                                 // copying: 700.00 MiB in 12.5 s (56.00 MiB/s)
 * @endcode
 *
 * It looks like `copying ██████▌░░░░░░░  46%  322.00 MiB/700.00 MiB  56.10 MiB/s  6.7 s left`. If the total is not
 * known, it is 0, and a sign turns instead of the bar. The speed is an average of the last seconds, so the time that is
 * left follows changes without jumping.
 *
 * `progress_state` is only the text, for a display of your own: `{}` has block characters, `{:a}` only ASCII.
 */

#include "../formatters/human.hpp"
#include "../formatters/text_graphics.hpp"
#include "../formatters/units.hpp"
#include "../microfmt.hpp"
#include "live_area.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <reloco/array.hpp>
#include <reloco/duration.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/instant.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/mutex.hpp>

namespace microfmt {

enum class progress_unit : unsigned char { items, bytes };

/** @brief A moment of something that goes on; formats as `progress_line` shows it. */
struct RELOCO_POINTER progress_state {
  microfmt::string_view label{};
  std::uint64_t value{0};
  std::uint64_t total{0};      ///< 0: not known.
  std::uint64_t per_second{0}; ///< 0: not known, and not shown.
  reloco::duration elapsed{};
  progress_unit unit{progress_unit::items};
  std::uint32_t width{20}; ///< Of the bar.
};

/** @brief The speed of something: an average in which the last seconds count most. */
class progress_meter {
public:
  /** @brief Takes the @p value at the time @p at, counted from the beginning. */
  constexpr void update(reloco::duration at, std::uint64_t value) noexcept {
    const auto ms = static_cast<std::uint64_t>(at.as_millis());
    const std::uint64_t dt = ms - at_;
    if (ms < at_ + least || value < value_) {
      if (value < value_) { // begun anew
        *this = progress_meter();
        at_ = ms;
        value_ = value;
      }
      return;
    }
    const std::uint64_t dv = value - value_;
    const std::uint64_t now =
        dv <= std::numeric_limits<std::uint64_t>::max() / 1000U ? dv * 1000U / dt : dv / dt * 1000U;
    // Halfway towards the speed of a piece that took `memory`.
    const std::uint64_t change = now > rate_ ? now - rate_ : rate_ - now;
    const std::uint64_t part = !known_                                                    ? change
                               : change <= std::numeric_limits<std::uint64_t>::max() / dt ? change * dt / (dt + memory)
                                                                                          : change / (dt + memory) * dt;
    rate_ = now > rate_ ? rate_ + part : rate_ - part;
    known_ = true;
    at_ = ms;
    value_ = value;
  }
  [[nodiscard]] constexpr std::uint64_t per_second() const noexcept { return rate_; }

private:
  static constexpr std::uint64_t least = 100;   // milliseconds
  static constexpr std::uint64_t memory = 3000; // milliseconds

  std::uint64_t at_{0};
  std::uint64_t value_{0};
  std::uint64_t rate_{0};
  bool known_{false};
};

template <> struct formatter<progress_state> {
  bool ascii{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('a')) {
      ctx.consume();
      ascii = true;
    }
  }

  void format(const progress_state &s, const sink &out) const noexcept {
    out.write(s.label);
    if (s.total != 0) {
      bar(out, s);
      amount(out, s.value, s.unit);
      out.put('/');
      amount(out, s.total, s.unit);
    } else {
      const auto turn = static_cast<std::size_t>(s.elapsed.as_millis() / 100U);
      constexpr reloco::array<microfmt::string_view, 10> dots{{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"}};
      out.put(' ');
      if (ascii) {
        out.put(microfmt::string_view("|/-\\")[turn % 4]);
      } else {
        out.write(dots[turn % dots.size()]);
      }
      out.write("  ");
      amount(out, s.value, s.unit);
    }
    if (s.per_second != 0) {
      out.write("  ");
      amount(out, s.per_second, s.unit);
      out.write("/s");
    }
    if (s.total == 0) {
      out.write("  ");
      time(out, s.elapsed);
    } else if (s.per_second != 0 && s.value < s.total) {
      out.write("  ");
      time(out, reloco::duration::from_secs((s.total - s.value - 1) / s.per_second + 1));
      out.write(" left");
    }
  }

  MICROFMT_NOINLINE void bar(const sink &out, const progress_state &s) const noexcept {
    const std::uint64_t percent = detail::text_graphics::scale(s.value, s.total, 100);
    if (ascii) {
      microfmt::format_to(out, " {} {:3}%  ", progress_bar(s.value, s.total, s.width), percent);
    } else {
      microfmt::format_to(out, " {:u} {:3}%  ", progress_bar(s.value, s.total, s.width), percent);
    }
  }
  MICROFMT_NOINLINE static void amount(const sink &out, std::uint64_t v, progress_unit unit) noexcept {
    unit == progress_unit::bytes ? microfmt::format_to(out, "{:.1}", auto_bytes(v)) : microfmt::format_to(out, "{}", v);
  }
  /** @brief Whole seconds, so that the text does not flicker. */
  MICROFMT_NOINLINE static void time(const sink &out, reloco::duration d) noexcept {
    microfmt::format_to(out, "{}", human_duration(reloco::duration::from_secs(d.as_secs())));
  }
};

#if RELOCO_DETAIL_INSTANT_HAS_NOW
/** @brief See the file comment. The area and the label are borrowed. */
template <typename Area, typename Mutex = reloco::mutex> class progress_line {
public:
  progress_line(const Area &area RELOCO_LIFETIMEBOUND, std::size_t line,
                microfmt::string_view label RELOCO_LIFETIMEBOUND, std::uint64_t total = 0,
                progress_unit unit = progress_unit::items, bool ascii = false) noexcept
      : area_(area), label_(label), line_(line), total_(total), unit_(unit), ascii_(ascii) {
    draw();
  }
  progress_line(const progress_line &) = delete;
  progress_line &operator=(const progress_line &) = delete;
  /** @brief Takes the line away, unless `finish` did. */
  ~progress_line() {
    if (!finished_.load(std::memory_order_relaxed)) {
      area_.clear(line_);
    }
  }

  /** @brief @p n more are done. */
  void advance(std::uint64_t n = 1) const noexcept {
    value_.fetch_add(n, std::memory_order_relaxed);
    if (area_.due()) {
      draw();
    }
  }
  void set(std::uint64_t value) const noexcept {
    value_.store(value, std::memory_order_relaxed);
    if (area_.due()) {
      draw();
    }
  }
  void set_total(std::uint64_t total) const noexcept { total_.store(total, std::memory_order_relaxed); }
  [[nodiscard]] std::uint64_t value() const noexcept { return value_.load(std::memory_order_relaxed); }

  /** @brief How it stands. */
  [[nodiscard]] progress_state state() const noexcept RELOCO_LIFETIMEBOUND {
    progress_state s;
    s.label = label_;
    s.value = value();
    s.total = total_.load(std::memory_order_relaxed);
    s.unit = unit_;
    s.elapsed = start_.elapsed();
    auto meter = meter_.lock();
    meter.get_mut().update(s.elapsed, s.value);
    s.per_second = meter->per_second();
    return s;
  }
  /** @brief Makes the line anew, for one whose value has not changed for a while. */
  void draw() const noexcept {
    if (finished_.load(std::memory_order_relaxed)) {
      return;
    }
    const progress_state s = state();
    area_.set(line_, ascii_ ? microfmt::string_view("{:a}") : microfmt::string_view("{}"), s);
  }
  /** @brief Takes the line away, and prints what was done above the area. */
  void finish() const noexcept {
    if (finished_.exchange(true, std::memory_order_relaxed)) {
      return;
    }
    area_.clear(line_);
    const reloco::duration took = start_.elapsed();
    const auto ms = static_cast<std::uint64_t>(took.as_millis());
    progress_meter whole;
    whole.update(took, value());
    const microfmt::string_view format = ms >= 100 ? "{}: {} in {} ({}/s)" : "{}: {} in {}";
    if (unit_ == progress_unit::bytes) {
      area_.print(format, label_, auto_bytes(value()), human_duration(took), auto_bytes(whole.per_second()));
    } else {
      area_.print(format, label_, value(), human_duration(took), whole.per_second());
    }
  }

private:
  const Area &area_;
  microfmt::string_view label_;
  std::size_t line_;
  mutable std::atomic<std::uint64_t> value_{0};
  mutable std::atomic<std::uint64_t> total_;
  mutable std::atomic<bool> finished_{false};
  progress_unit unit_;
  bool ascii_;
  reloco::instant start_{reloco::instant::now()};
  reloco::guarded_mutex<progress_meter, Mutex> meter_{};
};
#endif

} // namespace microfmt
