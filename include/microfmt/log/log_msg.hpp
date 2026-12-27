// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file log_msg.hpp @brief Structured log-record types and severity levels. */

#include "../microfmt.hpp"
#include "fields.hpp"
#include <cstdint>
#include <reloco/call_location.hpp>
#include <reloco/type_id.hpp>
#include <string_view>

namespace microfmt::log {

// ============================================================================
// Severity Levels
// ============================================================================

/** @brief Shared log severity levels in ascending order. */
enum class level : uint8_t { trace = 0, debug, info, warn, err, critical, off };

[[nodiscard]] constexpr microfmt::string_view to_string_view(level lvl) noexcept {
  switch (lvl) {
  case level::trace:
    return "trace";
  case level::debug:
    return "debug";
  case level::info:
    return "info";
  case level::warn:
    return "warn";
  case level::err:
    return "error";
  case level::critical:
    return "critical";
  case level::off:
  default:
    return "off";
  }
}

[[nodiscard]] constexpr microfmt::string_view to_short_string(level lvl) noexcept {
  switch (lvl) {
  case level::trace:
    return "T";
  case level::debug:
    return "D";
  case level::info:
    return "I";
  case level::warn:
    return "W";
  case level::err:
    return "E";
  case level::critical:
    return "C";
  case level::off:
  default:
    return "O";
  }
}

// ============================================================================
// Log Entry Record (Carries zero-copy metadata)
// ============================================================================

/** @brief Structured log record forwarded by a logger to each sink. */
struct MICROFMT_API_CLASS RELOCO_POINTER log_msg {
  microfmt::string_view logger_name{};
  level lvl{level::info};
  microfmt::instant time{microfmt::instant::now()};
  microfmt::string_view payload{};
  /** Where the record was logged (`file`/`line`). Empty when `RELOCO_ENABLE_CALL_LOCATION` is 0, or for records
   * logged without a location. Same two-word layout in every language mode and build setting. */
  reloco::call_location_ref loc{};
  /** The scope it was logged in (`log/scope.hpp`), for the time of the call. */
  reloco::optional_ref<const scope_node> scope{};
};

} // namespace microfmt::log

// See <reloco/type_id.hpp> for the full RELOCO_TYPE_ID_NAME rationale;
// defined here, alongside log_msg's/level's own definitions.
RELOCO_TYPE_ID_NAME(microfmt::log::log_msg, "microfmt::log::log_msg");
RELOCO_TYPE_ID_NAME(microfmt::log::level, "microfmt::log::level");
