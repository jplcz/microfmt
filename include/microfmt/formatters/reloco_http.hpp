// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file reloco_http.hpp
 * @brief Formatters for the heads of reloco's HTTP messages (`reloco/http.hpp`).
 *
 * | Type | `{}` | `{:h}` |
 * |---|---|---|
 * | `http::version` | `HTTP/1.1` | |
 * | `http::request_head` | `GET /items?page=2 HTTP/1.1` | and each header on a line of its own |
 * | `http::response_head` | `HTTP/1.1 404 Not Found` | the same |
 * | `http::header` | `Content-Type: text/html` | |
 *
 * Values that log files should not hold are shown as `***`: those of `Authorization`, `Proxy-Authorization`, `Cookie`,
 * `Set-Cookie` and `X-Api-Key`. `{:H}` (and `{:r}` for a header) shows them. Control characters print as `.`, so a
 * message cannot forge lines of a log.
 */

#include "../microfmt.hpp"

#include <reloco/http.hpp>

#include <cstddef>

namespace microfmt {

namespace detail::http {

MICROFMT_API void write_safe(microfmt::string_view text, const sink &out) noexcept;

inline constexpr reloco::array<microfmt::string_view, 5> secret_names{
    {"authorization", "proxy-authorization", "cookie", "set-cookie", "x-api-key"}};
[[nodiscard]] constexpr bool is_secret(microfmt::string_view name) noexcept {
  for (const microfmt::string_view s : secret_names) {
    bool same = s.size() == name.size();
    for (std::size_t i = 0; same && i < s.size(); ++i) {
      const char c = name[i] >= 'A' && name[i] <= 'Z' ? static_cast<char>(name[i] - 'A' + 'a') : name[i];
      same = c == s[i];
    }
    if (same) {
      return true;
    }
  }
  return false;
}

MICROFMT_API void write_header(const reloco::http::header &h, bool secrets, const sink &out) noexcept;

/** @brief `h` and `H`: the headers too. */
struct head_spec {
  bool headers{false};
  bool secrets{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('h') || ctx.starts_with('H')) {
      secrets = ctx.consume() == 'H';
      headers = true;
    }
  }
  MICROFMT_API void write(const reloco::http::header_list &list, const sink &out) const noexcept;
};

} // namespace detail::http

template <> struct formatter<reloco::http::version> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(reloco::http::version v, const sink &out) const noexcept {
    out.write(v == reloco::http::version::http_1_0 ? "HTTP/1.0" : "HTTP/1.1");
  }
};

template <> struct formatter<reloco::http::header> {
  bool secrets{false};
  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('r')) {
      ctx.consume();
      secrets = true;
    }
  }
  void format(const reloco::http::header &h, const sink &out) const noexcept {
    detail::http::write_header(h, secrets, out);
  }
};

template <> struct formatter<reloco::http::request_head> : detail::http::head_spec {
  MICROFMT_API void format(const reloco::http::request_head &r, const sink &out) const noexcept;
};

template <> struct formatter<reloco::http::response_head> : detail::http::head_spec {
  MICROFMT_API void format(const reloco::http::response_head &r, const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "reloco_http.ipp"
#endif
