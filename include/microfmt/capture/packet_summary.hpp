// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file packet_summary.hpp
 * @brief One line about a packet, for logs: Ethernet with VLAN tags, ARP, IPv4, IPv6, TCP, UDP, ICMP, and USB control
 * requests. `pcapng.hpp` writes whole packets to a file.
 *
 * @code
 * format_to(out, "{}", ethernet_summary(frame));
 *   // 10.0.0.1:4711 > 10.0.0.2:80 TCP [S] seq 1 win 64240 len 0
 *   // vlan 5 arp who has 10.0.0.2? tell 10.0.0.1
 *   // [fe80::1]:546 > [ff02::1:2]:547 UDP len 40
 *   // 02:00:00:00:00:01 > ff:ff:ff:ff:ff:ff type 0x88cc len 46
 * format_to(out, "{}", ip_summary(packet));                          // starting with the IP header
 * format_to(out, "{}", usb_setup_summary(setup));                    // GET_DESCRIPTOR device len 18
 * @endcode
 *
 * The bytes are not trusted: whatever they claim, only what is there is read, and `[cut short]` ends the line of a
 * packet that is missing something.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>

namespace microfmt::capture {

struct RELOCO_POINTER ethernet_summary_view {
  microfmt::span<const std::byte> bytes;
};
struct RELOCO_POINTER ip_summary_view {
  microfmt::span<const std::byte> bytes;
};
struct RELOCO_POINTER usb_setup_summary_view {
  microfmt::span<const std::byte> bytes;
};

/** @brief @p frame starts with the Ethernet header, without preamble. */
[[nodiscard]] constexpr ethernet_summary_view
ethernet_summary(microfmt::span<const std::byte> frame RELOCO_LIFETIMEBOUND) noexcept {
  return {frame};
}
/** @brief @p packet starts with an IPv4 or IPv6 header. */
[[nodiscard]] constexpr ip_summary_view
ip_summary(microfmt::span<const std::byte> packet RELOCO_LIFETIMEBOUND) noexcept {
  return {packet};
}
/** @brief @p setup is the 8 bytes of a control transfer's setup stage. */
[[nodiscard]] constexpr usb_setup_summary_view
usb_setup_summary(microfmt::span<const std::byte> setup RELOCO_LIFETIMEBOUND) noexcept {
  return {setup};
}

} // namespace microfmt::capture

namespace microfmt {

template <> struct formatter<capture::ethernet_summary_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(const capture::ethernet_summary_view &v, const sink &out) const noexcept;
};
template <> struct formatter<capture::ip_summary_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(const capture::ip_summary_view &v, const sink &out) const noexcept;
};
template <> struct formatter<capture::usb_setup_summary_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(const capture::usb_setup_summary_view &v, const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "packet_summary.ipp"
#endif
