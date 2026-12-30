// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file floating.hpp
 * @brief Floating-point formatting backed by printf-style specifiers, only with `RELOCO_ENABLE_FLOAT`. Without it
 * a `double` has no formatter. `reloco::fixed_point` needs neither: its formatter calculates with integers. */

#include "../microfmt.hpp"
#include <cstddef>
#ifdef RELOCO_ENABLE_FLOAT
#include <cstdio>
#endif
#include <reloco/array.hpp>
#include <reloco/int_ops.hpp>
#include <reloco/span.hpp>
#include <reloco/vector.hpp>
#include <string_view>
#include <type_traits>

namespace microfmt {

namespace detail {

/**
 * @brief Parsed floating-point format specifier state.
 */
struct MICROFMT_API_CLASS parsed_float_spec {
  /**
   * @brief Optional sign character: `'+'`, `' '` or `'\0'` (none).
   */
  char sign{'\0'}; // '+', ' ', or '\0'
  /**
   * @brief Alternate-form flag (`#`), forcing a decimal point to be printed.
   */
  bool alt_form{false}; // '#' (force decimal point)
  /**
   * @brief Zero-padding flag (`0`): pad with zeros after the sign up to @ref width.
   */
  bool zero_pad{false};
  /**
   * @brief Minimum field width (right-aligned), or `0` when not specified.
   */
  int width{0};
  /**
   * @brief Explicit precision, or `-1` when not specified.
   */
  int precision{-1}; // -1 if not specified
  /**
   * @brief Presentation type: `f`, `F`, `e`, `E`, `g`, `G`, `a` or `A`.
   */
  char type{'g'}; // 'f', 'F', 'e', 'E', 'g', 'G', 'a', 'A'
};

/**
 * @brief Parses a floating-point format specifier string.
 * @param spec Raw specifier text (e.g. `"+#.4e"`).
 * @return Parsed @ref parsed_float_spec describing the requested formatting.
 */
inline constexpr parsed_float_spec parse_float_spec(microfmt::string_view spec) noexcept {
  parsed_float_spec res{};
  if (spec.empty()) {
    return res;
  }

  size_t pos = 0;
  const size_t len = spec.size();

  // Sign option: ['+' | '-' | ' ']
  if (pos < len && (spec[pos] == '+' || spec[pos] == '-' || spec[pos] == ' ')) {
    if (spec[pos] != '-') {
      res.sign = spec[pos];
    }
    pos++;
  }

  // Alternate form: ['#']
  if (pos < len && spec[pos] == '#') {
    res.alt_form = true;
    pos++;
  }

  // Zero padding: ['0']
  if (pos < len && spec[pos] == '0') {
    res.zero_pad = true;
    pos++;
  }

  // Width: [width] (saturated so absurd values cannot overflow int)
  while (pos < len && spec[pos] >= '0' && spec[pos] <= '9') {
    if (res.width < 100000) {
      res.width = res.width * 10 + (spec[pos] - '0');
    }
    pos++;
  }

  // Precision: ['.' precision] (saturated like the width)
  if (pos < len && spec[pos] == '.') {
    pos++;
    res.precision = 0;
    while (pos < len && spec[pos] >= '0' && spec[pos] <= '9') {
      if (res.precision < 100000) {
        res.precision = res.precision * 10 + (spec[pos] - '0');
      }
      pos++;
    }
  }

  // Type presentation: [f|F|e|E|g|G|a|A]
  if (pos < len) {
    const char ch = spec[pos];
    if (ch == 'f' || ch == 'F' || ch == 'e' || ch == 'E' || ch == 'g' || ch == 'G' || ch == 'a' || ch == 'A') {
      res.type = ch;
    }
  }

  return res;
}

} // namespace detail

#ifdef RELOCO_ENABLE_FLOAT

namespace detail {

/**
 * @brief Builds a `printf`-style format string such as `%+#.*f` or `%*Lg`.
 * @tparam T Floating type (adds the `L` prefix for `long double`).
 * @param spec Parsed format specifier to translate.
 * @return The NUL-terminated format: a `%`, the flags, `*` for a width and `.*` for a precision (both passed as
 * `int` arguments), then the conversion. At most 10 bytes.
 */
template <typename T> inline reloco::array<char, 16> build_printf_float_format(const parsed_float_spec &spec) noexcept {
  reloco::array<char, 16> dest{};
  size_t idx = 0;
  dest[idx++] = '%';

  if (spec.sign != '\0') {
    dest[idx++] = spec.sign;
  }
  if (spec.alt_form) {
    dest[idx++] = '#';
  }
  if (spec.zero_pad) {
    dest[idx++] = '0';
  }
  if (spec.width > 0) {
    dest[idx++] = '*'; // dynamic width passed via argument
  }
  if (spec.precision >= 0) {
    dest[idx++] = '.';
    dest[idx++] = '*'; // dynamic precision passed via argument
  }

  if constexpr (std::is_same_v<T, long double>) {
    dest[idx++] = 'L';
  }

  dest[idx++] = spec.type;
  dest[idx] = '\0';
  return dest;
}

/** @brief Prints a text too long for the buffer on the stack, as with an extreme precision. */
template <typename Print>
MICROFMT_NOINLINE void print_long_float(const Print &print_float, size_t length, const sink &out) noexcept {
  reloco::vector<char> heap;
  const auto room = reloco::checked_add<size_t>(length, 1U);
  if (!room || !heap.try_resize(*room)) {
    return;
  }
  const reloco::span<char> text(heap);
  (void)print_float(text);
  out.write(microfmt::string_view::from_bytes(text.first(length)));
}

/**
 * @brief Formats a floating-point value via `snprintf` into the given sink.
 *
 * Falls back to a heap allocation only when the fixed stack buffer proves too
 * small for extreme precisions.
 *
 * @tparam T Floating type being formatted.
 * @param val The value to format.
 * @param spec Parsed format specifier.
 * @param out Destination sink.
 */
template <typename T>
inline void format_float_via_printf(T val, const parsed_float_spec &spec, const sink &out) noexcept {
  const reloco::array<char, 16> format = build_printf_float_format<T>(spec);
  // Writes at most dest.size() bytes (NUL included); returns the length the whole text needs.
  const auto print_float = [&spec, &format, &val](reloco::span<char> dest) noexcept -> int {
    RELOCO_UNSAFE("format is NUL-terminated and built by build_printf_float_format: a `*` width and a `.*` "
                  "precision are passed as int exactly when it holds them, then one T matching its conversion "
                  "(`L` for long double); snprintf writes at most dest.size() bytes into dest") {
      if (spec.width > 0 && spec.precision >= 0)
        return std::snprintf(dest.data(), dest.size(), format.data(), spec.width, spec.precision, val);
      if (spec.width > 0)
        return std::snprintf(dest.data(), dest.size(), format.data(), spec.width, val);
      if (spec.precision >= 0)
        return std::snprintf(dest.data(), dest.size(), format.data(), spec.precision, val);
      return std::snprintf(dest.data(), dest.size(), format.data(), val);
    }
  };

  reloco::array<char, 128> buf{};
  const int written = print_float(buf.as_span());
  if (written <= 0) {
    return;
  }
  const size_t length = static_cast<size_t>(written);
  if (length < buf.size()) {
    out.write(microfmt::string_view::from_bytes(buf.as_span().first(length)));
    return;
  }
  print_long_float(print_float, length, out);
}

} // namespace detail

// ============================================================================
// Formatter Specializations
// ============================================================================

/**
 * @brief Formatter for `float` values using printf-compatible presentation.
 */
template <> struct formatter<float> {
  /**
   * @brief Parsed state carried from @ref parse to @ref format.
   */
  detail::parsed_float_spec spec_{};

  /**
   * @brief Parses the floating-point format specifier.
   * @param ctx Format parse context exposing the specifier text.
   */
  constexpr void parse(format_parse_context &ctx) noexcept { spec_ = detail::parse_float_spec(ctx.spec()); }

  /**
   * @brief Renders a `float` value.
   * @param val Value to format.
   * @param out Destination sink.
   */
  void format(float val, const sink &out) const noexcept {
    // Promoted to double for standard %f / %g printf conversions

    detail::format_float_via_printf<double>(static_cast<double>(val), spec_, out);
  }
};

/**
 * @brief Formatter for `double` values using printf-compatible presentation.
 */
template <> struct formatter<double> {
  /**
   * @brief Parsed state carried from @ref parse to @ref format.
   */
  detail::parsed_float_spec spec_{};

  /**
   * @brief Parses the floating-point format specifier.
   * @param ctx Format parse context exposing the specifier text.
   */
  constexpr void parse(format_parse_context &ctx) noexcept { spec_ = detail::parse_float_spec(ctx.spec()); }

  /**
   * @brief Renders a `double` value.
   * @param val Value to format.
   * @param out Destination sink.
   */
  void format(double val, const sink &out) const noexcept { detail::format_float_via_printf<double>(val, spec_, out); }
};

/**
 * @brief Formatter for `long double` values using printf-compatible
 * presentation.
 */
template <> struct formatter<long double> {
  /**
   * @brief Parsed state carried from @ref parse to @ref format.
   */
  detail::parsed_float_spec spec_{};

  /**
   * @brief Parses the floating-point format specifier.
   * @param ctx Format parse context exposing the specifier text.
   */
  constexpr void parse(format_parse_context &ctx) noexcept { spec_ = detail::parse_float_spec(ctx.spec()); }

  /**
   * @brief Renders a `long double` value.
   * @param val Value to format.
   * @param out Destination sink.
   */
  void format(long double val, const sink &out) const noexcept {

    detail::format_float_via_printf<long double>(val, spec_, out);
  }
};

#endif // RELOCO_ENABLE_FLOAT

} // namespace microfmt
