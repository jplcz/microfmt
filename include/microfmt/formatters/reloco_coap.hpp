// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file reloco_coap.hpp
 * @brief Formatters for reloco's CoAP messages (`reloco/coap.hpp`).
 *
 * | Type | `{}` | `{:p}` |
 * |---|---|---|
 * | `coap::message` | `CON GET /sensors/1?unit=C id=7 token=1001` | |
 * | | `ACK 2.05 Content id=7 token=1001 4 bytes` | `...: "21.5"` instead of the size |
 * | `coap::code` | `GET`, `2.05 Content`, `4.29` | |
 * | `coap::type` | `CON`, `NON`, `ACK`, `RST` | |
 *
 * Bytes that are no text print as `<00ff>`, and only the first 64 of them. Control characters print as `.`.
 */

#include "../detail/protocol_text.hpp"
#include "../microfmt.hpp"

#include <reloco/coap.hpp>

namespace microfmt {

template <> struct formatter<reloco::coap::type> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(reloco::coap::type t, const sink &out) const noexcept;
};

template <> struct formatter<reloco::coap::code> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(reloco::coap::code c, const sink &out) const noexcept;
};

template <> struct formatter<reloco::coap::message> : detail::protocol::payload_spec {
  MICROFMT_API void format(const reloco::coap::message &m, const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "reloco_coap.ipp"
#endif
