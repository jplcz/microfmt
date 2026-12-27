// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

#include "../microfmt.hpp"

#include <cstddef>
#include <reloco/array.hpp>
#include <reloco/utf.hpp>

namespace microfmt::detail {

/** @brief Copies text, a `?` for each byte that is not part of a UTF-8 character, as much as fits. */
template <std::size_t N> class utf8_text {
public:
  explicit utf8_text(microfmt::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size();) {
      const reloco::utf_decoded c = reloco::decode_utf8(s, i);
      if (c.length > N - size_) {
        break;
      }
      if (c.valid) {
        for (std::size_t k = 0; k < c.length; ++k) {
          text_[size_++] = s[i + k];
        }
      } else {
        text_[size_++] = '?';
      }
      i += c.valid ? c.length : 1;
    }
  }
  [[nodiscard]] microfmt::string_view view() const & noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view(text_.as_span().first(size_));
  }

private:
  reloco::array<char, N> text_{};
  std::size_t size_{0};
};

/** @brief @p s without the beginning of a character at its end, where a full buffer cut it. */
[[nodiscard]] inline microfmt::string_view
without_cut_character(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept {
  for (std::size_t back = 1; back <= 3 && back <= s.size(); ++back) {
    const auto c = static_cast<unsigned char>(s[s.size() - back]);
    if (c >= 0xC0U) {
      const std::size_t length = c >= 0xF0U ? 4 : c >= 0xE0U ? 3 : 2;
      return length > back ? s.substr(0, s.size() - back) : s;
    }
    if (c < 0x80U) {
      break;
    }
  }
  return s;
}

template <std::size_t N, typename W> MICROFMT_NOINLINE void write_repaired(W &w, microfmt::string_view s) noexcept {
  const utf8_text<N> text(s);
  w.value(text.view());
}
/** @brief Writes @p s as a string of a JSON writer, which takes only UTF-8. Text with other bytes is repaired, and cut
 * to N bytes. */
template <std::size_t N = 128, typename W> void write_utf8(W &w, microfmt::string_view s) noexcept {
  if (s.is_valid_utf8()) {
    w.value(s);
  } else {
    write_repaired<N>(w, s);
  }
}

} // namespace microfmt::detail
