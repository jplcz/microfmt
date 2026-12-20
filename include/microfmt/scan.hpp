// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file scan.hpp
 * @brief `scan` / `scan_prefix`: read several values out of text with the same `{}` language `format` uses.
 *
 * `scan("example.org:8080", "{}:{}", host, port)` is the reverse of `format_to(out, "{}:{}", host, port)`.
 * No heap, no exceptions, no locale. Errors say what went wrong and at which byte offset.
 *
 * Built in: integers (`d x X b o i`, `#` accepts a prefix), `bool`, `char`, `microfmt::string_view` (`{}` reads up
 * to whitespace or the next literal; `{:q}` reads a `"quoted"` token). `float`/`double` targets appear when
 * `parsing/number_parse_float.hpp` is included too (in either order). Opt-in header `scan_reloco.hpp` adds owning
 * `reloco::string` and `via_from_str`. To scan your own type, specialize `microfmt::scanner<T>` (see below). Guide:
 * docs/scanning.md.
 */

#include "microfmt.hpp"
#include "parsing/number_parse.hpp"
#include <cstddef>
#include <cstdint>
#include <reloco/expected.hpp>
#include <reloco/span.hpp>
#include <type_traits>
#include <utility>

namespace microfmt {

/** @brief Why a scan failed. */
enum class scan_errc : std::uint8_t {
  mismatch,      ///< A literal character of the format string did not match the input.
  eof,           ///< The input ended before the format string was satisfied.
  invalid_value, ///< A field's scanner rejected the text (see `scan_error::detail` for numbers).
  bad_format,    ///< Malformed format string, bad spec, or an argument index out of range.
  out_of_memory, ///< An owning target (e.g. `reloco::string`) could not allocate.
  trailing,      ///< `scan` only: input is left over after the format string was fully matched.
};

/** @brief Failure code, the input byte offset where it happened, and the 0-based `{}` field involved. */
struct scan_error {
  scan_errc code{scan_errc::mismatch};
  std::size_t offset{0};
  std::size_t arg{0};
  number_errc detail{number_errc::empty}; ///< Only meaningful for `invalid_value` raised by a number scanner.
};

/** @brief A successful scan: how many input bytes were consumed. */
struct scan_result {
  std::size_t consumed{0};
};

/**
 * @brief What a scanner may know about the text after its field.
 *
 * A text field (`string_view`) has no natural end, so it stops at `stop` (the format string's next literal
 * character) or at whitespace, whichever comes first.
 */
struct scan_context {
  bool has_stop{false};
  char stop{'\0'};
};

/**
 * @brief Customization point: how to read a `T`. Undefined for types that cannot be scanned.
 *
 * A specialization provides:
 * @code
 * constexpr void parse(format_parse_context &ctx) noexcept;   // consume the spec after ':'
 * reloco::expected<std::size_t, scan_error>
 * scan(microfmt::string_view in, T &out, const scan_context &ctx) const noexcept; // bytes used, or an error
 * @endcode
 * `scan_error::offset` is relative to `in`; `scan` rewrites it to be absolute and fills in `arg`.
 */
template <typename T, typename Enable = void> struct scanner;

/** @brief Marker base for argument wrappers (e.g. `via_from_str`) that may be passed as temporaries to `scan`. */
struct scan_wrapper {};

namespace detail {

using scan_outcome = reloco::expected<std::size_t, scan_error>;
using scan_fn = scan_outcome (*)(void *target, microfmt::string_view spec, microfmt::string_view in,
                                 const scan_context &ctx) noexcept;

/** One scan target, type-erased: it borrows the target exclusively, as `&mut T`, for as long as it lives. */
class RELOCO_POINTER scan_arg {
public:
  template <typename U>
  explicit scan_arg(U &target RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : target_(static_cast<void *>(std::addressof(target))), fn_(&thunk<std::remove_cv_t<U>>) {}

  /** Scans @p in into the target according to @p spec. */
  [[nodiscard]] scan_outcome scan(microfmt::string_view spec, microfmt::string_view in,
                                  const scan_context &ctx) const noexcept {
    return fn_(target_.get(), spec, in, ctx);
  }

private:
  // The target the constructor stored for thunk<T>: a T.
  template <typename T> [[nodiscard]] static T &target_of(void *target RELOCO_LIFETIMEBOUND) noexcept {
    RELOCO_UNSAFE("thunk<T> is paired only with the address of a T, stored by the constructor, which keeps it "
                  "borrowed (lifetime_capture_by) for as long as the scan_arg lives") {
      return *static_cast<T *>(target);
    }
  }

  template <typename T>
  static scan_outcome thunk(void *target, microfmt::string_view spec, microfmt::string_view in,
                            const scan_context &ctx) noexcept {
    scanner<T> field_scanner;
    format_parse_context spec_ctx(spec);
    field_scanner.parse(spec_ctx);
    if (!spec_ctx.empty()) {
      return reloco::unexpected(scan_error{scan_errc::bad_format, 0, 0, number_errc::empty});
    }
    return field_scanner.scan(in, target_of<T>(target), ctx);
  }

  value_ptr<void> target_;
  scan_fn fn_;
};

[[nodiscard]] constexpr char scan_at(microfmt::string_view text, std::size_t index) noexcept {
  return index < text.size() ? text[index] : '\0';
}

[[nodiscard]] constexpr bool scan_is_space(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

[[nodiscard]] constexpr scan_error scan_fail(scan_errc code, std::size_t offset, std::size_t arg = 0) noexcept {
  return scan_error{code, offset, arg, number_errc::empty};
}

/** Context for the field ending just before @p pos in @p fmt: the next format character, if it is a literal. */
[[nodiscard]] constexpr scan_context scan_context_after(microfmt::string_view fmt, std::size_t pos) noexcept {
  if (pos >= fmt.size()) {
    return {};
  }
  const char next = fmt[pos];
  if (scan_is_space(next)) {
    return {};
  }
  if (next == '{' || next == '}') {
    return scan_at(fmt, pos + 1) == next ? scan_context{true, next} : scan_context{};
  }
  return scan_context{true, next};
}

/** Parses `[index][:spec]` (the text between the braces) into an index (or auto) and a spec. */
struct scan_field {
  bool has_index{false};
  std::size_t index{0};
  microfmt::string_view spec;
  bool valid{true};
};

[[nodiscard]] constexpr scan_field parse_scan_field(microfmt::string_view body RELOCO_LIFETIMEBOUND) noexcept {
  scan_field field;
  std::size_t pos = 0;
  while (pos < body.size() && body[pos] >= '0' && body[pos] <= '9') {
    field.has_index = true;
    field.index = field.index * 10 + static_cast<std::size_t>(body[pos] - '0');
    ++pos;
  }
  if (pos < body.size()) {
    if (body[pos] != ':') {
      field.valid = false;
      return field;
    }
    field.spec = body.substr(pos + 1);
  }
  return field;
}

[[nodiscard]] inline reloco::expected<scan_result, scan_error>
vscan(microfmt::string_view text, microfmt::string_view fmt, reloco::span<const scan_arg> args, bool whole) noexcept {
  using failure = reloco::unexpected<scan_error>;
  std::size_t in_pos = 0;
  std::size_t fmt_pos = 0;
  std::size_t next_auto = 0;

  while (fmt_pos < fmt.size()) {
    const char ch = fmt[fmt_pos];

    if (scan_is_space(ch)) {
      while (fmt_pos < fmt.size() && scan_is_space(fmt[fmt_pos])) {
        ++fmt_pos;
      }
      while (in_pos < text.size() && scan_is_space(text[in_pos])) {
        ++in_pos;
      }
      continue;
    }

    if (ch == '{' && scan_at(fmt, fmt_pos + 1) != '{') {
      const std::size_t close = fmt.find('}', fmt_pos + 1);
      if (close == microfmt::string_view::npos) {
        return failure(scan_fail(scan_errc::bad_format, in_pos, next_auto));
      }
      const scan_field field = parse_scan_field(fmt.substr(fmt_pos + 1, close - fmt_pos - 1));
      const std::size_t index = field.has_index ? field.index : next_auto;
      if (!field.valid || index >= args.size()) {
        return failure(scan_fail(scan_errc::bad_format, in_pos, index));
      }
      if (!field.has_index) {
        ++next_auto;
      }
      if (in_pos >= text.size()) {
        return failure(scan_fail(scan_errc::eof, in_pos, index));
      }
      const scan_arg &arg = args[index];
      auto outcome = arg.scan(field.spec, text.substr(in_pos), scan_context_after(fmt, close + 1));
      if (!outcome) {
        scan_error err = outcome.error();
        err.offset += in_pos;
        err.arg = index;
        return failure(err);
      }
      in_pos += *outcome;
      fmt_pos = close + 1;
      continue;
    }

    if (ch == '}' && scan_at(fmt, fmt_pos + 1) != '}') {
      return failure(scan_fail(scan_errc::bad_format, in_pos));
    }

    // A doubled brace stands for one literal brace.
    if (ch == '{' || ch == '}') {
      ++fmt_pos;
    }
    if (in_pos >= text.size()) {
      return failure(scan_fail(scan_errc::eof, in_pos));
    }
    if (text[in_pos] != ch) {
      return failure(scan_fail(scan_errc::mismatch, in_pos));
    }
    ++in_pos;
    ++fmt_pos;
  }

  if (whole && in_pos != text.size()) {
    return failure(scan_fail(scan_errc::trailing, in_pos));
  }
  return scan_result{in_pos};
}

template <typename T> struct is_scan_wrapper : std::is_base_of<scan_wrapper, std::remove_cv_t<T>> {};

template <typename Arg>
struct is_scan_target
    : std::bool_constant<(std::is_lvalue_reference_v<Arg> && !std::is_const_v<std::remove_reference_t<Arg>>) ||
                         is_scan_wrapper<std::remove_reference_t<Arg>>::value> {};

template <typename... Args>
[[nodiscard]] reloco::expected<scan_result, scan_error>
scan_dispatch(microfmt::string_view text, microfmt::string_view fmt, bool whole, Args &&...args) noexcept {
  static_assert(((is_scan_target<Args>::value) && ...),
                "scan targets must be non-const lvalues (or scan wrappers such as via_from_str)");
  const reloco::array<scan_arg, sizeof...(Args)> table{scan_arg(args)...};
  return vscan(text, fmt, table.as_span(), whole);
}

} // namespace detail

/**
 * @brief Reads values from all of @p text according to @p fmt; leftover input is `scan_errc::trailing`.
 *
 * Literal characters must match exactly, `{{`/`}}` match one brace, and a run of whitespace in @p fmt matches any
 * run (including none) in the input. `{}` is the next argument, `{N}` an explicit zero-based one, `{:spec}` passes
 * `spec` to that argument's scanner.
 */
template <typename... Args>
[[nodiscard]] reloco::expected<scan_result, scan_error> scan(microfmt::string_view text, microfmt::string_view fmt,
                                                             Args &&...args) noexcept {
  return detail::scan_dispatch(text, fmt, true, std::forward<Args>(args)...);
}

/** @brief Like `scan`, but matches only a prefix and reports `consumed`; the caller continues after it. */
template <typename... Args>
[[nodiscard]] reloco::expected<scan_result, scan_error>
scan_prefix(microfmt::string_view text, microfmt::string_view fmt, Args &&...args) noexcept {
  return detail::scan_dispatch(text, fmt, false, std::forward<Args>(args)...);
}

// ============================================================================
// Built-in scanners
// ============================================================================

namespace detail {

template <typename T> inline constexpr bool is_scannable_int_v = is_parsable_int_v<T>;

} // namespace detail

/**
 * @brief Integer scanner. Spec: `d` decimal (default), `x`/`X` hex, `b` binary, `o` octal, `i` detect the radix
 * from a `0x`/`0b`/`0o` prefix; `#` before the letter also accepts that prefix (`{:#x}` reads `0x1f`).
 */
template <typename T> struct scanner<T, std::enable_if_t<detail::is_scannable_int_v<T>>> {
  integer_options opts{};
  bool valid{true};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('#')) {
      ctx.remove_prefix(1);
      opts.allow_prefix = true;
    }
    if (ctx.empty()) {
      return;
    }
    switch (ctx.consume()) {
    case 'd':
      opts.radix = 10;
      break;
    case 'x':
    case 'X':
      opts.radix = 16;
      break;
    case 'b':
      opts.radix = 2;
      break;
    case 'o':
      opts.radix = 8;
      break;
    case 'i':
      opts.radix = 0;
      break;
    default:
      valid = false;
      break;
    }
  }

