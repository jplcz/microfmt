// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file wall_clock.hpp
 * @brief The time of day for log formats that need one. `log_msg::time` is of a clock that only counts forward from
 * some moment, so a sink asks a `wall_clock` function when it writes a record.
 */

#include <reloco/civil_time.hpp>
#include <reloco/optional.hpp>

#include <cstdint>
#if __STDC_HOSTED__ && !defined(RELOCO_KERNEL)
#define MICROFMT_HAS_SYSTEM_WALL_CLOCK 1
#endif

namespace microfmt::log {

/** @brief A time since 1970 (UTC). */
struct wall_time {
  std::int64_t seconds{0};
  std::uint32_t nanoseconds{0};
};
/** @brief Tells the time of day, or nothing while the clock is not set. */
using wall_clock = reloco::optional<wall_time> (*)() noexcept;

#ifdef MICROFMT_HAS_SYSTEM_WALL_CLOCK
/** @brief The system's clock, by `reloco::civil_time::now()`; hosted systems only. Elsewhere give a function that reads
 * your clock. */
[[nodiscard]] inline reloco::optional<wall_time> system_wall_clock() noexcept {
  const auto now = reloco::civil_time::now();
  if (!now) {
    return {};
  }
  return wall_time{now->unix_seconds(), now->nanosecond()};
}
#endif

} // namespace microfmt::log
