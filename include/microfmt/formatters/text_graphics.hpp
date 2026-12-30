// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file text_graphics.hpp
 * @brief Small charts in text: progress bars, sparklines and horizontal bar charts, in ASCII (any terminal, a
 * UART) or Unicode block characters (finer steps).
 *
 * @code
 * format("{}", progress_bar(52, 100));          // [##########----------]
 * format("{:30p}", progress_bar(52, 100));      // [###############---------------] 52%
 * format("{:10u}", progress_bar(52, 100));      // █████▏░░░░  (eighths of a cell)
 * format("{}", sparkline(samples.as_span()));   // ▁▂▅█▃▁   ({:a}: ASCII, " .:-=+*#%@")
 * format("{:20}", bar_chart(labels.as_span(), counts.as_span()));
 * // rx      ##################### 120
 * // tx      ######                 35
 * // errors                          0
 * @endcode
 *
 * Specs: a number is the width in cells; `a` is ASCII and `u` Unicode; `p` adds the percentage to a progress
 * bar. Progress bars and bar charts default to ASCII, sparklines to Unicode (ASCII sparklines are coarse).
 * Scaling is integer arithmetic (floating-point samples, only with `RELOCO_ENABLE_FLOAT`, aside), rounds down, and
 * never overflows. Nothing is buffered: each chart is written as it is computed.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace microfmt {

namespace detail::text_graphics {

/** @brief The largest width a spec may ask for. */
constexpr uint32_t max_width = 512;

/** @brief Width digits and style letters from a spec. */
struct chart_spec {
  uint32_t width;
  bool unicode;
  bool percent{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    bool has_width = false;
    uint32_t w = 0;
    for (char c = ctx.front(); c != '\0' && c != '}'; c = ctx.front()) {
      if (c >= '0' && c <= '9') {
        w = w * 10U + static_cast<uint32_t>(c - '0');
        if (w > max_width) {
          w = max_width;
        }
        has_width = true;
      } else if (c == 'a') {
        unicode = false;
      } else if (c == 'u') {
        unicode = true;
      } else if (c == 'p') {
        percent = true;
      } else {
        break;
      }
      ctx.consume();
    }
    if (has_width) {
      width = w;
    }
  }
};

/** @brief floor(@p value * @p units / @p total), for @p value <= @p total, without overflow. */
[[nodiscard]] constexpr uint64_t scale(uint64_t value, uint64_t total, uint64_t units) noexcept {
  if (total == 0) {
    return 0;
  }
  if (value >= total) {
    return units;
  }
  // Drop low bits until value * units fits (units <= 8 * max_width < 2^13): what is lost is below one unit.
  while (total > (std::numeric_limits<uint64_t>::max)() / units) {
    value >>= 1U;
    total >>= 1U;
  }
  return value * units / total;
}

/** @brief Writes U+25xx (block elements) as UTF-8: `E2 96 xx`. */
inline void write_block(const sink &out, uint8_t low) noexcept {
  reloco::array<char, 3> utf8{static_cast<char>(0xE2), static_cast<char>(0x96), static_cast<char>(low)};
  out.write(microfmt::string_view(utf8.data(), utf8.size()));
}

constexpr uint8_t full_block = 0x88;  // █ U+2588
constexpr uint8_t light_shade = 0x91; // ░ U+2591

/** @brief A bar of @p width cells, @p filled_eighths / 8 of them filled. Empty cells are @p ascii_empty, or
 * with @p unicode a light shade (`track`) or a space. */
inline void write_bar(const sink &out, uint64_t filled_eighths, uint32_t width, bool unicode, char ascii_empty,
                      bool track) noexcept {
  const uint64_t full = filled_eighths / 8U;
  const uint64_t part = filled_eighths % 8U;
  for (uint32_t i = 0; i < width; ++i) {
    if (i < full) {
      unicode ? write_block(out, full_block) : out.put('#');
    } else if (i == full && part != 0 && unicode) {
      write_block(out, static_cast<uint8_t>(0x90U - part)); // ▏ (1/8) U+258F down to ▉ (7/8) U+2589
    } else {
      if (unicode && track) {
        write_block(out, light_shade);
      } else {
        out.put(unicode ? ' ' : ascii_empty);
      }
    }
  }
}

/** @brief A value as an offset from @p low, for any integral type (signed differences wrap correctly). */
template <typename T> [[nodiscard]] constexpr uint64_t offset(T v, T low) noexcept {
  return static_cast<uint64_t>(v) - static_cast<uint64_t>(low);
}

/** @brief Characters a label takes on screen: UTF-8 code points. */
[[nodiscard]] constexpr std::size_t columns(microfmt::string_view text) noexcept {
  std::size_t n = 0;
  for (const char c : text) {
    n += (static_cast<unsigned char>(c) & 0xC0U) != 0x80U ? 1U : 0U;
  }
  return n;
}

} // namespace detail::text_graphics

// ---- Progress bars ----------------------------------------------------------------------------------------------

struct MICROFMT_API_CLASS progress_bar_view {
  uint64_t value{0};
  uint64_t total{0};
  uint32_t width{20};
};

/** @brief @p value of @p total as a bar of @p width cells (a value past the total fills it). */
template <typename T, typename U, std::enable_if_t<std::is_integral_v<T> && std::is_integral_v<U>, int> = 0>
[[nodiscard]] constexpr progress_bar_view progress_bar(T value, U total, uint32_t width = 20) noexcept {
  const auto clamp = [](auto v) noexcept -> uint64_t {
    if constexpr (std::is_signed_v<decltype(v)>) {
      return v < 0 ? 0U : static_cast<uint64_t>(v);
    } else {
      return static_cast<uint64_t>(v);
    }
  };
  return progress_bar_view{clamp(value), clamp(total), width};
}

/** @brief `[#####-----]` (ASCII, the default) or `█████▌░░░░` (`u`); `p` adds ` 52%`; a number sets the width. */
template <> struct formatter<progress_bar_view> {
  detail::text_graphics::chart_spec spec{0, false};

  constexpr void parse(format_parse_context &ctx) noexcept { spec.parse(ctx); }

  void format(const progress_bar_view &v, const sink &out) const noexcept {
    namespace tg = detail::text_graphics;
    const uint32_t width = spec.width != 0 ? spec.width : (v.width < tg::max_width ? v.width : tg::max_width);
    const uint64_t eighths = tg::scale(v.value, v.total, uint64_t{width} * 8U);
    if (!spec.unicode) {
      out.put('[');
    }
    tg::write_bar(out, spec.unicode ? eighths : eighths / 8U * 8U, width, spec.unicode, '-', true);
    if (!spec.unicode) {
      out.put(']');
    }
    if (spec.percent) {
      microfmt::format_to(out, " {}%", tg::scale(v.value, v.total, 100U));
    }
  }
};

// ---- Sparklines -------------------------------------------------------------------------------------------------

template <typename T> struct sparkline_view {
  span<const T> values;
};

/** @brief @p values as one character each, scaled from their minimum to their maximum. */
template <typename T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
[[nodiscard]] constexpr sparkline_view<T> sparkline(span<const T> values RELOCO_LIFETIMEBOUND) noexcept {
  return sparkline_view<T>{values};
}
template <typename T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
[[nodiscard]] constexpr sparkline_view<T> sparkline(span<T> values RELOCO_LIFETIMEBOUND) noexcept {
  return sparkline_view<T>{span<const T>(values.data(), values.size())};
}

/** @brief `▁▂▅█▃` (8 levels, the default) or `{:a}` ` .:-=+*#%@` (10 levels). All-equal values sit on the
 * lowest level. */
template <typename T> struct formatter<sparkline_view<T>> {
  detail::text_graphics::chart_spec spec{0, true};

  constexpr void parse(format_parse_context &ctx) noexcept { spec.parse(ctx); }

  void format(const sparkline_view<T> &v, const sink &out) const noexcept {
    if (v.values.empty()) {
      return;
    }
    T low = v.values[0];
    T high = v.values[0];
    for (const T x : v.values) {
      low = x < low ? x : low;
      high = x > high ? x : high;
    }
    constexpr microfmt::string_view ramp = " .:-=+*#%@";
    const uint64_t levels = spec.unicode ? 8U : ramp.size();
    for (const T x : v.values) {
      uint64_t level = 0;
#ifdef RELOCO_ENABLE_FLOAT
      if constexpr (std::is_floating_point_v<T>) {
        if (high > low) {
          level = static_cast<uint64_t>((x - low) / (high - low) * static_cast<T>(levels - 1U));
        }
      } else
#endif
      {
        const uint64_t range = detail::text_graphics::offset(high, low);
        if (range != 0) {
          // floor(offset * (levels - 1) / range), with the last level reached only by the maximum.
          level = detail::text_graphics::scale(detail::text_graphics::offset(x, low), range, levels - 1U);
        }
      }
      level = level < levels ? level : levels - 1U;
      if (spec.unicode) {
        detail::text_graphics::write_block(out, static_cast<uint8_t>(0x81U + level)); // ▁ U+2581 .. █ U+2588
      } else {
        out.write(ramp.substr(static_cast<std::size_t>(level), 1));
      }
    }
  }
};

// ---- Bar charts -------------------------------------------------------------------------------------------------

template <typename T> struct bar_chart_view {
  span<const microfmt::string_view> labels;
  span<const T> values;
};

/**
 * @brief One line per value: its label, a bar scaled to the largest value, and the value. Labels and values
 * pair up by position (the shorter span sets the number of lines); negative values draw no bar.
 */
template <typename T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0>
[[nodiscard]] constexpr bar_chart_view<T> bar_chart(span<const microfmt::string_view> labels RELOCO_LIFETIMEBOUND,
                                                    span<const T> values RELOCO_LIFETIMEBOUND) noexcept {
  return bar_chart_view<T>{labels, values};
}
template <typename T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0>
[[nodiscard]] constexpr bar_chart_view<T> bar_chart(span<microfmt::string_view> labels RELOCO_LIFETIMEBOUND,
                                                    span<T> values RELOCO_LIFETIMEBOUND) noexcept {
  return bar_chart_view<T>{span<const microfmt::string_view>(labels.data(), labels.size()),
                           span<const T>(values.data(), values.size())};
}

/** @brief Bars 20 cells wide by default (a number sets the width); ASCII `#` by default, `u` for Unicode
 * blocks. Lines end with `\n` except the last. */
template <typename T> struct formatter<bar_chart_view<T>> {
  detail::text_graphics::chart_spec spec{20, false};

  constexpr void parse(format_parse_context &ctx) noexcept { spec.parse(ctx); }

  void format(const bar_chart_view<T> &v, const sink &out) const noexcept {
    namespace tg = detail::text_graphics;
    const std::size_t lines = v.labels.size() < v.values.size() ? v.labels.size() : v.values.size();
    std::size_t label_width = 0;
    uint64_t high = 0;
    for (std::size_t i = 0; i < lines; ++i) {
      const std::size_t w = tg::columns(v.labels[i]);
      label_width = w > label_width ? w : label_width;
      const uint64_t x = v.values[i] > 0 ? static_cast<uint64_t>(v.values[i]) : 0U;
      high = x > high ? x : high;
    }
    for (std::size_t i = 0; i < lines; ++i) {
      if (i != 0) {
        out.put('\n');
      }
      out.write(v.labels[i]);
      for (std::size_t pad = tg::columns(v.labels[i]); pad < label_width; ++pad) {
        out.put(' ');
      }
      out.put(' ');
      const uint64_t x = v.values[i] > 0 ? static_cast<uint64_t>(v.values[i]) : 0U;
      const uint64_t eighths = tg::scale(x, high, uint64_t{spec.width} * 8U);
      tg::write_bar(out, spec.unicode ? eighths : eighths / 8U * 8U, spec.width, spec.unicode, ' ', false);
      microfmt::format_to(out, " {}", v.values[i]);
    }
  }
};

} // namespace microfmt
