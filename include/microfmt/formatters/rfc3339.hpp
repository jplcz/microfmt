// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file rfc3339.hpp
 * @brief RFC 3339 timestamps (`2026-12-12T05:23:59.946Z`) from Unix time, without `<chrono>` or the C library.
 *
 * `rfc3339(seconds, nanoseconds, digits, utc_offset_minutes)` takes Unix time (seconds since 1970-01-01 UTC,
 * leap seconds not counted, as `time()`, `CLOCK_REALTIME` and `std::chrono::system_clock` give it); the
 * `timespec` overload takes anything with `tv_sec`/`tv_nsec`, and `chrono.hpp` adds one for `system_clock` time
 * points. `digits` (0-9, `{:.N}` in the format string overrides it) is how many sub-second digits to write;
 * they are truncated, not rounded, so a timestamp never moves into the next second. A non-zero
 * `utc_offset_minutes` writes local time with a `+hh:mm`/`-hh:mm` suffix instead of `Z`.
 *
 * RFC 3339 only has years 0000-9999; other years are written the ISO 8601 expanded way, with a sign and at least
 * four digits (`+10000-01-01T...`, `-0001-12-31T...`), so the output stays unambiguous.
 */

#include "../microfmt.hpp"
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>

namespace microfmt {

/** @brief A point in Unix time to write as RFC 3339; see `rfc3339`. */
struct rfc3339_view {
  int64_t seconds{0};
  uint32_t nanoseconds{0};       ///< Values of a second or more carry into `seconds`.
  uint8_t digits{0};             ///< Sub-second digits, 0-9 (larger values mean 9).
  int16_t utc_offset_minutes{0}; ///< Clamped to +-23:59.
};

/**
 * @brief Writes Unix time @p seconds (+ @p nanoseconds) as RFC 3339, e.g. `rfc3339(1700000000)` ->
 * `2023-11-14T22:13:20Z`, `rfc3339(1700000000, 123456789, 3, 60)` -> `2023-11-14T23:13:20.123+01:00`.
 */
[[nodiscard]] constexpr rfc3339_view rfc3339(int64_t seconds, uint32_t nanoseconds = 0, uint8_t digits = 0,
                                             int16_t utc_offset_minutes = 0) noexcept {
  return rfc3339_view{seconds, nanoseconds, digits, utc_offset_minutes};
}

namespace detail {

template <typename T, typename = void> struct has_tv_sec_nsec : std::false_type {};
template <typename T>
struct has_tv_sec_nsec<
    T, std::void_t<decltype(std::declval<const T &>().tv_sec), decltype(std::declval<const T &>().tv_nsec)>>
    : std::true_type {};

struct civil_date64 {
  int64_t year;
  uint32_t month;
  uint32_t day;
};

/** @brief Howard Hinnant's `civil_from_days` over 64-bit day counts (days since 1970-01-01). */
constexpr civil_date64 civil_from_days64(int64_t z) noexcept {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<uint64_t>(z - era * 146097);
  const uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const uint64_t mp = (5 * doy + 2) / 153;
  const auto day = static_cast<uint32_t>(doy - (153 * mp + 2) / 5 + 1);
  const auto month = static_cast<uint32_t>(mp < 10 ? mp + 3 : mp - 9);
  return {static_cast<int64_t>(yoe) + era * 400 + (month <= 2 ? 1 : 0), month, day};
}

/** @brief Years 0-9999 as four digits; others ISO 8601-expanded, with a sign and at least four digits. */
inline void write_iso_year(const sink &out, int64_t year) noexcept {
  if (year >= 0 && year <= 9999) {
    format_unsigned<radix::decimal>(out, static_cast<uint64_t>(year), false, 4);
    return;
  }
  out.put(year < 0 ? '-' : '+');
  const uint64_t magnitude = year < 0 ? uint64_t{0} - static_cast<uint64_t>(year) : static_cast<uint64_t>(year);
  format_unsigned<radix::decimal>(out, magnitude, false, 4);
}

inline void write_rfc3339(const sink &out, const rfc3339_view &v, uint8_t digits) noexcept {
  int64_t seconds = v.seconds;
  uint32_t nanos = v.nanoseconds;
  if (nanos >= 1'000'000'000U) {
    const int64_t carry = static_cast<int64_t>(nanos / 1'000'000'000U);
    seconds =
        seconds > std::numeric_limits<int64_t>::max() - carry ? std::numeric_limits<int64_t>::max() : seconds + carry;
    nanos %= 1'000'000'000U;
  }

  constexpr int16_t max_offset = 23 * 60 + 59;
  const int16_t offset = v.utc_offset_minutes > max_offset    ? max_offset
                         : v.utc_offset_minutes < -max_offset ? static_cast<int16_t>(-max_offset)
                                                              : v.utc_offset_minutes;
  const int64_t shift = int64_t{offset} * 60;
  if (shift > 0 && seconds > std::numeric_limits<int64_t>::max() - shift) {
    seconds = std::numeric_limits<int64_t>::max() - shift;
  } else if (shift < 0 && seconds < std::numeric_limits<int64_t>::min() - shift) {
    seconds = std::numeric_limits<int64_t>::min() - shift;
  }
  const int64_t local = seconds + shift;

  int64_t days = local / 86400;
  int64_t rem = local % 86400;
  if (rem < 0) {
    rem += 86400;
    --days;
  }
  const civil_date64 date = civil_from_days64(days);
  const auto secs_of_day = static_cast<uint32_t>(rem);

  write_iso_year(out, date.year);
  out.put('-');
  format_unsigned<radix::decimal>(out, date.month, false, 2);
  out.put('-');
  format_unsigned<radix::decimal>(out, date.day, false, 2);
  out.put('T');
  format_unsigned<radix::decimal>(out, secs_of_day / 3600, false, 2);
  out.put(':');
  format_unsigned<radix::decimal>(out, secs_of_day / 60 % 60, false, 2);
  out.put(':');
  format_unsigned<radix::decimal>(out, secs_of_day % 60, false, 2);

  if (digits > 9) {
    digits = 9;
  }
  if (digits > 0) {
    uint32_t divisor = 1;
    for (uint8_t i = digits; i < 9; ++i) {
      divisor *= 10;
    }
    out.put('.');
    format_unsigned<radix::decimal>(out, nanos / divisor, false, digits);
  }

  if (offset == 0) {
    out.put('Z');
    return;
  }
  out.put(offset < 0 ? '-' : '+');
  const auto magnitude = static_cast<uint32_t>(offset < 0 ? -offset : offset);
  format_unsigned<radix::decimal>(out, magnitude / 60, false, 2);
  out.put(':');
  format_unsigned<radix::decimal>(out, magnitude % 60, false, 2);
}

} // namespace detail

/**
 * @brief RFC 3339 for a `struct timespec`-like value (`tv_sec`, `tv_nsec`), e.g. from
 * `clock_gettime(CLOCK_REALTIME, ...)`; @p digits defaults to milliseconds.
 */
template <typename T, std::enable_if_t<detail::has_tv_sec_nsec<T>::value, int> = 0>
[[nodiscard]] constexpr rfc3339_view rfc3339(const T &ts, uint8_t digits = 3, int16_t utc_offset_minutes = 0) noexcept {
  // An out-of-range tv_nsec (negative, or a second or more) is carried into the seconds.
  const auto nsec = static_cast<int64_t>(ts.tv_nsec);
  int64_t sec = static_cast<int64_t>(ts.tv_sec) + nsec / 1'000'000'000;
  int64_t frac = nsec % 1'000'000'000;
  if (frac < 0) {
    frac += 1'000'000'000;
    --sec;
  }
  return rfc3339_view{sec, static_cast<uint32_t>(frac), digits, utc_offset_minutes};
}

/** @brief Writes an `rfc3339_view`; `{:.N}` sets the sub-second digits (0-9) over the view's own. */
template <> struct formatter<rfc3339_view> {
  int digits{-1};

  constexpr void parse(format_parse_context &ctx) noexcept {
    const microfmt::string_view spec = ctx.spec();
    if (spec.size() >= 2 && spec[0] == '.' && spec[1] >= '0' && spec[1] <= '9') {
      digits = spec[1] - '0';
    }
  }

  void format(const rfc3339_view &v, const sink &out) const noexcept {
    detail::write_rfc3339(out, v, digits >= 0 ? static_cast<uint8_t>(digits) : v.digits);
  }
};

} // namespace microfmt
