// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file chrono.hpp @brief std::chrono duration and time-point formatters. */

#include "../microfmt.hpp"
#include "rfc3339.hpp"
#include <chrono>
#include <cstdint>
#include <ratio>
#include <string_view>
#include <type_traits>

namespace microfmt {

// ============================================================================
// Duration Unit Suffix Helpers
// ============================================================================

namespace detail {

template <typename Period> struct duration_suffix {
  static constexpr microfmt::string_view value = " [custom]";
};

template <> struct duration_suffix<std::nano> {
  static constexpr microfmt::string_view value = "ns";
};
template <> struct duration_suffix<std::micro> {
  static constexpr microfmt::string_view value = "us";
};
template <> struct duration_suffix<std::milli> {
  static constexpr microfmt::string_view value = "ms";
};
template <> struct duration_suffix<std::ratio<1>> {
  static constexpr microfmt::string_view value = "s";
};
template <> struct duration_suffix<std::ratio<60>> {
  static constexpr microfmt::string_view value = "min";
};
template <> struct duration_suffix<std::ratio<3600>> {
  static constexpr microfmt::string_view value = "h";
};
template <> struct duration_suffix<std::ratio<86400>> {
  static constexpr microfmt::string_view value = "d";
};

// Days to civil date conversion (Howard Hinnant algorithm, zero-float /
// integer-only)
struct MICROFMT_API_CLASS civil_date {
  int32_t year{};
  uint8_t month{};
  uint8_t day{};
};

// time-field arithmetic converts between C/POSIX integer widths whose ranges are bounded by the format.
RELOCO_BEGIN_UNSAFE_CODE
inline constexpr civil_date civil_from_days(int32_t z) noexcept {
  z += 719468;
  const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  const uint32_t doe = static_cast<uint32_t>(z - era * 146097);
  const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int32_t y = static_cast<int32_t>(yoe) + era * 400;
  const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const uint32_t mp = (5 * doy + 2) / 153;
  const uint8_t d = static_cast<uint8_t>(doy - (153 * mp + 2) / 5 + 1);
  const uint8_t m = static_cast<uint8_t>(mp < 10 ? mp + 3 : mp - 9);
  return {y + (m <= 2 ? 1 : 0), m, d};
}
RELOCO_END_UNSAFE_CODE

} // namespace detail

// ============================================================================
// Formatter for std::chrono::duration
// ============================================================================

template <typename Rep, typename Period> struct formatter<std::chrono::duration<Rep, Period>> {
  bool hide_suffix{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    for (char c : ctx.spec()) {
      if (c == 'c' || c == 'C') { // Compact/Clean: prints raw count without unit suffix
        hide_suffix = true;
      }
    }
  }

  void format(const std::chrono::duration<Rep, Period> &d, const sink &out) const noexcept {
    const auto count = d.count();
    if constexpr (std::is_signed_v<Rep>) {
      if (count < 0) {
        out.put('-');
        detail::format_unsigned<detail::radix::decimal>(out, static_cast<uint64_t>(-count), false, 0);
      } else {
        detail::format_unsigned<detail::radix::decimal>(out, static_cast<uint64_t>(count), false, 0);
      }
    } else {
      detail::format_unsigned<detail::radix::decimal>(out, static_cast<uint64_t>(count), false, 0);
    }

    if (!hide_suffix) {
      out.write(detail::duration_suffix<Period>::value);
    }
  }
};

// ============================================================================
// Formatter for std::chrono::time_point (System Clock / Calendar UTC)
// ============================================================================

template <typename Duration> struct formatter<std::chrono::time_point<std::chrono::system_clock, Duration>> {
  bool time_only{false};
  bool date_only{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    for (char c : ctx.spec()) {
      if (c == 'T' || c == 't')
        time_only = true; // {:t} -> "HH:MM:SS"
      if (c == 'D' || c == 'd')
        date_only = true; // {:d} -> "YYYY-MM-DD"
    }
  }

  // time-field arithmetic converts between C/POSIX integer widths whose ranges are bounded by the format.
  RELOCO_BEGIN_UNSAFE_CODE
  void format(const std::chrono::time_point<std::chrono::system_clock, Duration> &tp, const sink &out) const noexcept {
    using namespace std::chrono;
    const auto dur = tp.time_since_epoch();
    // Floor division keeps instants before the epoch on the correct second and day.
    const auto whole_secs = floor<seconds>(dur);
    const auto total_secs = whole_secs.count();
    const auto sub_ms = duration_cast<milliseconds>(dur - whole_secs).count();

    int64_t day_count = total_secs / 86400;
    int32_t rem_secs = static_cast<int32_t>(total_secs % 86400);
    if (rem_secs < 0) {
      rem_secs += 86400;
      --day_count;
    }
    const int32_t days = static_cast<int32_t>(day_count);

    const uint32_t hours = static_cast<uint32_t>(rem_secs / 3600);
    const uint32_t mins = static_cast<uint32_t>((rem_secs % 3600) / 60);
    const uint32_t secs = static_cast<uint32_t>(rem_secs % 60);

    // Requesting both parts is the same as requesting neither.
    const bool want_time_only = time_only && !date_only;
    const bool want_date_only = date_only && !time_only;

    if (!want_time_only) {
      const auto date = detail::civil_from_days(days);
      detail::write_iso_year(out, date.year);
      out.put('-');
      detail::format_unsigned<detail::radix::decimal>(out, date.month, false, 2);
      out.put('-');
      detail::format_unsigned<detail::radix::decimal>(out, date.day, false, 2);
    }

    if (!want_date_only && !want_time_only) {
      out.put('T');
    }

    if (!want_date_only) {
      detail::format_unsigned<detail::radix::decimal>(out, hours, false, 2);
      out.put(':');
      detail::format_unsigned<detail::radix::decimal>(out, mins, false, 2);
      out.put(':');
      detail::format_unsigned<detail::radix::decimal>(out, secs, false, 2);
      out.put('.');
      detail::format_unsigned<detail::radix::decimal>(out, static_cast<uint32_t>(sub_ms), false, 3);
      out.put('Z');
    }
  }
  RELOCO_END_UNSAFE_CODE
};

// ============================================================================
// Formatter for std::chrono::time_point (Steady / Monotonic Clock Uptime)
// ============================================================================

template <typename Duration> struct formatter<std::chrono::time_point<std::chrono::steady_clock, Duration>> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const std::chrono::time_point<std::chrono::steady_clock, Duration> &tp, const sink &out) const noexcept {
    using namespace std::chrono;
    const auto dur = tp.time_since_epoch();
    const auto total_secs = duration_cast<seconds>(dur).count();
    const auto ms = duration_cast<milliseconds>(dur).count() % 1000;

    const uint32_t hours = static_cast<uint32_t>(total_secs / 3600);
    const uint32_t mins = static_cast<uint32_t>((total_secs % 3600) / 60);
    const uint32_t secs = static_cast<uint32_t>(total_secs % 60);

    // Format as [HH:MM:SS.mmm] uptime
    detail::format_unsigned<detail::radix::decimal>(out, hours, false, 2);
    out.put(':');
    detail::format_unsigned<detail::radix::decimal>(out, mins, false, 2);
    out.put(':');
    detail::format_unsigned<detail::radix::decimal>(out, secs, false, 2);
    out.put('.');
    detail::format_unsigned<detail::radix::decimal>(out, static_cast<uint32_t>(ms), false, 3);
  }
};

// ============================================================================
// RFC 3339 view of a system_clock time point
// ============================================================================

/**
 * @brief `rfc3339_view` (see `rfc3339.hpp`) of a `system_clock` time point, with @p digits sub-second digits
 * (milliseconds by default) and an optional UTC offset in minutes. The plain `{}` formatter above always writes
 * milliseconds and `Z`.
 */
template <typename Duration>
[[nodiscard]] constexpr rfc3339_view rfc3339(const std::chrono::time_point<std::chrono::system_clock, Duration> &tp,
                                             uint8_t digits = 3, int16_t utc_offset_minutes = 0) noexcept {
  using namespace std::chrono;
  const auto since_epoch = tp.time_since_epoch();
  const auto whole = floor<seconds>(since_epoch);
  const auto nanos = duration_cast<nanoseconds>(since_epoch - whole).count();
  return rfc3339_view{static_cast<int64_t>(whole.count()), static_cast<uint32_t>(nanos), digits, utc_offset_minutes};
}

} // namespace microfmt