  [[nodiscard]] detail::scan_outcome scan(microfmt::string_view in, T &out, const scan_context &) const noexcept {
    if (!valid) {
      return reloco::unexpected(detail::scan_fail(scan_errc::bad_format, 0));
    }
    auto parsed_value = parse_prefix<T>(in, opts);
    if (!parsed_value) {
      return reloco::unexpected(
          scan_error{scan_errc::invalid_value, parsed_value.error().offset, 0, parsed_value.error().code});
    }
    out = parsed_value->value;
    return parsed_value->consumed;
  }
};

/** @brief `bool` scanner: reads a word, case-insensitive: `1/true/yes/on/y/t` or `0/false/no/off/n/f`. */
template <> struct scanner<bool> {
  constexpr void parse(format_parse_context &) noexcept {}

  [[nodiscard]] detail::scan_outcome scan(microfmt::string_view in, bool &out, const scan_context &) const noexcept {
    std::size_t len = 0;
    for (const char ch : in) {
      const bool alnum = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
      if (!alnum) {
        break;
      }
      ++len;
    }
    const microfmt::string_view word = in.substr(0, len);
    if (word_is(word, "1") || word_is(word, "true") || word_is(word, "yes") || word_is(word, "on") ||
        word_is(word, "y") || word_is(word, "t")) {
      out = true;
      return len;
    }
    if (word_is(word, "0") || word_is(word, "false") || word_is(word, "no") || word_is(word, "off") ||
        word_is(word, "n") || word_is(word, "f")) {
      out = false;
      return len;
    }
    return reloco::unexpected(detail::scan_fail(scan_errc::invalid_value, 0));
  }

private:
  /** ASCII case-insensitive comparison against a lower-case @p lower. */
  [[nodiscard]] static bool word_is(microfmt::string_view word, microfmt::string_view lower) noexcept {
    if (word.size() != lower.size()) {
      return false;
    }
    for (std::size_t i = 0; i < word.size(); ++i) {
      const char ch = word[i];
      const char folded = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
      if (folded != lower[i]) {
        return false;
      }
    }
    return true;
  }
};

/** @brief `char` scanner: reads one byte (whitespace included). */
template <> struct scanner<char> {
  constexpr void parse(format_parse_context &) noexcept {}

  [[nodiscard]] detail::scan_outcome scan(microfmt::string_view in, char &out, const scan_context &) const noexcept {
    if (in.empty()) {
      return reloco::unexpected(detail::scan_fail(scan_errc::eof, 0));
    }
    out = in[0];
    return std::size_t{1};
  }
};

namespace detail {

/**
 * Finds the extent of a `"quoted"` token at the start of @p in. On success @p content is the text between the
 * quotes (escapes untouched), @p has_escape tells whether it contains a backslash, and the result is the number of
 * bytes the token occupies including both quotes.
 */
[[nodiscard]] inline scan_outcome scan_quoted_extent(microfmt::string_view in RELOCO_LIFETIME_CAPTURE_BY(content),
                                                     microfmt::string_view &content, bool &has_escape) noexcept {
  if (scan_at(in, 0) != '"') {
    return reloco::unexpected(scan_fail(scan_errc::invalid_value, 0));
  }
  has_escape = false;
  for (std::size_t i = 1; i < in.size(); ++i) {
    const char ch = in[i];
    if (ch == '\\') {
      has_escape = true;
      ++i;
    } else if (ch == '"') {
      content = in.substr(1, i - 1);
      return i + 1;
    }
  }
  return reloco::unexpected(scan_fail(scan_errc::eof, in.size()));
}

/** Length of the unquoted token at the start of @p in: up to whitespace or the context's stop character. */
[[nodiscard]] constexpr std::size_t scan_word_length(microfmt::string_view in, const scan_context &ctx) noexcept {
  std::size_t len = 0;
  while (len < in.size() && !scan_is_space(in[len]) && !(ctx.has_stop && in[len] == ctx.stop)) {
    ++len;
  }
  return len;
}

} // namespace detail

/**
 * @brief `string_view` scanner. `{}` reads a non-empty word ending at whitespace or at the next literal of the
 * format string; `{:q}` reads a `"quoted"` token and yields the text between the quotes.
 *
 * The result borrows the input. A quoted token containing a backslash escape cannot be unescaped in place and is
 * rejected as `invalid_value`; use `reloco::string` from `scan_reloco.hpp` for that.
 */
template <> struct scanner<microfmt::string_view> {
  bool quoted{false};
  bool valid{true};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.empty()) {
      return;
    }
    if (ctx.consume() == 'q') {
      quoted = true;
    } else {
      valid = false;
    }
  }

  [[nodiscard]] detail::scan_outcome scan(microfmt::string_view in RELOCO_LIFETIME_CAPTURE_BY(out),
                                          microfmt::string_view &out, const scan_context &ctx) const noexcept {
    if (!valid) {
      return reloco::unexpected(detail::scan_fail(scan_errc::bad_format, 0));
    }
    if (quoted) {
      microfmt::string_view content;
      bool has_escape = false;
      auto used = detail::scan_quoted_extent(in, content, has_escape);
      if (!used) {
        return used;
      }
      if (has_escape) {
        return reloco::unexpected(detail::scan_fail(scan_errc::invalid_value, 0));
      }
      out = content;
      return used;
    }
    const std::size_t len = detail::scan_word_length(in, ctx);
    if (len == 0) {
      return reloco::unexpected(detail::scan_fail(scan_errc::invalid_value, 0));
    }
    out = in.substr(0, len);
    return len;
  }
};

} // namespace microfmt

// Float targets appear as soon as `parsing/number_parse_float.hpp` is also included, in either order; this header
// never pulls in the floating-point (hosted `strto*`) code on its own.
#define MICROFMT_SCAN_INCLUDED
#ifdef MICROFMT_NUMBER_PARSE_FLOAT_INCLUDED
#include "scan_float.hpp"
#endif
