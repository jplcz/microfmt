// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file reloco_coap.ipp @brief Out-of-line bodies for reloco_coap.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt {

namespace detail::coap {
[[nodiscard]] constexpr microfmt::string_view name(reloco::coap::code c) noexcept {
  using reloco::coap::code;
  switch (c) {
  case code::empty:
    return "Empty";
  case code::get:
    return "GET";
  case code::post:
    return "POST";
  case code::put:
    return "PUT";
  case code::remove:
    return "DELETE";
  case code::fetch:
    return "FETCH";
  case code::patch:
    return "PATCH";
  case code::ipatch:
    return "iPATCH";
  case code::created:
    return "Created";
  case code::deleted:
    return "Deleted";
  case code::valid:
    return "Valid";
  case code::changed:
    return "Changed";
  case code::content:
    return "Content";
  case code::continue_:
    return "Continue";
  case code::bad_request:
    return "Bad Request";
  case code::unauthorized:
    return "Unauthorized";
  case code::bad_option:
    return "Bad Option";
  case code::forbidden:
    return "Forbidden";
  case code::not_found:
    return "Not Found";
  case code::method_not_allowed:
    return "Method Not Allowed";
  case code::not_acceptable:
    return "Not Acceptable";
  case code::request_entity_incomplete:
    return "Request Entity Incomplete";
  case code::precondition_failed:
    return "Precondition Failed";
  case code::request_entity_too_large:
    return "Request Entity Too Large";
  case code::unsupported_content_format:
    return "Unsupported Content-Format";
  case code::internal_server_error:
    return "Internal Server Error";
  case code::not_implemented:
    return "Not Implemented";
  case code::bad_gateway:
    return "Bad Gateway";
  case code::service_unavailable:
    return "Service Unavailable";
  case code::gateway_timeout:
    return "Gateway Timeout";
  case code::proxying_not_supported:
    return "Proxying Not Supported";
  }
  return {};
}
} // namespace detail::coap

MICROFMT_API void formatter<reloco::coap::type>::format(reloco::coap::type t, const sink &out) const noexcept {
  constexpr reloco::array<microfmt::string_view, 4> names{{"CON", "NON", "ACK", "RST"}};
  out.write(names[static_cast<std::size_t>(t) & 3U]);
}

MICROFMT_API void formatter<reloco::coap::code>::format(reloco::coap::code c, const sink &out) const noexcept {
  const microfmt::string_view name = detail::coap::name(c);
  const auto v = static_cast<unsigned>(c);
  if (v < 0x20 && !name.empty()) {
    out.write(name);
    return;
  }
  microfmt::format_to(out, "{}.{:02d}", v >> 5U, v & 31U);
  if (!name.empty()) {
    out.put(' ');
    out.write(name);
  }
}

MICROFMT_API void formatter<reloco::coap::message>::format(const reloco::coap::message &m,
                                                           const sink &out) const noexcept {
  microfmt::format_to(out, "{} {}", m.type(), m.code());
  bool path = false;
  bool query = false;
  auto options = m.options();
  for (auto o = options.next(); o && o->has_value(); o = options.next()) { // the path comes first, as they are sorted
    const auto number = static_cast<reloco::coap::option>((*o)->number);
    if (number == reloco::coap::option::uri_path) {
      out.write(path ? "/" : " /");
      path = true;
    } else if (number == reloco::coap::option::uri_query) {
      out.write(query ? "&" : path ? "?" : " /?");
      query = true;
    } else {
      continue;
    }
    detail::protocol::write_safe((*o)->text(), out);
  }
  if (!path && !query && reloco::coap::is_request(m.code())) {
    out.write(" /");
  }
  microfmt::format_to(out, " id={}", m.id());
  if (!m.token().bytes().empty()) {
    out.write(" token=");
    detail::protocol::write_hex(m.token().bytes(), out);
  }
  write(m.payload(), out);
}

} // namespace microfmt
