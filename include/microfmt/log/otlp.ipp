// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file otlp.ipp @brief Out-of-line bodies for otlp.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::log::detail::otlp {

using microfmt::detail::write_utf8;

template <typename W>
MICROFMT_NOINLINE void text_attribute(W &w, microfmt::string_view key, microfmt::string_view value) noexcept {
  w.begin_object();
  w.key("key").value(key);
  w.key("value").begin_object();
  w.key("stringValue");
  write_utf8(w, value);
  w.end_object();
  w.end_object();
}
/** @brief 64-bit integers are strings in OTLP's JSON. */
template <typename W>
MICROFMT_NOINLINE void number_attribute(W &w, microfmt::string_view key, std::int64_t value) noexcept {
  const buffer_sink<24> digits = microfmt::format<24>("{}", value);
  w.begin_object();
  w.key("key").value(key);
  w.key("value").begin_object();
  w.key("intValue").value(digits.view());
  w.end_object();
  w.end_object();
}

/** @brief The name of a field with that of its scope. */
using field_key = buffer_sink<64>;

template <typename W> MICROFMT_NOINLINE void text_field(W &w, const field_key &key, const field_ref &f) noexcept {
  buffer_sink<96> text;
  f.print(text.as_sink());
  text_attribute(w, key.view(), microfmt::detail::without_cut_character(text.view()));
}
template <typename W>
MICROFMT_NOINLINE void field_attribute(W &w, microfmt::string_view scope, const field_ref &f) noexcept {
  const field_key key = microfmt::format<64>("{}.{}", scope, f.name());
  constexpr auto most = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
  if (f.type() == field_ref::kind::signed_integer) {
    number_attribute(w, key.view(), f.as_signed());
  } else if (f.type() == field_ref::kind::unsigned_integer && f.as_unsigned() <= most) {
    number_attribute(w, key.view(), static_cast<std::int64_t>(f.as_unsigned()));
  } else if (f.type() == field_ref::kind::boolean) {
    w.begin_object();
    w.key("key").value(key.view());
    w.key("value").begin_object();
    w.key("boolValue").value(f.as_bool());
    w.end_object();
    w.end_object();
  } else {
    text_field(w, key, f); // OTLP has no unsigned integers beyond that: as text
  }
}

template <typename W> MICROFMT_NOINLINE void write_nanoseconds(W &w, const wall_time &t) noexcept {
  const buffer_sink<32> nanos = microfmt::format<32>("{}{:09}", t.seconds, t.nanoseconds);
  w.value(nanos.view());
}

MICROFMT_NOINLINE inline void write_location(reloco::json_writer &w, reloco::call_location_ref where) noexcept {
  const reloco::call_location loc = where.value();
  text_attribute(w, "code.file.path", microfmt::string_view(loc.file));
  number_attribute(w, "code.line.number", loc.line);
}

[[nodiscard]] inline reloco::result<void> build(reloco::buffer_sink &out, const log_msg &msg, wall_clock clock,
                                                microfmt::string_view payload) noexcept {
  reloco::json_writer w(out);
  w.begin_object();
  if (clock != nullptr) {
    if (const auto now = clock()) {
      w.key("timeUnixNano");
      write_nanoseconds(w, *now);
    }
  }
  w.key("severityNumber").value(otlp_severity(msg.lvl));
  w.key("severityText").value(to_string_view(msg.lvl));
  w.key("body").begin_object();
  w.key("stringValue");
  write_utf8(w, payload);
  w.end_object();
  w.key("attributes").begin_array();
  if (!msg.logger_name.empty()) {
    text_attribute(w, "logger.name", msg.logger_name);
  }
  if (msg.loc.has_value()) {
    write_location(w, msg.loc);
  }
  if (msg.scope.has_value()) {
    const std::size_t depth = msg.scope.value().depth();
    for (std::size_t i = 0; i < depth; ++i) {
      const scope_node &s = msg.scope.value().at(i);
      const auto one = [&w, &s](const field_ref &f) noexcept { field_attribute(w, s.name(), f); };
      s.visit(one);
    }
  }
  w.end_array();
  w.end_object();
  return w.finish();
}

} // namespace microfmt::log::detail::otlp

namespace microfmt::log {

MICROFMT_API microfmt::string_view encode_otlp_record(span<char> buffer RELOCO_LIFETIMEBOUND, const log_msg &msg,
                                                      wall_clock clock) noexcept {
  for (std::size_t n = msg.payload.size() < 1024 ? msg.payload.size() : 1024;; n /= 2) {
    reloco::buffer_sink out(buffer.as_writable_bytes());
    if (detail::otlp::build(out, msg, clock, detail::utf8_prefix(msg.payload, n))) {
      return microfmt::string_view(span<const char>(buffer.first(out.text().size())));
    }
    if (n == 0) {
      return {};
    }
  }
}

MICROFMT_API microfmt::string_view otlp_prefix(span<char> buffer RELOCO_LIFETIMEBOUND,
                                               const otlp_resource &from) noexcept {
  constexpr microfmt::string_view before{R"({"resourceLogs":[{"resource":{"attributes":)"};
  constexpr microfmt::string_view after{R"(},"scopeLogs":[{"scope":{"name":"microfmt"},"logRecords":[)"};
  if (buffer.size() < before.size() + after.size()) {
    return {};
  }
  buffer.first(before.size()).copy_from(before.as_span());
  reloco::buffer_sink out(
      buffer.subspan(before.size(), buffer.size() - before.size() - after.size()).as_writable_bytes());
  reloco::json_writer w(out);
  w.begin_array();
  auto attribute = [&w](microfmt::string_view key, microfmt::string_view value) noexcept {
    if (!value.empty()) {
      detail::otlp::text_attribute(w, key, value);
    }
  };
  attribute("service.name", from.service_name);
  attribute("service.version", from.service_version);
  attribute("service.instance.id", from.service_instance);
  attribute("host.name", from.host_name);
  w.end_array();
  if (!w.finish()) {
    return {};
  }
  const std::size_t used = before.size() + out.text().size();
  buffer.subspan(used, after.size()).copy_from(after.as_span());
  return microfmt::string_view(span<const char>(buffer.first(used + after.size())));
}

} // namespace microfmt::log
