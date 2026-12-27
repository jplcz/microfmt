// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file otlp.hpp
 * @brief Log records as OpenTelemetry has them, in OTLP's JSON encoding. `sinks/otlp_http_sink.hpp` sends them to a
 * collector; with the functions here another transport can.
 *
 * A request is `otlp_prefix`, then records of `encode_otlp_record` with commas between them, then `otlp_suffix`.
 *
 * | Record | From |
 * |---|---|
 * | `timeUnixNano` | the clock, if there is one |
 * | `severityNumber`, `severityText` | the level |
 * | `body` | the message; if it is not all UTF-8, `?` for the rest, and at most 128 bytes |
 * | attribute `logger.name` | the logger |
 * | attributes `code.file.path`, `code.line.number` | the call site |
 * | an attribute like `conn.id` for each field | the scopes (`log/scope.hpp`) |
 */

#include "../detail/utf8_text.hpp"
#include "../microfmt.hpp"
#include "log_msg.hpp"
#include "structured_sink.hpp"
#include "wall_clock.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <reloco/json.hpp>

namespace microfmt::log {

/** @brief What sends the records, for `otlp_prefix`. */
struct RELOCO_POINTER otlp_resource {
  microfmt::string_view service_name{"unknown_service"};
  microfmt::string_view service_version{};
  microfmt::string_view service_instance{};
  microfmt::string_view host_name{};
};

/** @brief The number OpenTelemetry has for a level. */
[[nodiscard]] constexpr unsigned otlp_severity(level lvl) noexcept {
  switch (lvl) {
  case level::trace:
    return 1;
  case level::debug:
    return 5;
  case level::info:
    return 9;
  case level::warn:
    return 13;
  case level::err:
    return 17;
  case level::critical:
    return 21;
  default:
    return 0;
  }
}

/** @brief What follows the records. */
inline constexpr microfmt::string_view otlp_suffix{"]}]}]}"};

/** @brief Writes @p msg into @p buffer as an OTLP `LogRecord` and returns it. The message is cut to 1024 bytes, or to
 * less if it must be; nothing if the record does not fit even without it. */
[[nodiscard]] MICROFMT_API microfmt::string_view encode_otlp_record(span<char> buffer RELOCO_LIFETIMEBOUND,
                                                                    const log_msg &msg, wall_clock clock) noexcept;

/** @brief Writes into @p buffer what comes before the records of a request; nothing if it does not fit. */
[[nodiscard]] MICROFMT_API microfmt::string_view otlp_prefix(span<char> buffer RELOCO_LIFETIMEBOUND,
                                                             const otlp_resource &from) noexcept;

} // namespace microfmt::log

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "otlp.ipp"
#endif
