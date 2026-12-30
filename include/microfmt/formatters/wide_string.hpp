// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file wide_string.hpp
 * @brief UTF-16 and UTF-32 strings (`char16_t`, `char32_t`, `wchar_t`) written as UTF-8.
 *
 * Covers `reloco::basic_string_view<C>` (and with `formatters/reloco.hpp` the owning reloco strings),
 * `std::u16string_view`/`std::u32string_view`, and literals and null-terminated pointers wrapped in
 * `as_wide_string(...)`: `format("{}", as_wide_string(u"text"))`. Arguments are decayed before the formatter is
 * looked up, so a bare `u"text"` is a `const char16_t *`, which keeps printing as a pointer: giving it a string
 * formatter in this optional header would make the same call print differently depending on which headers a file
 * includes. Single wide characters keep printing as their numeric value for the same reason.
 *
 * `char16_t` and a 2-byte `wchar_t` (Windows, `-fshort-wchar`) are UTF-16, `char32_t` and a 4-byte `wchar_t` are
 * UTF-32. Malformed input (an unpaired surrogate, a value past U+10FFFF) is written as U+FFFD; `{:?}` writes a
 * quoted, escaped literal instead, with every non-ASCII code point as `\u{hex}`, so an unpaired surrogate shows
 * up as `\u{d800}` (a valid code point never is a surrogate).
 *
 * Nothing here needs the C++ runtime's wide-character support (`wcslen`, `std::char_traits<wchar_t>`), which
 * freestanding and small embedded runtimes often omit: lengths are counted here and only `data()`/`size()` of
 * the views are used. `std::wstring_view` is the exception and is formatted only when
 * `MICROFMT_HAS_STD_WSTRING_VIEW` is 1; it is detected from the standard library and can be defined by the user.
 */

#include "../microfmt.hpp"
#include <cstddef>
#include <cstdint>
#include <reloco/utf.hpp>
#include <string_view>
#include <type_traits>

#ifndef MICROFMT_HAS_STD_WSTRING_VIEW
#if defined(_MSC_VER)
#define MICROFMT_HAS_STD_WSTRING_VIEW 1
#elif defined(_LIBCPP_VERSION)
#if defined(_LIBCPP_HAS_NO_WIDE_CHARACTERS)
#define MICROFMT_HAS_STD_WSTRING_VIEW 0
#elif defined(_LIBCPP_HAS_WIDE_CHARACTERS)
#define MICROFMT_HAS_STD_WSTRING_VIEW _LIBCPP_HAS_WIDE_CHARACTERS
#else
#define MICROFMT_HAS_STD_WSTRING_VIEW 1
#endif
#elif defined(__GLIBCXX__)
#if defined(_GLIBCXX_USE_WCHAR_T)
#define MICROFMT_HAS_STD_WSTRING_VIEW 1
#else
#define MICROFMT_HAS_STD_WSTRING_VIEW 0
#endif
#else
#define MICROFMT_HAS_STD_WSTRING_VIEW 0
#endif
#endif

namespace microfmt {

namespace detail {

/** @brief `char16_t`, `char32_t` or `wchar_t` (2 or 4 bytes): the code unit types of this header. */
template <typename C>
inline constexpr bool is_wide_char_v =
    (std::is_same_v<C, char16_t> || std::is_same_v<C, char32_t> || std::is_same_v<C, wchar_t>) &&
    (sizeof(C) == 2 || sizeof(C) == 4);

/** @brief One decoded code point; when `valid` is false, `code_point` is the offending code unit. */
struct wide_decoded {
  char32_t code_point;
  std::size_t length;
  bool valid;
};

template <typename C> constexpr wide_decoded decode_wide(span<const C> text, std::size_t pos) noexcept {
  if constexpr (sizeof(C) == 2) {
    const auto d = reloco::decode_utf16(text, pos);
    if (!d.valid) {
      return {static_cast<char32_t>(static_cast<std::uint16_t>(text[pos])), 1, false};
    }
    return {d.code_point, d.length, true};
  } else {
    const auto cp = static_cast<char32_t>(static_cast<std::uint32_t>(text[pos]));
    return {cp, 1, reloco::is_unicode_scalar(cp)};
  }
}

/** @brief Collects output in a small local buffer so a long string costs few sink calls. */
class RELOCO_POINTER utf8_batch {
public:
  explicit utf8_batch(const sink &out RELOCO_LIFETIMEBOUND) noexcept : out_(out) {}
  utf8_batch(const utf8_batch &) = delete;
  utf8_batch &operator=(const utf8_batch &) = delete;
  ~utf8_batch() { flush(); }

  void put(char c) noexcept {
    if (used_ == buf_.size()) {
      flush();
    }
    buf_[used_++] = c;
  }
  void write(microfmt::string_view s) noexcept {
    for (char c : s) {
      put(c);
    }
  }
  void flush() noexcept {
    if (used_ != 0) {
      out_.write(microfmt::string_view(span<const char>(buf_).first(used_)));
      used_ = 0;
    }
  }

private:
  const sink &out_;
  reloco::array<char, 64> buf_{};
  std::size_t used_ = 0;
};

template <typename C> void write_wide(const sink &out, span<const C> text, bool debug) noexcept {
  utf8_batch batch(out);
  if (debug) {
    batch.put('"');
  }
  std::size_t pos = 0;
  while (pos < text.size()) {
    const wide_decoded d = decode_wide(text, pos);
    pos += d.length;
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
    if (debug) {
      if (d.valid && d.code_point < 0x80) {
        batch.flush();
        write_escaped_char(out, static_cast<char>(d.code_point), '"', true);
      } else {
        batch.write("\\u{");
        batch.flush();
        format_unsigned<radix::hex>(out, static_cast<std::uint32_t>(d.code_point), false, 0);
        batch.put('}');
      }
      continue;
    }
#endif
    const auto encoded = reloco::encode_utf8(d.valid ? d.code_point : char32_t{0xFFFD});
    batch.write(encoded.view());
  }
  if (debug) {
    batch.put('"');
  }
}

/** @brief Shared `parse` (the `{:?}` flag) and `format` of every formatter in this header. */
struct wide_string_formatter_base {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
  bool debug{false};

