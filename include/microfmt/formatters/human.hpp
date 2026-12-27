// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file human.hpp
 * @brief Values for people to read: durations (`1h 02m 03s`), relative times (`3 min ago`), ordinals (`22nd`),
 * plurals (`3 files`) and compact counts (`1.2k`). Integer arithmetic only (no floating point needed).
 *
 * | Expression | Output |
 * |---|---|
 * | `human_duration(duration::from_secs(3723))` | `1h 02m 03s` |
 * | `human_duration(duration::from_secs(183845))` | `2d 03h 04m` (`{:.2}`: `2d 03h`) |
 * | `human_duration(duration::from_micros(1500))` | `1.5 ms` |
 * | `time_ago(duration::from_secs(190))` | `3 min ago` |
 * | `time_until(duration::from_secs(7200))` | `in 2 h` |
 * | `relative_time(then, reloco::instant::now())` | `5 s ago`, or `in 5 s` for a later `then` |
 * | `ordinal(22)` | `22nd` |
 * | `plural(3, "file", "files")` | `3 files` (`{:w}`: `files`) |
 * | `compact(1234567)` | `1.2M` (`{:.2}`: `1.23M`) |
 */

#include "../microfmt.hpp"

#include <reloco/duration.hpp>
#include <reloco/instant.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace microfmt {

// ---- Durations --------------------------------------------------------------------------------------------------

/** @brief A duration for people to read (see `formatter<human_duration_view>`). */
struct MICROFMT_API_CLASS human_duration_view {
  reloco::duration value{};
};

[[nodiscard]] constexpr human_duration_view human_duration(reloco::duration d) noexcept {
  return human_duration_view{d};
}

/**
 * @brief From one minute up: days, hours, minutes and seconds from the largest non-zero one, at most 3 of them
 * (`{:.N}`: N), the ones after the first zero-padded: `1h 02m 03s`, `2d 03h 04m`, `5m 00s`. Below a minute: the
 * largest unit that fits, with one decimal when it is not zero: `12.5 s`, `250 ms`, `1.5 ms`, `17 us`,
 * `300 ns`, `0 s`. Digits are truncated, never rounded up.
 */
