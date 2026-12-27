// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file reloco_http.ipp @brief Out-of-line bodies for reloco_http.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::detail::http {

MICROFMT_API void write_safe(microfmt::string_view text, const sink &out) noexcept {
  std::size_t clean = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if ((c < 0x20U && c != '\t') || c == 0x7FU) {
      out.write(text.substr(clean, i - clean));
      out.put('.');
      clean = i + 1;
    }
  }
  out.write(text.substr(clean));
}

MICROFMT_API void write_header(const reloco::http::header &h, bool secrets, const sink &out) noexcept {
  write_safe(h.name, out);
  out.write(": ");
  if (!secrets && is_secret(h.name)) {
    out.write("***");
  } else {
    write_safe(h.value, out);
  }
}

MICROFMT_API void head_spec::write(const reloco::http::header_list &list, const sink &out) const noexcept {
  if (headers) {
    for (const reloco::http::header &h : list.all()) {
      out.put('\n');
      write_header(h, secrets, out);
    }
  }
}

} // namespace microfmt::detail::http

namespace microfmt {

MICROFMT_API void formatter<reloco::http::request_head>::format(const reloco::http::request_head &r,
                                                                const sink &out) const noexcept {
  detail::http::write_safe(r.method, out);
  out.put(' ');
  detail::http::write_safe(r.target, out);
  microfmt::format_to(out, " {}", r.version);
  write(r.headers, out);
}

MICROFMT_API void formatter<reloco::http::response_head>::format(const reloco::http::response_head &r,
                                                                 const sink &out) const noexcept {
  microfmt::format_to(out, "{} {} ", r.version, r.status);
  detail::http::write_safe(r.reason.empty() ? reloco::http::reason_phrase(r.status) : r.reason, out);
  write(r.headers, out);
}

} // namespace microfmt
