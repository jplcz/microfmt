// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file reloco_net.ipp @brief Out-of-line bodies for reloco_net.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt {

MICROFMT_API void formatter<reloco::net::ipv4_address>::format(const reloco::net::ipv4_address &a,
                                                               const sink &out) const noexcept {
  const reloco::array<std::uint8_t, 4> &o = a.octets();
  for (std::size_t i = 0; i < o.size(); ++i) {
    if (i != 0) {
      out.put('.');
    }
    microfmt::format_to(out, "{}", o[i]);
  }
}

MICROFMT_API void formatter<reloco::net::ipv6_address>::format(const reloco::net::ipv6_address &a,
                                                               const sink &out) const noexcept {
  const reloco::array<std::uint8_t, 16> &o = a.octets();
  const auto group = [&o](std::size_t i) noexcept {
    return static_cast<std::uint32_t>(o[2 * i]) << 8U | static_cast<std::uint32_t>(o[2 * i + 1]);
  };
  std::size_t gap = 8;
  std::size_t gap_size = 1;
  for (std::size_t i = 0; i < 8;) {
    std::size_t end = i;
    while (end < 8 && group(end) == 0) {
      ++end;
    }
    if (end - i > gap_size) {
      gap = i;
      gap_size = end - i;
    }
    i = end + 1;
  }
  if (gap == 0 && gap_size == 5 && group(5) == 0xFFFFU) {
    out.write("::ffff:");
    formatter<reloco::net::ipv4_address>{}.format(reloco::net::ipv4_address(o[12], o[13], o[14], o[15]), out);
    return;
  }
  for (std::size_t i = 0; i < 8; ++i) {
    if (i == gap) {
      out.write("::");
      i += gap_size - 1;
      continue;
    }
    if (i != 0 && i != gap + gap_size) {
      out.put(':');
    }
    microfmt::format_to(out, "{:x}", group(i));
  }
}

MICROFMT_API void formatter<reloco::net::socket_address>::format(const reloco::net::socket_address &a,
                                                                 const sink &out) const noexcept {
  if (const auto v4 = a.ipv4()) {
    microfmt::format_to(out, "{}:{}", *v4, a.port());
  } else if (const auto v6 = a.ipv6()) {
    microfmt::format_to(out, "[{}", *v6);
    if (a.scope() != 0) {
      microfmt::format_to(out, "%{}", a.scope());
    }
    microfmt::format_to(out, "]:{}", a.port());
  }
}

MICROFMT_API void formatter<reloco::io::io_events>::format(reloco::io::io_events e, const sink &out) const noexcept {
  if (e.empty()) {
    out.write("none");
    return;
  }
  bool first = true;
  auto one = [&out, &first](bool set, microfmt::string_view name) noexcept {
    if (set) {
      out.write(first ? microfmt::string_view() : microfmt::string_view("|"));
      out.write(name);
      first = false;
    }
  };
  one(e.is_readable(), "readable");
  one(e.is_writable(), "writable");
  one(e.is_priority(), "priority");
  one(e.is_error(), "error");
  one(e.is_hangup(), "hangup");
}

MICROFMT_API void formatter<reloco::url_view>::format(const reloco::url_view &u, const sink &out) const noexcept {
  if (mode == 'r') {
    out.write(u.text());
    return;
  }
  out.write(u.scheme());
  out.write("://");
  if (mode != 'o') {
    if (const auto user = u.user_info()) {
      const std::size_t colon = user->find(':');
      out.write(user->substr(0, colon));
      out.write(colon == microfmt::string_view::npos ? microfmt::string_view("@") : microfmt::string_view(":***@"));
    }
  }
  out.write(u.host_and_port());
  if (mode != 'o') {
    out.write(u.path_and_query());
    if (const auto fragment = u.fragment()) {
      out.put('#');
      out.write(*fragment);
    }
  }
}

MICROFMT_API void formatter<reloco::civil_time>::format(const reloco::civil_time &t, const sink &out) const noexcept {
  const reloco::civil_text text = http ? t.to_http_date() : t.to_rfc3339();
  out.write(text.view());
}

} // namespace microfmt
