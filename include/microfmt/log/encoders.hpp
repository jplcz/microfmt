// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file encoders.hpp
 * @brief How a sink that queues records turns each into bytes: `line_encoder`, `json_encoder`, `cbor_encoder` and
 * `syslog5424_encoder`.
 *
 * An encoder is a class with
 * `microfmt::string_view operator()(span<char> buffer, const log_msg &msg) const noexcept`: it writes the record into
 * the buffer and returns that part of it, or nothing if the record cannot be written. Several threads use it at once.
 */

#include "../formatters/rfc3339.hpp"
#include "log_msg.hpp"
#include "structured_sink.hpp"
#include "syslog5424.hpp"
#include "wall_clock.hpp"

#include <cstddef>

namespace microfmt::log {

/** @brief `2026-12-27T09:14:02.120Z WARN  net: conn{id=7}: message`, the time only with a clock. A line that is too
 * long is cut; line breaks in the message become spaces. */
struct line_encoder {
  wall_clock clock{nullptr};

  [[nodiscard]] microfmt::string_view operator()(span<char> buffer RELOCO_LIFETIMEBOUND,
                                                 const log_msg &msg) const noexcept {
    if (buffer.size() < 2) {
      return {};
    }
    span_sink line(buffer.first(buffer.size() - 1));
    const sink out = line.as_sink();
    if (clock != nullptr) {
      if (const auto now = clock()) {
        microfmt::format_to(out, "{} ", rfc3339(now->seconds, now->nanoseconds, 3));
      }
    }
    static constexpr reloco::array<microfmt::string_view, 7> names{
        {"TRACE", "DEBUG", "INFO ", "WARN ", "ERROR", "CRIT ", "OFF  "}};
    microfmt::format_to(out, "{} ", names[static_cast<std::size_t>(msg.lvl)]);
    if (!msg.logger_name.empty()) {
      microfmt::format_to(out, "{}: ", msg.logger_name);
    }
    if (msg.scope.has_value()) {
      microfmt::format_to(out, "{}: ", msg.scope.value());
    }
    out.write(msg.payload);
    const std::size_t size = line.size();
    for (char &c : buffer.first(size)) {
      c = c == '\n' || c == '\r' ? ' ' : c;
    }
    buffer[size] = '\n';
    return microfmt::string_view(span<const char>(buffer.first(size + 1)));
  }
};

/** @brief A line of JSON, as `json_lines_log_sink` writes it. */
struct json_encoder {
  [[nodiscard]] microfmt::string_view operator()(span<char> buffer RELOCO_LIFETIMEBOUND,
                                                 const log_msg &msg) const noexcept {
    return detail::encode_log_record<true>(buffer, msg, {});
  }
};
/** @brief A CBOR map, as `cbor_log_sink` writes it. */
struct cbor_encoder {
  [[nodiscard]] microfmt::string_view operator()(span<char> buffer RELOCO_LIFETIMEBOUND,
                                                 const log_msg &msg) const noexcept {
    return detail::encode_log_record<false>(buffer, msg, {});
  }
};

/** @brief A record of RFC 5424, for a connection to a syslog server. */
struct RELOCO_POINTER syslog5424_encoder {
  syslog_identity from{};
  syslog_framing framing{syslog_framing::octet_counted};

  [[nodiscard]] microfmt::string_view operator()(span<char> buffer RELOCO_LIFETIMEBOUND,
                                                 const log_msg &msg) const noexcept {
    return encode_syslog5424(buffer, from, msg, framing);
  }
};

} // namespace microfmt::log
