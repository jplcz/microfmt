// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file reloco_histogram.hpp
 * @brief Formatter for `reloco::histogram`: its percentiles, or a chart.
 *
 * | Spec | Output |
 * |---|---|
 * | `{}` | `n=1200 min=3 p50=120 p90=310 p99=950 p99.9=1983 max=2047` |
 * | `{:d}` | the values as times, for a histogram of durations: `n=1200 min=3 us p50=1.2 ms ...` |
 * | `{:b}` | a line and a bar for each power of two that has values; `{:bN}`: bars of up to N cells (40) |
 *
 * `d` and `b` can be combined. Other threads may go on recording; the parts are then from slightly different moments.
 */

#include "../microfmt.hpp"
#include "human.hpp"
#include "text_graphics.hpp"

#include <reloco/histogram.hpp>

#include <cstddef>
#include <cstdint>

namespace microfmt {

template <unsigned Precision, unsigned Bits, typename Count>
struct formatter<reloco::histogram<Precision, Bits, Count>> {
  bool durations{false};
  bool bars{false};
  std::uint32_t width{0};

  constexpr void parse(format_parse_context &ctx) noexcept {
    for (char c = ctx.front(); c != '\0' && c != '}'; c = ctx.front()) {
      if (c == 'd') {
        durations = true;
      } else if (c == 'b') {
        bars = true;
      } else if (c >= '0' && c <= '9') {
        width = width * 10U + static_cast<std::uint32_t>(c - '0');
        width = width > 200U ? 200U : width;
      } else {
        return;
      }
      ctx.consume();
    }
  }

  void format(const reloco::histogram<Precision, Bits, Count> &h, const sink &out) const noexcept {
    if (bars) {
      chart(h, out);
      return;
    }
    out.write("n=");
    number(h.count(), out);
    struct part {
      microfmt::string_view name;
      std::uint32_t numerator;
      std::uint32_t denominator;
    };
    static constexpr reloco::array<part, 6> parts{
        {{"min", 0, 1}, {"p50", 1, 2}, {"p90", 9, 10}, {"p99", 99, 100}, {"p99.9", 999, 1000}, {"max", 1, 1}}};
    for (const part &p : parts) {
      if (const auto v = h.quantile(p.numerator, p.denominator)) {
        out.put(' ');
        out.write(p.name);
        out.put('=');
        value(*v, out);
      }
    }
  }

private:
  static MICROFMT_NOINLINE void number(std::uint64_t v, const sink &out) noexcept { microfmt::format_to(out, "{}", v); }
  MICROFMT_NOINLINE void value(std::uint64_t v, const sink &out) const noexcept {
    if (durations) {
      microfmt::format_to(out, "{}", human_duration(reloco::duration::from_nanos(v)));
    } else {
      number(v, out);
    }
  }
  // Class k holds the values with k significant bits: 0, 1, 2 to 3, 4 to 7, ...
  [[nodiscard]] static std::size_t class_of(std::uint64_t v) noexcept {
    std::size_t bits = 0;
    for (; v != 0; v >>= 1U) {
      ++bits;
    }
    return bits;
  }
  // Calls f(class, count) for every class from the first with values to the last. Buckets come smallest first, so one
  // running count is enough.
  template <typename F> static void for_each_class(const reloco::histogram<Precision, Bits, Count> &h, F &&f) noexcept {
    std::size_t current = 0;
    std::uint64_t count = 0;
    h.for_each_bucket([&current, &count, &f](const auto &b) noexcept {
      const std::size_t next = class_of(b.low);
      if (count != 0) {
        for (; current != next; ++current) {
          f(current, count);
          count = 0;
        }
      }
      current = next;
      count += b.count;
    });
    if (count != 0) {
      f(current, count);
    }
  }
  void chart(const reloco::histogram<Precision, Bits, Count> &h, const sink &out) const noexcept {
    std::uint64_t most = 0;
    for_each_class(h, [&most](std::size_t, std::uint64_t n) noexcept { most = n > most ? n : most; });
    for_each_class(h, [this, &most, &out](std::size_t c, std::uint64_t n) noexcept { bar(c, n, most, out); });
  }
  MICROFMT_NOINLINE void bar(std::size_t c, std::uint64_t n, std::uint64_t most, const sink &out) const noexcept {
    out.write(">= ");
    const std::uint64_t low = c == 0 ? 0 : std::uint64_t{1} << (c - 1);
    counting_sink length;
    value(low, length.as_sink());
    value(low, out);
    for (std::size_t i = length.count(); i < 13; ++i) {
      out.put(' ');
    }
    const std::uint32_t cells = width == 0 ? 40U : width;
    // More may have been counted since the longest was found.
    const std::uint64_t filled = detail::text_graphics::scale(n < most ? n : most, most, cells);
    detail::text_graphics::write_bar(out, filled * 8U, cells, false, ' ', false);
    out.put(' ');
    number(n, out);
    out.put('\n');
  }
};

} // namespace microfmt
