// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file packet_summary.ipp @brief Out-of-line bodies for packet_summary.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

#include "../formatters/net.hpp"
#include "../formatters/reloco_net.hpp"

#include <reloco/array.hpp>
#include <reloco/byte_cursor.hpp>
#include <reloco/net/address.hpp>

namespace microfmt::capture {

namespace detail {

inline constexpr microfmt::string_view cut_short{" [cut short]"};

/** @brief Reads fields; after the first that is not there every one is 0, and `ok()` false. */
class RELOCO_POINTER field_reader {
public:
  explicit field_reader(microfmt::span<const std::byte> bytes RELOCO_LIFETIMEBOUND) noexcept : in_(bytes) {}
  template <typename T> [[nodiscard]] T be() noexcept {
    const reloco::result<T> r = in_.try_read_be<T>();
    return take(r);
  }
  template <typename T> [[nodiscard]] T le() noexcept {
    const reloco::result<T> r = in_.try_read_le<T>();
    return take(r);
  }
  void read(microfmt::span<std::uint8_t> to) noexcept {
    for (std::uint8_t &b : to) {
      b = be<std::uint8_t>();
    }
  }
  template <std::size_t N> [[nodiscard]] reloco::array<std::uint8_t, N> octets() noexcept {
    reloco::array<std::uint8_t, N> a{};
    for (std::uint8_t &b : a) {
      b = be<std::uint8_t>();
    }
    return a;
  }
  void skip(std::size_t n) noexcept { ok_ = in_.try_skip(n).has_value() && ok_; }
  [[nodiscard]] bool ok() const noexcept { return ok_; }
  [[nodiscard]] microfmt::span<const std::byte> rest() const noexcept {
    const auto r = in_.try_peek_bytes(in_.remaining());
    return r ? *r : microfmt::span<const std::byte>();
  }

private:
  template <typename T> [[nodiscard]] T take(const reloco::result<T> &r) noexcept {
    ok_ = ok_ && r.has_value();
    return ok_ ? *r : T{};
  }
  reloco::byte_reader in_;
  bool ok_{true};
};

/** @brief An address of either kind with a port, if there is one. */
struct ip_end {
  reloco::array<std::uint8_t, 16> octets{};
  std::uint16_t port{0};
  bool v6{false};
  bool with_port{false};
};
MICROFMT_NOINLINE inline void print_end(const ip_end &e, const sink &out) noexcept {
  if (e.v6) {
    const reloco::net::ipv6_address a(e.octets);
    if (e.with_port) {
      microfmt::format_to(out, "[{}]:{}", a, e.port);
    } else {
      microfmt::format_to(out, "{}", a);
    }
    return;
  }
  microfmt::format_to(out, "{}", reloco::net::ipv4_address(e.octets[0], e.octets[1], e.octets[2], e.octets[3]));
  if (e.with_port) {
    microfmt::format_to(out, ":{}", e.port);
  }
}

inline void print_ends(const ip_end &from, const ip_end &to, const sink &out) noexcept {
  print_end(from, out);
  out.write(" > ");
  print_end(to, out);
}

MICROFMT_NOINLINE inline void print_fragment(const ip_end &from, const ip_end &to, std::uint8_t protocol, unsigned at,
                                             std::size_t length, const sink &out) noexcept {
  print_ends(from, to, out);
  microfmt::format_to(out, " protocol {} fragment at {} len {}", protocol, at, length);
}

/** @brief The part after the IP header; @p length is what the header says there is. */
MICROFMT_NOINLINE inline void print_transport(std::uint8_t protocol, ip_end from, ip_end to,
                                              microfmt::span<const std::byte> bytes, std::size_t length,
                                              const sink &out) noexcept {
  field_reader in(bytes);
  auto with_ports = [&]() noexcept {
    from.port = in.be<std::uint16_t>();
    to.port = in.be<std::uint16_t>();
    from.with_port = to.with_port = in.ok();
    print_ends(from, to, out);
  };
  if (protocol == 6) {
    with_ports();
    const auto seq = in.be<std::uint32_t>();
    const auto ack = in.be<std::uint32_t>();
    const auto offset = static_cast<std::size_t>(in.be<std::uint8_t>() >> 4U) * 4U;
    const auto flags = in.be<std::uint8_t>();
    const auto window = in.be<std::uint16_t>();
    out.write(" TCP");
    if (in.ok()) {
      out.write(" [");
      static constexpr microfmt::string_view names{"FSRP.UEC"}; // as tcpdump: `.` is ACK
      for (unsigned i = 0; i < 8; ++i) {
        if ((flags >> i & 1U) != 0) {
          out.put(names[i]);
        }
      }
      microfmt::format_to(out, "] seq {}", seq);
      if ((flags & 0x10U) != 0) {
        microfmt::format_to(out, " ack {}", ack);
      }
      microfmt::format_to(out, " win {} len {}", window, length > offset ? length - offset : 0U);
    }
  } else if (protocol == 17) {
    with_ports();
    const auto size = in.be<std::uint16_t>();
    out.write(" UDP");
    if (in.ok()) {
      microfmt::format_to(out, " len {}", size > 8 ? size - 8 : 0);
    }
  } else if (protocol == 1 || protocol == 58) {
    print_ends(from, to, out);
    const auto type = in.be<std::uint8_t>();
    const auto code = in.be<std::uint8_t>();
    in.skip(2);
    out.write(protocol == 1 ? " ICMP" : " ICMPv6");
    if (in.ok()) {
      const bool v6 = protocol == 58;
      microfmt::string_view name;
      switch (type) {
      case 0:
        name = v6 ? "" : "echo reply";
        break;
      case 1:
        name = v6 ? "unreachable" : "";
        break;
      case 2:
        name = v6 ? "packet too big" : "";
        break;
      case 3:
        name = v6 ? "time exceeded" : "unreachable";
        break;
      case 5:
        name = v6 ? "" : "redirect";
        break;
      case 8:
        name = v6 ? "" : "echo request";
        break;
      case 11:
        name = v6 ? "" : "time exceeded";
        break;
      case 128:
        name = v6 ? "echo request" : "";
        break;
      case 129:
        name = v6 ? "echo reply" : "";
        break;
      case 133:
        name = v6 ? "router solicitation" : "";
        break;
      case 134:
        name = v6 ? "router advertisement" : "";
        break;
      case 135:
        name = v6 ? "neighbor solicitation" : "";
        break;
      case 136:
        name = v6 ? "neighbor advertisement" : "";
        break;
      default:
        break;
      }
      if (name.empty()) {
        microfmt::format_to(out, " type {} code {}", type, code);
      } else {
        microfmt::format_to(out, " {}", name);
        if (name.starts_with("echo")) {
          const auto id = in.be<std::uint16_t>();
          const auto seq = in.be<std::uint16_t>();
          if (in.ok()) {
            microfmt::format_to(out, " id {} seq {}", id, seq);
          }
        } else if (code != 0) {
          microfmt::format_to(out, " code {}", code);
        }
      }
    }
  } else {
    print_ends(from, to, out);
    microfmt::format_to(out, " protocol {} len {}", protocol, length);
  }
  if (!in.ok()) {
    out.write(cut_short);
  }
}

MICROFMT_NOINLINE inline void print_ipv4(microfmt::span<const std::byte> bytes, const sink &out) noexcept {
  field_reader in(bytes);
  const auto first = in.be<std::uint8_t>();
  ip_end from;
  ip_end to;
  in.skip(1);
  const std::size_t total = in.be<std::uint16_t>();
  in.skip(2);
  const auto fragment = in.be<std::uint16_t>();
  in.skip(1);
  const auto protocol = in.be<std::uint8_t>();
  in.skip(2);
  in.read(from.octets.as_span().first(4));
  in.read(to.octets.as_span().first(4));
  const std::size_t header = (first & 0xFU) * std::size_t{4};
  if (!in.ok() || header < 20) {
    microfmt::format_to(out, "IPv4{}", in.ok() ? microfmt::string_view(" [bad header]") : cut_short);
    return;
  }
  in.skip(header - 20);
  const std::size_t length = total > header ? total - header : 0;
  if ((fragment & 0x1FFFU) != 0) { // only the first fragment has the ports
    print_fragment(from, to, protocol, (fragment & 0x1FFFU) * 8U, length, out);
    return;
  }
  const auto rest = in.rest();
  print_transport(protocol, from, to, rest.first(length < rest.size() ? length : rest.size()), length, out);
}

MICROFMT_NOINLINE inline void print_ipv6(microfmt::span<const std::byte> bytes, const sink &out) noexcept {
  field_reader in(bytes);
  ip_end from;
  ip_end to;
  in.skip(4);
  std::size_t length = in.be<std::uint16_t>();
  auto next = in.be<std::uint8_t>();
  in.skip(1);
  in.read(from.octets.as_span());
  in.read(to.octets.as_span());
  from.v6 = to.v6 = true;
  if (!in.ok()) {
    microfmt::format_to(out, "IPv6{}", cut_short);
    return;
  }
  // Extension headers: hop-by-hop, routing, destination options, fragment.
  while (next == 0 || next == 43 || next == 60 || next == 44) {
    const bool is_fragment = next == 44;
    next = in.be<std::uint8_t>();
    const auto more = in.be<std::uint8_t>();
    const auto offset = in.be<std::uint16_t>();
    const std::size_t size = is_fragment ? 8 : (more + std::size_t{1}) * 8;
    in.skip(size - 4);
    if (!in.ok() || size > length) {
      break;
    }
    length -= size;
    if (is_fragment && offset >> 3U != 0) {
      print_fragment(from, to, next, offset & 0xFFF8U, length, out);
      return;
    }
  }
  const auto rest = in.ok() ? in.rest() : microfmt::span<const std::byte>();
  print_transport(next, from, to, rest.first(length < rest.size() ? length : rest.size()), length, out);
}

inline void print_ip(microfmt::span<const std::byte> bytes, const sink &out) noexcept {
  const unsigned version = bytes.empty() ? 0U : std::to_integer<unsigned>(bytes[0]) >> 4U;
  if (version == 4) {
    print_ipv4(bytes, out);
  } else if (version == 6) {
    print_ipv6(bytes, out);
  } else {
    out.write("not IP");
    if (bytes.empty()) {
      out.write(cut_short);
    }
  }
}

MICROFMT_NOINLINE inline void print_arp(field_reader &in, const sink &out) noexcept {
  in.skip(6);
  const auto operation = in.be<std::uint16_t>();
  const auto sender_mac = in.octets<6>();
  const auto sender = in.octets<4>();
  in.skip(6);
  const auto target = in.octets<4>();
  if (!in.ok()) {
    microfmt::format_to(out, "arp{}", cut_short);
  } else if (operation == 1) {
    microfmt::format_to(out, "arp who has {}? tell {}", reloco::net::ipv4_address(target),
                        reloco::net::ipv4_address(sender));
  } else {
    microfmt::format_to(out, "arp {} is at {}", reloco::net::ipv4_address(sender), microfmt::mac(sender_mac));
  }
}

MICROFMT_NOINLINE inline void print_macs(const reloco::array<std::uint8_t, 6> &from,
                                         const reloco::array<std::uint8_t, 6> &to, const sink &out) noexcept {
  microfmt::format_to(out, "{} > {} ", microfmt::mac(from), microfmt::mac(to));
}

inline void print_ethernet(microfmt::span<const std::byte> bytes, const sink &out) noexcept {
  field_reader in(bytes);
  const auto to = in.octets<6>();
  const auto from = in.octets<6>();
  auto type = in.be<std::uint16_t>();
  // Networks use two at most. Behind the fourth, the line ends with the type of the next tag: a frame of nothing but
  // tags would fill the log.
  for (int tags = 0; tags < 4 && in.ok() && (type == 0x8100 || type == 0x88A8); ++tags) {
    const auto tag = in.be<std::uint16_t>();
    type = in.be<std::uint16_t>();
    if (in.ok()) {
      microfmt::format_to(out, "vlan {} ", tag & 0xFFFU);
    }
  }
  if (!in.ok()) {
    microfmt::format_to(out, "Ethernet{}", cut_short);
    return;
  }
  if (type == 0x0800 || type == 0x86DD) {
    print_ip(in.rest(), out);
    return;
  }
  if (type == 0x0806) {
    print_arp(in, out);
    return;
  }
  print_macs(from, to, out);
  if (type < 0x600) {
    microfmt::format_to(out, "802.3 len {}", type);
  } else {
    microfmt::format_to(out, "type 0x{:04x} len {}", type, in.rest().size());
  }
}

inline void print_usb_setup(microfmt::span<const std::byte> bytes, const sink &out) noexcept {
  field_reader in(bytes);
  const auto type = in.le<std::uint8_t>();
  const auto request = in.le<std::uint8_t>();
  const auto value = in.le<std::uint16_t>();
  const auto index = in.le<std::uint16_t>();
  const auto length = in.le<std::uint16_t>();
  if (!in.ok()) {
    microfmt::format_to(out, "USB setup{}", cut_short);
    return;
  }
  static constexpr reloco::array<microfmt::string_view, 13> names{
      {"GET_STATUS", "CLEAR_FEATURE", "", "SET_FEATURE", "", "SET_ADDRESS", "GET_DESCRIPTOR", "SET_DESCRIPTOR",
       "GET_CONFIGURATION", "SET_CONFIGURATION", "GET_INTERFACE", "SET_INTERFACE", "SYNCH_FRAME"}};
  static constexpr reloco::array<microfmt::string_view, 16> descriptors{
      {"", "device", "configuration", "string", "interface", "endpoint", "device qualifier", "other speed",
       "interface power", "OTG", "debug", "interface association", "", "", "", "BOS"}};
  const unsigned kind = type >> 5U & 3U;
  const unsigned recipient = type & 0x1FU;
  if (kind == 0 && request < names.size() && !names[request].empty()) {
    out.write(names[request]);
    if (request == 6 || request == 7) {
      const unsigned descriptor = value >> 8U;
      if (descriptor < descriptors.size() && !descriptors[descriptor].empty()) {
        microfmt::format_to(out, " {}", descriptors[descriptor]);
      } else {
        microfmt::format_to(out, " type 0x{:02x}", descriptor);
      }
      if ((value & 0xFFU) != 0) {
        microfmt::format_to(out, " {}", value & 0xFFU);
      }
    } else if (request != 0 && request != 8) {
      microfmt::format_to(out, " {}", value);
    }
  } else {
    static constexpr reloco::array<microfmt::string_view, 4> kinds{{"standard", "class", "vendor", "reserved"}};
    microfmt::format_to(out, "{} request 0x{:02x} value 0x{:04x}", kinds[kind], request, value);
  }
  if (recipient == 1) {
    microfmt::format_to(out, " interface {}", index);
  } else if (recipient == 2) {
    microfmt::format_to(out, " endpoint 0x{:02x}", index);
  } else if (index != 0) {
    microfmt::format_to(out, " index 0x{:04x}", index);
  }
  if (length != 0) {
    microfmt::format_to(out, " len {}", length);
  }
}

} // namespace detail

} // namespace microfmt::capture

namespace microfmt {

MICROFMT_API void formatter<capture::ethernet_summary_view>::format(const capture::ethernet_summary_view &v,
                                                                    const sink &out) const noexcept {
  capture::detail::print_ethernet(v.bytes, out);
}

MICROFMT_API void formatter<capture::ip_summary_view>::format(const capture::ip_summary_view &v,
                                                              const sink &out) const noexcept {
  capture::detail::print_ip(v.bytes, out);
}

MICROFMT_API void formatter<capture::usb_setup_summary_view>::format(const capture::usb_setup_summary_view &v,
                                                                     const sink &out) const noexcept {
  capture::detail::print_usb_setup(v.bytes, out);
}

} // namespace microfmt
