// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file reloco_net.hpp
 * @brief Formatters for reloco's network types: addresses, `io_events`, URLs and dates.
 *
 * | Type | Output |
 * |---|---|
 * | `net::ipv4_address`, `net::ipv6_address` | `192.0.2.1`, `2001:db8::1` (RFC 5952) |
 * | `net::socket_address` | `192.0.2.1:80`, `[fe80::1%2]:80` |
 * | `io::io_events` | `readable\|hangup`, or `none` |
 * | `url_view` | the URL with a password shown as `***`; `{:r}` as it is, `{:o}` only `scheme://host:port` |
 * | `civil_time` | `2026-12-26T17:21:14Z`; `{:h}` as HTTP has it: `Sat, 26 Dec 2026 17:21:14 GMT` |
 */

#include "../microfmt.hpp"

#include <reloco/io/events.hpp>
#include <reloco/net/address.hpp>

#include <reloco/civil_time.hpp>
#include <reloco/url.hpp>

#include <cstddef>
#include <cstdint>

namespace microfmt {

template <> struct formatter<reloco::net::ipv4_address> {
  constexpr void parse(format_parse_context &) noexcept {}

  MICROFMT_API void format(const reloco::net::ipv4_address &a, const sink &out) const noexcept;
};

/** @brief RFC 5952: lower case, the longest run of two or more zero groups (the first of equal ones) as `::`, and
 * an IPv4-mapped address with its IPv4 part in decimal. */
template <> struct formatter<reloco::net::ipv6_address> {
  constexpr void parse(format_parse_context &) noexcept {}

  MICROFMT_API void format(const reloco::net::ipv6_address &a, const sink &out) const noexcept;
};

template <> struct formatter<reloco::net::socket_address> {
  constexpr void parse(format_parse_context &) noexcept {}

  MICROFMT_API void format(const reloco::net::socket_address &a, const sink &out) const noexcept;
};

template <> struct formatter<reloco::io::io_events> {
  constexpr void parse(format_parse_context &) noexcept {}

  MICROFMT_API void format(reloco::io::io_events e, const sink &out) const noexcept;
};

template <> struct formatter<reloco::url_view> {
  char mode{'\0'};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('r') || ctx.starts_with('o')) {
      mode = ctx.consume();
    }
  }

  MICROFMT_API void format(const reloco::url_view &u, const sink &out) const noexcept;
};

template <> struct formatter<reloco::civil_time> {
  bool http{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('h')) {
      ctx.consume();
      http = true;
    }
  }

  MICROFMT_API void format(const reloco::civil_time &t, const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "reloco_net.ipp"
#endif
