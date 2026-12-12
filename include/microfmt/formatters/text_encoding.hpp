// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file text_encoding.hpp
 * @brief Views that write text escaped for another language: URL percent-encoding, CSV fields, POSIX shell words.
 *
 * Each view borrows its text and writes runs that need no change with a single sink call. For C-style escapes
 * see `escaped.hpp`, for JSON strings `json.hpp`, for base64/base32 `base_views.hpp`.
 */

#include "../microfmt.hpp"
#include <cstddef>
#include <cstdint>

namespace microfmt {

// ============================================================================
// Percent-encoding (RFC 3986)
// ============================================================================

/** @brief Which characters `percent_encoded` leaves as they are. */
enum class percent_mode : uint8_t {
  component, ///< RFC 3986 unreserved only (`A-Z a-z 0-9 - . _ ~`): a query value, a path segment.
  path,      ///< As `component`, and `/` too: a whole path.
  form,      ///< `application/x-www-form-urlencoded` (WHATWG): `A-Z a-z 0-9 * - . _`, space as `+`.
};

/** @brief Text written with URL percent-encoding; see `percent_encoded`. */
struct RELOCO_POINTER percent_encoded_view {
  microfmt::string_view text;
  percent_mode mode{percent_mode::component};
};

/**
 * @brief Writes @p text percent-encoded: every byte outside the set @p mode keeps becomes `%XX` (upper-case hex).
 * @details Bytes are encoded one by one, so UTF-8 text comes out as RFC 3986 expects (`é` -> `%C3%A9`).
 * `percent_encoded("a b&c")` -> `a%20b%26c`; with `percent_mode::form` -> `a+b%26c`.
 */
[[nodiscard]] constexpr percent_encoded_view percent_encoded(microfmt::string_view text RELOCO_LIFETIMEBOUND,
                                                             percent_mode mode = percent_mode::component) noexcept {
  return percent_encoded_view{text, mode};
}

namespace detail {

constexpr bool is_ascii_alnum(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

constexpr bool percent_keeps(char c, percent_mode mode) noexcept {
  if (is_ascii_alnum(c) || c == '-' || c == '.' || c == '_') {
    return true;
  }
  switch (mode) {
  case percent_mode::component:
    return c == '~';
  case percent_mode::path:
    return c == '~' || c == '/';
  case percent_mode::form:
    return c == '*';
  }
  return false;
}

/** @brief Writes @p text, passing runs of characters for which @p keep is true through in one call each. */
template <typename Keep, typename Escape>
void write_runs(const sink &out, microfmt::string_view text, const Keep &keep, const Escape &escape) noexcept {
  std::size_t start = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (!keep(text[i])) {
      if (i > start) {
        out.write(text.substr(start, i - start));
      }
      escape(text[i]);
      start = i + 1;
    }
  }
  if (text.size() > start) {
    out.write(text.substr(start));
  }
}

} // namespace detail

template <> struct formatter<percent_encoded_view> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const percent_encoded_view &v, const sink &out) const noexcept {
    const percent_mode mode = v.mode;
    detail::write_runs(
        out, v.text, [mode](char c) noexcept { return detail::percent_keeps(c, mode); },
        [mode, &out](char c) noexcept {
          if (mode == percent_mode::form && c == ' ') {
            out.put('+');
            return;
          }
          out.put('%');
          detail::format_unsigned<detail::radix::hex>(out, static_cast<uint8_t>(c), true, 2);
        });
  }
};

// ============================================================================
// CSV fields (RFC 4180)
// ============================================================================

/** @brief One CSV field; see `csv_field`. */
struct RELOCO_POINTER csv_field_view {
  microfmt::string_view text;
  char separator{','};
  bool always_quote{false};
};

/**
 * @brief Writes @p text as one CSV field (RFC 4180): quoted when it holds the @p separator, a `"`, a line break,
 * or leading or trailing spaces (which some readers trim), with each `"` doubled; otherwise as it is.
 * @details `csv_field("say \"hi\", Bob")` -> `"say ""hi"", Bob"`. Pass `'\t'` for TSV-like output and
 * @p always_quote to quote every field. Writing the separators between fields and the line ends is the caller's.
 * Spreadsheet formula injection (fields starting with `=`, `+`, `-`, `@`) is not this view's concern.
 */
[[nodiscard]] constexpr csv_field_view csv_field(microfmt::string_view text RELOCO_LIFETIMEBOUND, char separator = ',',
                                                 bool always_quote = false) noexcept {
  return csv_field_view{text, separator, always_quote};
}

template <> struct formatter<csv_field_view> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const csv_field_view &v, const sink &out) const noexcept {
    const microfmt::string_view text = v.text;
    bool quote = v.always_quote || (!text.empty() && (text.front() == ' ' || text.back() == ' '));
    for (std::size_t i = 0; i < text.size() && !quote; ++i) {
      const char c = text[i];
      quote = c == v.separator || c == '"' || c == '\n' || c == '\r';
    }
    if (!quote) {
      out.write(text);
      return;
    }
    out.put('"');
    detail::write_runs(
        out, text, [](char c) noexcept { return c != '"'; }, [&out](char) noexcept { out.write("\"\""); });
    out.put('"');
  }
};

// ============================================================================
// POSIX shell words
// ============================================================================

/** @brief One shell word; see `shell_quoted`. */
struct RELOCO_POINTER shell_quoted_view {
  microfmt::string_view text;
};

/**
 * @brief Writes @p text as one word for a POSIX shell (`sh`, `bash`, `zsh`), like Python's `shlex.quote`: as it is
 * when it only holds `A-Z a-z 0-9 _ @ % + = : , . / -`, otherwise in single quotes, with each `'` written as
 * `'"'"'`. The empty string becomes `''`.
 * @details `shell_quoted("my file's.txt")` -> `'my file'"'"'s.txt'`. Within single quotes nothing is expanded, so
 * any bytes are safe, including newlines and non-ASCII. Not for `cmd.exe` or PowerShell.
 */
[[nodiscard]] constexpr shell_quoted_view shell_quoted(microfmt::string_view text RELOCO_LIFETIMEBOUND) noexcept {
  return shell_quoted_view{text};
}

namespace detail {

constexpr bool shell_safe(char c) noexcept {
  return is_ascii_alnum(c) || c == '_' || c == '@' || c == '%' || c == '+' || c == '=' || c == ':' || c == ',' ||
         c == '.' || c == '/' || c == '-';
}

} // namespace detail

template <> struct formatter<shell_quoted_view> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const shell_quoted_view &v, const sink &out) const noexcept {
    const microfmt::string_view text = v.text;
    bool safe = !text.empty();
    for (std::size_t i = 0; i < text.size() && safe; ++i) {
      safe = detail::shell_safe(text[i]);
    }
    if (safe) {
      out.write(text);
      return;
    }
    out.put('\'');
    detail::write_runs(
        out, text, [](char c) noexcept { return c != '\''; }, [&out](char) noexcept { out.write("'\"'\"'"); });
    out.put('\'');
  }
};

} // namespace microfmt
