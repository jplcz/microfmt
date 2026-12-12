// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file engineering.hpp
 * @brief Floating-point values with SI prefixes (`4.70 kΩ`, `10.00 µF`) or in engineering notation (`4.70e3`).
 *
 * Both pick the power of 1000 that leaves a mantissa in [1, 1000), including the small prefixes `m`, `µ`, `n`,
 * `p` that `units.hpp`'s integer-only `auto_si` lacks, and round the mantissa to `precision` decimal places; a
 * mantissa that would round to 1000 moves to the next prefix (`999.996` -> `1.00 k`, not `1000.00`). The SI
 * prefixes span quecto (1e-30) to quetta (1e30); `eng` switches to scientific notation outside that range.
 * Formatting goes through the same `snprintf` path as `formatter<double>` (see `floating.hpp`).
 */

#include "../microfmt.hpp"
#include "floating.hpp"
#include <cstdint>
#include <limits>
#include <type_traits>

namespace microfmt {

/** @brief A value with an SI prefix and unit; see `si`. */
struct RELOCO_POINTER si_view {
  double value{0};
  microfmt::string_view unit{};
  uint8_t precision{2};    ///< Decimal places of the mantissa (at most 15).
  bool ascii_micro{false}; ///< Write micro as `u` instead of `µ` (U+00B5, two UTF-8 bytes).
};

/**
 * @brief Writes @p value scaled to an SI prefix, then @p unit: `si(4700.0, "Ω")` -> `4.70 kΩ`,
 * `si(0.0000033, "F")` -> `3.30 µF`, `si(12.5, "V", 1)` -> `12.5 V`. In the format string `{:.N}` sets the
 * precision and `{:a}` writes micro as `u`.
 * @details With no unit and no prefix nothing follows the number. NaN and infinities are written as
 * `formatter<double>` writes them, followed by the unit.
 */
template <typename T, std::enable_if_t<std::is_floating_point_v<T>, int> = 0>
[[nodiscard]] constexpr si_view si(T value, microfmt::string_view unit RELOCO_LIFETIMEBOUND = {},
                                   uint8_t precision = 2) noexcept {
  return si_view{static_cast<double>(value), unit, precision, false};
}

/** @brief A value in engineering notation; see `eng`. */
struct eng_view {
  double value{0};
  uint8_t precision{2};
};

/**
 * @brief Writes @p value in engineering notation, a mantissa in [1, 1000) and a power of ten that is a multiple of
 * three: `eng(4700.0)` -> `4.70e3`, `eng(-0.000047)` -> `-47.00e-6`, `eng(1.5)` -> `1.50e0`. `{:.N}` sets the
 * precision.
 */
template <typename T, std::enable_if_t<std::is_floating_point_v<T>, int> = 0>
[[nodiscard]] constexpr eng_view eng(T value, uint8_t precision = 2) noexcept {
  return eng_view{static_cast<double>(value), precision};
}

namespace detail {

struct engineering_scaled {
  double mantissa; ///< Signed.
  int exponent3;   ///< The power of 1000, -10..10.
  bool in_range;   ///< False when |value| is outside [1e-30, 1e33) (and not zero): mantissa is the value.
};

inline constexpr reloco::array<double, 11> powers_of_1000 = {1.0,  1e3,  1e6,  1e9,  1e12, 1e15,
                                                             1e18, 1e21, 1e24, 1e27, 1e30};

constexpr bool is_finite_double(double v) noexcept {
  return v == v && v <= std::numeric_limits<double>::max() && v >= -std::numeric_limits<double>::max();
}

constexpr double scale_by_1000(double magnitude, int exponent3) noexcept {
  return exponent3 >= 0 ? magnitude / powers_of_1000[static_cast<std::size_t>(exponent3)]
                        : magnitude * powers_of_1000[static_cast<std::size_t>(-exponent3)];
}

/** @brief Splits finite @p value into mantissa and power of 1000, with the rounding carry described above. */
constexpr engineering_scaled scale_engineering(double value, uint8_t precision) noexcept {
  const bool negative = value < 0;
  const double magnitude = negative ? -value : value;
  if (magnitude == 0) {
    return {value, 0, true};
  }
  if (magnitude < 1e-30 || magnitude >= 1e33) {
    return {value, 0, false};
  }
  int k = 0;
  while (k < 10 && magnitude >= powers_of_1000[static_cast<std::size_t>(k + 1)]) {
    ++k;
  }
  while (k > -10 && scale_by_1000(magnitude, k) < 1.0) {
    --k;
  }
  double mantissa = scale_by_1000(magnitude, k);
  // The largest mantissa that does not round up to 1000 at this precision.
  double half_ulp = 0.5;
  for (uint8_t i = 0; i < precision; ++i) {
    half_ulp /= 10;
  }
  if (mantissa >= 1000.0 - half_ulp && k < 10) {
    ++k;
    mantissa = scale_by_1000(magnitude, k);
  }
  return {negative ? -mantissa : mantissa, k, true};
}

// floating-point output goes through the printf-backed float formatter of floating.hpp.
RELOCO_BEGIN_UNSAFE_CODE
inline void write_fixed(const sink &out, double value, uint8_t precision) noexcept {
  parsed_float_spec spec{};
  spec.type = 'f';
  spec.precision = precision > 15 ? 15 : precision;
  RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;
  format_float_via_printf<double>(value, spec, out);
  RELOCO_END_UNSAFE_BUFFER_USAGE;
}

inline void write_general(const sink &out, double value, char type, int precision) noexcept {
  parsed_float_spec spec{};
  spec.type = type;
  spec.precision = precision;
  RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;
  format_float_via_printf<double>(value, spec, out);
  RELOCO_END_UNSAFE_BUFFER_USAGE;
}
RELOCO_END_UNSAFE_CODE

/** @brief Reads `.N` (precision, capped at 15) and, when @p allow_ascii, the `a` flag from a format spec. */
struct engineering_spec {
  int precision{-1};
  bool ascii_micro{false};

