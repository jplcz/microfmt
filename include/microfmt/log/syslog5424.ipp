// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file syslog5424.ipp @brief Out-of-line bodies for syslog5424.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::log::detail::syslog5424 {

/** @brief A header field: printable ASCII without spaces, at most @p most characters, `-` when empty. */
inline void write_field(microfmt::string_view text, std::size_t most, const sink &out) noexcept {
  if (text.empty()) {
    out.put('-');
  }
  for (const char c : text.substr(0, most)) {
    out.put(c > 0x20 && c < 0x7F ? c : '_');
  }
}

/** @brief Escapes what is printed through it for a value. */
class RELOCO_POINTER param_writer {
public:
  explicit param_writer(const sink &out RELOCO_LIFETIMEBOUND) noexcept : out_(out) {}
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&param_writer::write>(*this); }
  void write(microfmt::string_view text) noexcept {
    for (const char c : text) {
      if (c == '"' || c == '\\' || c == ']') {
        out_.put('\\');
      }
      out_.put(c);
    }
  }

private:
  const sink &out_;
};

/** @brief ` name="value"`, with `"`, `\` and `]` escaped. */
inline void write_param(microfmt::string_view name, microfmt::string_view value, const sink &out) noexcept {
  microfmt::format_to(out, " {}=\"", name);
  param_writer(out).write(value);
  out.put('"');
}

/** @brief ` conn.id="7"` for every field of every scope. */
inline void write_scopes(const scope_node &innermost, const sink &out) noexcept {
  const std::size_t depth = innermost.depth();
  for (std::size_t i = 0; i < depth; ++i) {
    const scope_node &s = innermost.at(i);
    const auto one = [&out, &s](const field_ref &f) noexcept {
      out.put(' ');
      // A name is at most 32 characters, without `=`, `]` and `"`.
      std::size_t room = 32;
      for (const microfmt::string_view part : {s.name(), microfmt::string_view("."), f.name()}) {
        for (const char c : part.substr(0, room)) {
          out.put(c > 0x20 && c < 0x7F && c != '=' && c != ']' && c != '"' ? c : '_');
        }
        room -= part.size() < room ? part.size() : room;
      }
      out.write("=\"");
      param_writer value(out);
      f.print(value.as_sink());
      out.put('"');
    };
    s.visit(one);
  }
}

} // namespace microfmt::log::detail::syslog5424

namespace microfmt::log {

MICROFMT_API microfmt::string_view encode_syslog5424(span<char> buffer RELOCO_LIFETIMEBOUND,
                                                     const syslog_identity &from, const log_msg &msg,
                                                     syslog_framing framing,
                                                     reloco::optional_ref<const log_meta> meta) noexcept {
  namespace d = detail::syslog5424;
  if (buffer.size() <= d::count_room + 1) {
    return {};
  }
  const std::size_t end = framing == syslog_framing::newline ? buffer.size() - 1 : buffer.size();
  const std::size_t room = end - d::count_room < 65535U ? end - d::count_room : 65535U;
  span<char> body = buffer.subspan(d::count_room, room);

  counting_sink length;
  const auto head = [&](const sink &out, bool with_sd) noexcept {
    microfmt::format_to(out, "<{}>1 ", static_cast<unsigned>(from.facility) * 8U + syslog_severity(msg.lvl));
    const reloco::optional<wall_time> now = from.clock != nullptr ? from.clock() : reloco::optional<wall_time>();
    if (now) {
      microfmt::format_to(out, "{} ", rfc3339(now->seconds, now->nanoseconds, 3));
    } else {
      out.write("- ");
    }
    d::write_field(from.hostname, 255, out);
    out.put(' ');
    d::write_field(from.app, 48, out);
    out.put(' ');
    d::write_field(from.process, 128, out);
    out.put(' ');
    d::write_field(msg.logger_name, 32, out);
    out.put(' ');
    if (!with_sd || from.sd_id.empty() || (!msg.loc.has_value() && !meta.has_value() && !msg.scope.has_value())) {
      out.put('-');
    } else {
      out.put('[');
      d::write_field(from.sd_id, 32, out);
      if (msg.loc.has_value()) {
        const reloco::call_location loc = msg.loc.value();
        d::write_param("file", microfmt::string_view(loc.file), out);
        microfmt::format_to(out, " line=\"{}\"", loc.line);
      }
      if (meta.has_value()) {
        const log_meta &m = meta.value();
        microfmt::format_to(out, " pid=\"{}\" tid=\"{}\"", m.pid, m.tid);
        if (m.cpu != no_cpu) {
          microfmt::format_to(out, " cpu=\"{}\"", m.cpu);
        }
      }
      if (msg.scope.has_value()) {
        d::write_scopes(msg.scope.value(), out);
      }
      out.put(']');
    }
    out.put(' ');
  };
  bool with_sd = true;
  head(length.as_sink(), with_sd);
  if (reloco::saturating_sum(length.count(), 1U) > room) { // a long file name must not cost the message
    with_sd = false;
    length = counting_sink();
    head(length.as_sink(), with_sd);
    if (reloco::saturating_sum(length.count(), 1U) > room) {
      return {};
    }
  }
  span_sink writer(body);
  head(writer.as_sink(), with_sd);
  std::size_t used = writer.size();
  // The message, copied by hand to use every byte.
  std::size_t fits = msg.payload.size() < room - used ? msg.payload.size() : room - used;
  while (fits > 0 && fits < msg.payload.size() && (static_cast<unsigned char>(msg.payload[fits]) & 0xC0U) == 0x80U) {
    --fits;
  }
  for (std::size_t i = 0; i < fits; ++i) {
    const char c = msg.payload[i];
    body[used++] = framing == syslog_framing::newline && (c == '\n' || c == '\r') ? ' ' : c;
  }
  std::size_t begin = d::count_room;
  if (framing == syslog_framing::newline) {
    buffer[d::count_room + used] = '\n';
    ++used;
  } else if (framing == syslog_framing::octet_counted) {
    buffer[--begin] = ' ';
    for (std::size_t n = used; n != 0; n /= 10U) {
      buffer[--begin] = static_cast<char>('0' + n % 10U);
    }
  }
  return microfmt::string_view(span<const char>(buffer.subspan(begin, d::count_room - begin + used)));
}

} // namespace microfmt::log
