// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file scan_reloco.hpp
 * @brief Opt-in `scan` targets from jplcz_reloco: owning `reloco::string` and the `via_from_str` bridge.
 *
 * `reloco::string` copies the text, so it outlives the input (unlike `string_view`), and `{:q}` unescapes
 * `\"`, `\\`, `\n`, `\t` and `\r`.
 *
 * `via_from_str(value)` lets any type with a `reloco::from_str_traits<T>` specialization be a scan target:
 * it reads one word (up to whitespace or the next literal of the format string) and hands it to
 * `reloco::from_str<T>`. It is explicit on purpose: `from_str` cannot say where a value ends, so the caller
 * opts in per field.
 */

#include "scan.hpp"
#include <reloco/from_str.hpp>
#include <reloco/string.hpp>

namespace microfmt {

/** @brief Owning string scanner: `{}` reads a word, `{:q}` a `"quoted"` token with escapes decoded. */
template <> struct scanner<reloco::string> {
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

  [[nodiscard]] detail::scan_outcome scan(microfmt::string_view in, reloco::string &out,
                                          const scan_context &ctx) const noexcept {
    if (!valid) {
      return reloco::unexpected(detail::scan_fail(scan_errc::bad_format, 0));
    }
    if (!quoted) {
      const std::size_t len = detail::scan_word_length(in, ctx);
      if (len == 0) {
        return reloco::unexpected(detail::scan_fail(scan_errc::invalid_value, 0));
      }
      if (!out.try_assign(in.substr(0, len))) {
        return reloco::unexpected(detail::scan_fail(scan_errc::out_of_memory, 0));
      }
      return len;
    }

    microfmt::string_view content;
    bool has_escape = false;
    auto used = detail::scan_quoted_extent(in, content, has_escape);
    if (!used) {
      return used;
    }
    if (!out.try_assign(microfmt::string_view{})) {
      return reloco::unexpected(detail::scan_fail(scan_errc::out_of_memory, 0));
    }
    for (std::size_t i = 0; i < content.size(); ++i) {
      char ch = content[i];
      if (ch == '\\') {
        ++i;
        switch (content[i]) {
        case 'n':
          ch = '\n';
          break;
        case 't':
          ch = '\t';
          break;
        case 'r':
          ch = '\r';
          break;
        case '"':
        case '\\':
          ch = content[i];
          break;
        default:
          return reloco::unexpected(detail::scan_fail(scan_errc::invalid_value, i));
        }
      }
      if (!out.try_push_back(ch)) {
        return reloco::unexpected(detail::scan_fail(scan_errc::out_of_memory, 0));
      }
    }
    return used;
  }
};

/** @brief Scan target that reads a `T` through `reloco::from_str<T>`; create it with `via_from_str`. */
template <typename T> class RELOCO_POINTER from_str_ref : public scan_wrapper {
public:
  explicit from_str_ref(T &value RELOCO_LIFETIMEBOUND) noexcept : target_(value) {}
  /** @brief The borrowed target: writable only through a non-const wrapper (`&mut`). */
  [[nodiscard]] T &target() & noexcept RELOCO_LIFETIMEBOUND { return target_; }

private:
  T &target_;
};

/** @brief Wraps @p value so `scan(text, "{}", via_from_str(value))` parses it with `reloco::from_str<T>`. */
template <typename T> [[nodiscard]] from_str_ref<T> via_from_str(T &value RELOCO_LIFETIMEBOUND) noexcept {
  return from_str_ref<T>(value);
}

template <typename T> struct scanner<from_str_ref<T>> {
  constexpr void parse(format_parse_context &) noexcept {}

  [[nodiscard]] detail::scan_outcome scan(microfmt::string_view in, from_str_ref<T> &out,
                                          const scan_context &ctx) const noexcept {
    const std::size_t len = detail::scan_word_length(in, ctx);
    if (len == 0) {
      return reloco::unexpected(detail::scan_fail(scan_errc::invalid_value, 0));
    }
    auto value = reloco::from_str<T>(in.substr(0, len));
    if (!value) {
      return reloco::unexpected(detail::scan_fail(scan_errc::invalid_value, 0));
    }
    out.target() = std::move(*value);
    return len;
  }
};

} // namespace microfmt