  constexpr void parse(microfmt::string_view spec, bool allow_ascii) noexcept {
    for (std::size_t i = 0; i < spec.size(); ++i) {
      if (spec[i] == 'a' && allow_ascii) {
        ascii_micro = true;
      } else if (spec[i] == '.') {
        int value = 0;
        bool any = false;
        while (i + 1 < spec.size() && spec[i + 1] >= '0' && spec[i + 1] <= '9') {
          value = value * 10 + (spec[i + 1] - '0');
          value = value > 15 ? 15 : value;
          any = true;
          ++i;
        }
        if (any) {
          precision = value;
        }
      }
    }
  }
};

} // namespace detail

template <> struct formatter<si_view> {
  detail::engineering_spec spec_{};

  constexpr void parse(format_parse_context &ctx) noexcept { spec_.parse(ctx.spec(), true); }

  void format(const si_view &v, const sink &out) const noexcept {
    static constexpr reloco::array<microfmt::string_view, 21> prefixes = {
        "q", "r", "y", "z", "a", "f", "p", "n", "\xC2\xB5", "m", "", "k", "M", "G", "T", "P", "E", "Z", "Y", "R", "Q"};
    const auto precision =
        static_cast<uint8_t>(spec_.precision >= 0 ? spec_.precision : (v.precision > 15 ? 15 : v.precision));
    microfmt::string_view prefix;
    if (!detail::is_finite_double(v.value)) {
      detail::write_general(out, v.value, 'g', -1);
    } else {
      const detail::engineering_scaled s = detail::scale_engineering(v.value, precision);
      if (s.in_range) {
        detail::write_fixed(out, s.mantissa, precision);
        prefix = (s.exponent3 == -2 && (v.ascii_micro || spec_.ascii_micro))
                     ? microfmt::string_view("u")
                     : prefixes[static_cast<std::size_t>(s.exponent3 + 10)];
      } else {
        detail::write_general(out, v.value, 'e', precision);
      }
    }
    if (!prefix.empty() || !v.unit.empty()) {
      out.put(' ');
      out.write(prefix);
      out.write(v.unit);
    }
  }
};

template <> struct formatter<eng_view> {
  detail::engineering_spec spec_{};

  constexpr void parse(format_parse_context &ctx) noexcept { spec_.parse(ctx.spec(), false); }

  void format(const eng_view &v, const sink &out) const noexcept {
    const auto precision =
        static_cast<uint8_t>(spec_.precision >= 0 ? spec_.precision : (v.precision > 15 ? 15 : v.precision));
    if (!detail::is_finite_double(v.value)) {
      detail::write_general(out, v.value, 'g', -1);
      return;
    }
    const detail::engineering_scaled s = detail::scale_engineering(v.value, precision);
    if (!s.in_range) {
      detail::write_general(out, v.value, 'e', precision);
      return;
    }
    detail::write_fixed(out, s.mantissa, precision);
    out.put('e');
    detail::format_signed(out, int64_t{s.exponent3} * 3);
  }
};

} // namespace microfmt
