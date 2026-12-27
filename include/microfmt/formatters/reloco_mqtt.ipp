// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file reloco_mqtt.ipp @brief Out-of-line bodies for reloco_mqtt.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt {

namespace detail::mqtt {
[[nodiscard]] constexpr microfmt::string_view name(reloco::mqtt::event_kind k) noexcept {
  using reloco::mqtt::event_kind;
  switch (k) {
  case event_kind::connected:
    return "connected";
  case event_kind::message:
    return "message";
  case event_kind::repeated:
    return "repeated";
  case event_kind::published:
    return "published";
  case event_kind::received:
    return "received";
  case event_kind::released:
    return "released";
  case event_kind::subscribed:
    return "subscribed";
  case event_kind::unsubscribed:
    return "unsubscribed";
  case event_kind::pong:
    return "pong";
  case event_kind::closing:
    return "closing";
  }
  return "?";
}
} // namespace detail::mqtt

MICROFMT_API void formatter<reloco::mqtt::event_kind>::format(reloco::mqtt::event_kind k,
                                                              const sink &out) const noexcept {
  out.write(detail::mqtt::name(k));
}

MICROFMT_API void formatter<reloco::mqtt::event>::format(const reloco::mqtt::event &e, const sink &out) const noexcept {
  using reloco::mqtt::event_kind;
  const bool message = e.kind == event_kind::message || e.kind == event_kind::repeated;
  microfmt::format_to(out, "{}", e.kind);
  if (message) {
    out.put(' ');
    detail::protocol::write_safe(e.topic, out);
  }
  if (e.id != 0) {
    microfmt::format_to(out, " id={}", e.id);
  }
  if (message || (e.kind == event_kind::subscribed && !e.refused)) {
    microfmt::format_to(out, " qos={}", e.qos);
  }
  if (e.retained) {
    out.write(" retained");
  }
  if (e.session_present) {
    out.write(" session_present");
  }
  if (!e.client_id.empty()) {
    out.write(" client_id=");
    detail::protocol::write_safe(e.client_id, out);
  }
  if (e.keep_alive.has_value()) {
    microfmt::format_to(out, " keep_alive={}", *e.keep_alive);
  }
  if (e.expiry.has_value()) {
    microfmt::format_to(out, " expiry={}", *e.expiry);
  }
  if (!e.content_type.empty()) {
    out.write(" content_type=");
    detail::protocol::write_safe(e.content_type, out);
  }
  if (!e.response_topic.empty()) {
    out.write(" response_topic=");
    detail::protocol::write_safe(e.response_topic, out);
  }
  if (e.refused) {
    out.write(" refused");
  }
  if (e.reason != 0) {
    microfmt::format_to(out, " reason={:#04x}", static_cast<unsigned>(e.reason));
  }
  if (!e.text.empty()) {
    out.write(" \"");
    detail::protocol::write_safe(e.text, out);
    out.put('"');
  }
  if (message) {
    write(e.data, out);
  }
}

MICROFMT_API void formatter<reloco::mqtt::connect_options>::format(const reloco::mqtt::connect_options &o,
                                                                   const sink &out) const noexcept {
  if (o.client_id.empty()) {
    out.write("(any client id)");
  } else {
    detail::protocol::write_safe(o.client_id, out);
  }
  if (!o.user.empty()) {
    out.write(" user=");
    detail::protocol::write_safe(o.user, out);
    if (!o.password.empty()) {
      out.write(" password=***");
    }
  }
  if (o.will.has_value()) {
    out.write(" will=");
    detail::protocol::write_safe(o.will->topic, out);
  }
  microfmt::format_to(out, " keep_alive={}{}{}", o.keep_alive, microfmt::string_view(o.clean_session ? " clean" : ""),
                      microfmt::string_view(o.version == reloco::mqtt::version::v5 ? " v5" : ""));
}

} // namespace microfmt