  constexpr void parse(format_parse_context &ctx) noexcept { debug = ctx.consume_debug_flag(); }
#else
  static constexpr bool debug = false;

  constexpr void parse(format_parse_context &) noexcept {}
#endif

  template <typename C> void format_units(span<const C> text, const sink &out) const noexcept {
    write_wide(out, text, debug);
  }
};

/** @brief The units of @p text before its first NUL (all of them if there is none). */
template <typename C> constexpr span<const C> until_nul(span<const C> text RELOCO_LIFETIMEBOUND) noexcept {
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == C{}) {
      return text.first(i);
    }
  }
  return text;
}

} // namespace detail

/** @brief A wide string given as pointer and length, or as a null-terminated pointer; see `as_wide_string`. */
template <typename C> struct RELOCO_POINTER wide_string_view {
  span<const C> units;
  bool is_null{false};
};

/**
 * @brief Formats the null-terminated wide string @p str (`(null)` for a null pointer) as UTF-8.
 * @details Counts its length here, without `wcslen`. Like `reloco::basic_string_view(const CharT *)`, this trusts
 * @p str to be terminated.
 */
// a null-terminated string has no size: its length is found by walking to the terminator. Unsafe: prefer a span or
// an array (a literal).
// A generic P (a pointer to a wide character) rather than `const C *`, so an array (a literal) picks the more
// specialized array overload below instead of being ambiguous with this one.
template <typename P, typename C = std::remove_const_t<std::remove_pointer_t<P>>,
          std::enable_if_t<std::is_pointer_v<P> && detail::is_wide_char_v<C>, int> = 0>
RELOCO_UNSAFE("str is null or a NUL-terminated string that outlives the view")
[[nodiscard]] constexpr wide_string_view<C> as_wide_string(P str RELOCO_LIFETIMEBOUND) noexcept {
  if (str == nullptr) {
    return {span<const C>(), true};
  }
  std::size_t n = 0;
  while (str[n] != C{}) {
    ++n;
  }
  RELOCO_UNSAFE("n counts the characters of str that were found before its NUL or the limit") {
    return {span<const C>(str, n), false};
  }
}

/** @brief Formats the @p length code units at @p str as UTF-8 (NULs included). Unsafe: prefer a span. */
template <typename C, std::enable_if_t<detail::is_wide_char_v<C>, int> = 0>
RELOCO_UNSAFE("str points to length readable code units that outlive the view")
[[nodiscard]] constexpr wide_string_view<C> as_wide_string(const C *str RELOCO_LIFETIMEBOUND,
                                                           std::size_t length) noexcept {
  return {span<const C>(str, length), false};
}

/** @brief Formats a wide character array (a literal: `u"text"`) up to its first NUL, or all of it if it has none. */
template <typename C, std::size_t N, std::enable_if_t<detail::is_wide_char_v<C>, int> = 0>
[[nodiscard]] constexpr wide_string_view<C> as_wide_string(const C (&str RELOCO_LIFETIMEBOUND)[N]) noexcept {
  const span<const C> units(str);
  std::size_t n = 0;
  while (n < units.size() && units[n] != C{}) {
    ++n;
  }
  return {units.first(n), false};
}

/** @brief Formats the code units of @p units as UTF-8 (NULs included). */
template <typename C, std::enable_if_t<detail::is_wide_char_v<C>, int> = 0>
[[nodiscard]] constexpr wide_string_view<C> as_wide_string(span<const C> units RELOCO_LIFETIMEBOUND) noexcept {
  return {units, false};
}

template <typename C> struct formatter<wide_string_view<C>> : detail::wide_string_formatter_base {
  void format(const wide_string_view<C> &s, const sink &out) const noexcept {
    if (s.is_null) {
      format_units(detail::until_nul(span<const char32_t>(U"(null)")), out);
      return;
    }
    format_units(s.units, out);
  }
};

template <typename C, typename Traits>
struct formatter<reloco::basic_string_view<C, Traits>, std::enable_if_t<detail::is_wide_char_v<C>>>
    : detail::wide_string_formatter_base {
  void format(const reloco::basic_string_view<C, Traits> &s, const sink &out) const noexcept {
    format_units(s.as_span(), out);
  }
};

// std::basic_string_view interop formatters for user code
template <> struct formatter<std::u16string_view> : detail::wide_string_formatter_base {
  void format(std::u16string_view s, const sink &out) const noexcept { format_units(span<const char16_t>(s), out); }
};

template <> struct formatter<std::u32string_view> : detail::wide_string_formatter_base {
  void format(std::u32string_view s, const sink &out) const noexcept { format_units(span<const char32_t>(s), out); }
};

#if MICROFMT_HAS_STD_WSTRING_VIEW
template <> struct formatter<std::wstring_view> : detail::wide_string_formatter_base {
  void format(std::wstring_view s, const sink &out) const noexcept { format_units(span<const wchar_t>(s), out); }
};
#endif

} // namespace microfmt