template <> struct formatter<human_duration_view> {
  uint8_t max_units{3};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('.')) {
      ctx.consume();
      const char c = ctx.consume();
      if (c >= '1' && c <= '4') {
        max_units = static_cast<uint8_t>(c - '0');
      }
    }
  }

  // In functions of their own, so that the frame of format stays small.
  MICROFMT_NOINLINE static void print_value(uint64_t whole, uint64_t tenths, microfmt::string_view unit,
                                            const sink &out) noexcept {
    microfmt::format_to(out, "{}", whole);
    if (tenths != 0) {
      out.put('.');
      out.put(static_cast<char>('0' + tenths));
    }
    out.put(' ');
    out.write(unit);
  }
  MICROFMT_NOINLINE static void print_part(uint64_t value, bool first, char unit, const sink &out) noexcept {
    if (!first) {
      out.put(' ');
      if (value < 10) {
        out.put('0');
      }
    }
    microfmt::format_to(out, "{}", value);
    out.put(unit);
  }

  void format(const human_duration_view &v, const sink &out) const noexcept {
    const uint64_t secs = v.value.as_secs();
    if (secs < 60) {
      const uint64_t ns = v.value.as_nanos();
      if (ns == 0) {
        out.write("0 s");
        return;
      }
      struct unit {
        uint64_t size;
        microfmt::string_view name;
      };
      static constexpr reloco::array<unit, 4> units{unit{1'000'000'000U, "s"}, unit{1'000'000U, "ms"},
                                                    unit{1'000U, "us"}, unit{1U, "ns"}};
      for (const unit &u : units) {
        if (ns >= u.size || u.size == 1) {
          print_value(ns / u.size, (ns % u.size) * 10U / u.size, u.name, out);
          return;
        }
      }
      return;
    }
    const reloco::array<uint64_t, 4> parts{secs / 86400U, (secs / 3600U) % 24U, (secs / 60U) % 60U, secs % 60U};
    constexpr microfmt::string_view names = "dhms";
    std::size_t first = 0;
    while (parts[first] == 0) {
      ++first; // stops at minutes at the latest: secs >= 60
    }
    for (std::size_t i = first; i < parts.size() && i < first + max_units; ++i) {
      print_part(parts[i], i == first, names[i], out);
    }
  }
};

// ---- Relative times ---------------------------------------------------------------------------------------------

/** @brief A time relative to now (see `formatter<relative_time_view>`). */
struct MICROFMT_API_CLASS relative_time_view {
  reloco::duration distance{};
  bool future{false};
};

/** @brief @p elapsed ago: `3 min ago`. */
[[nodiscard]] constexpr relative_time_view time_ago(reloco::duration elapsed) noexcept { return {elapsed, false}; }
/** @brief @p remaining from now: `in 2 h`. */
[[nodiscard]] constexpr relative_time_view time_until(reloco::duration remaining) noexcept { return {remaining, true}; }
/** @brief @p then seen from @p now: `5 s ago`, or `in 5 s` when @p then is later. */
[[nodiscard]] inline relative_time_view relative_time(const reloco::instant &then,
                                                      const reloco::instant &now) noexcept {
  const reloco::duration ahead = then.duration_since(now); // zero unless `then` is later (it saturates)
  return ahead.is_zero() ? relative_time_view{now.duration_since(then), false} : relative_time_view{ahead, true};
}

/** @brief One unit, truncated: `5 s ago`, `3 min ago`, `2 h ago`, `4 d ago`, `in 2 h`; below a second: `just now`
 * / `now`. */
template <> struct formatter<relative_time_view> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const relative_time_view &v, const sink &out) const noexcept {
    const uint64_t secs = v.distance.as_secs();
    if (secs == 0) {
      out.write(v.future ? "now" : "just now");
      return;
    }
    uint64_t amount = secs;
    microfmt::string_view unit = "s";
    if (secs >= 86400U) {
      amount = secs / 86400U;
      unit = "d";
    } else if (secs >= 3600U) {
      amount = secs / 3600U;
      unit = "h";
    } else if (secs >= 60U) {
      amount = secs / 60U;
      unit = "min";
    }
    if (v.future) {
      microfmt::format_to(out, "in {} {}", amount, unit);
    } else {
      microfmt::format_to(out, "{} {} ago", amount, unit);
    }
  }
};

namespace detail::human {

/** @brief |@p v| as an unsigned number, for every value including the most negative. */
template <typename T> [[nodiscard]] constexpr uint64_t magnitude(T v) noexcept {
  if constexpr (std::is_signed_v<T>) {
    return v < 0 ? 0U - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
  } else {
    return static_cast<uint64_t>(v);
  }
}

template <typename T> [[nodiscard]] constexpr bool negative(T v) noexcept {
  if constexpr (std::is_signed_v<T>) {
    return v < 0;
  } else {
    return false;
  }
}

} // namespace detail::human

// ---- Ordinals ---------------------------------------------------------------------------------------------------

template <typename T> struct ordinal_view {
  T value{};
};

/** @brief @p n with its English ordinal suffix: `1st`, `2nd`, `3rd`, `4th`, `11th`, `22nd`, `113th`. */
template <typename T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0>
[[nodiscard]] constexpr ordinal_view<T> ordinal(T n) noexcept {
  return ordinal_view<T>{n};
}

template <typename T> struct formatter<ordinal_view<T>> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const ordinal_view<T> &v, const sink &out) const noexcept {
    const uint64_t n = detail::human::magnitude(v.value);
    microfmt::string_view suffix = "th";
    if (n % 100U < 11U || n % 100U > 13U) {
      switch (n % 10U) {
      case 1:
        suffix = "st";
        break;
      case 2:
        suffix = "nd";
        break;
      case 3:
        suffix = "rd";
        break;
      default:
        break;
      }
    }
    microfmt::format_to(out, "{}{}", v.value, suffix);
  }
};

