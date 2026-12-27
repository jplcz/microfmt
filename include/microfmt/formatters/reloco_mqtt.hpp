// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file reloco_mqtt.hpp
 * @brief Formatters for what reloco's MQTT client sends and gets (`reloco/mqtt.hpp`).
 *
 * | Type | `{}` | `{:p}` |
 * |---|---|---|
 * | `mqtt::event` | `message home/door qos=1 retained 4 bytes` | `...: "open"` instead of the size |
 * | | `subscribed id=2 refused reason=0x87 "not allowed"` | |
 * | `mqtt::connect_options` | `door-7 user=ana password=*** keep_alive=60 clean` | |
 * | `mqtt::event_kind` | `connected`, `message`, ... | |
 * | `mqtt::quality` | `0`, `1`, `2` | |
 *
 * There is no spec that shows the password. Bytes that are no text print as `<00ff>`, and only the first 64 of them.
 * Control characters print as `.`.
 */

#include "../detail/protocol_text.hpp"
#include "../microfmt.hpp"

#include <reloco/mqtt.hpp>

namespace microfmt {

template <> struct formatter<reloco::mqtt::quality> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(reloco::mqtt::quality q, const sink &out) const noexcept {
    out.put(static_cast<char>('0' + (static_cast<unsigned>(q) & 3U)));
  }
};

template <> struct formatter<reloco::mqtt::event_kind> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(reloco::mqtt::event_kind k, const sink &out) const noexcept;
};

template <> struct formatter<reloco::mqtt::event> : detail::protocol::payload_spec {
  MICROFMT_API void format(const reloco::mqtt::event &e, const sink &out) const noexcept;
};

template <> struct formatter<reloco::mqtt::connect_options> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(const reloco::mqtt::connect_options &o, const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "reloco_mqtt.ipp"
#endif