// ---- Plurals ----------------------------------------------------------------------------------------------------

template <typename T> struct plural_view {
  T count{};
  microfmt::string_view singular;
  microfmt::string_view plural;
};

/** @brief @p count and the word that goes with it: `1 file`, `0 files`, `3 files`. */
template <typename T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0>
[[nodiscard]] constexpr plural_view<T> plural(T count, microfmt::string_view singular RELOCO_LIFETIMEBOUND,
                                              microfmt::string_view plural_form RELOCO_LIFETIMEBOUND) noexcept {
  return plural_view<T>{count, singular, plural_form};
}

/** @brief `3 files`; `{:w}`: the word alone (`files`). One (and minus one) takes the singular. */
template <typename T> struct formatter<plural_view<T>> {
  bool word_only{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('w')) {
      ctx.consume();
      word_only = true;
    }
  }

  void format(const plural_view<T> &v, const sink &out) const noexcept {
    const microfmt::string_view word = detail::human::magnitude(v.count) == 1U ? v.singular : v.plural;
    if (word_only) {
      out.write(word);
    } else {
      microfmt::format_to(out, "{} {}", v.count, word);
    }
  }
};

// ---- Compact counts ---------------------------------------------------------------------------------------------

template <typename T> struct compact_view {
  T value{};
};

/** @brief A count with a metric suffix: `999`, `1.2k`, `3.4M`, `-5.0G` (see `formatter<compact_view>`). */
template <typename T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0>
[[nodiscard]] constexpr compact_view<T> compact(T value) noexcept {
  return compact_view<T>{value};
}

/**
 * @brief Below 1000, the number itself; from there, one decimal (`{:.N}`: N from 0 to 3) and `k`, `M`, `G`,
 * `T`, `P` or `E`, rounded half up (`999950` is `1.0M`, not `1000.0k`).
 */
template <typename T> struct formatter<compact_view<T>> {
  uint8_t decimals{1};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('.')) {
      ctx.consume();
      const char c = ctx.consume();
      if (c >= '0' && c <= '3') {
        decimals = static_cast<uint8_t>(c - '0');
      }
    }
  }

  void format(const compact_view<T> &v, const sink &out) const noexcept {
    const uint64_t n = detail::human::magnitude(v.value);
    if (detail::human::negative(v.value)) {
      out.put('-');
    }
    if (n < 1000U) {
      microfmt::format_to(out, "{}", n);
      return;
    }
    constexpr microfmt::string_view suffixes = "kMGTPE";
    uint64_t unit = 1000U;
    std::size_t k = 0;
    while (k + 1 < suffixes.size() && n / 1000U >= unit) {
      unit *= 1000U;
      ++k;
    }
    uint64_t scale = 1;
    for (uint8_t i = 0; i < decimals; ++i) {
      scale *= 10U;
    }
    for (;;) {
      // unit is a power of 1000 >= 1000 and scale <= 1000, so `unit / scale` is exact.
      const uint64_t step = unit / scale;
      uint64_t whole = n / unit;
      uint64_t fraction = (n % unit + step / 2U) / step;
      if (fraction == scale) {
        ++whole;
        fraction = 0;
      }
      if (whole >= 1000U && k + 1 < suffixes.size()) {
        unit *= 1000U;
        ++k;
        continue;
      }
      const microfmt::string_view suffix = suffixes.substr(k, 1);
      switch (decimals) {
      case 0:
        microfmt::format_to(out, "{}{}", whole, suffix);
        break;
      case 1:
        microfmt::format_to(out, "{}.{:01}{}", whole, fraction, suffix);
        break;
      case 2:
        microfmt::format_to(out, "{}.{:02}{}", whole, fraction, suffix);
        break;
      default:
        microfmt::format_to(out, "{}.{:03}{}", whole, fraction, suffix);
        break;
      }
      return;
    }
  }
};

} // namespace microfmt
