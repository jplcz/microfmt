// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file text_width.ipp @brief Out-of-line bodies for text_width.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt {

MICROFMT_API terminal_scanner::piece terminal_scanner::take(char c) noexcept {
  const auto byte = static_cast<unsigned char>(c);
  if (escape_ != escape::none) {
    begin(c);
    return in_escape(byte);
  }
  if (needed_ != 0) {
    if ((byte & 0xC0U) == 0x80U) {
      held_[size_++] = c;
      --needed_;
      return needed_ == 0 ? complete() : piece::none;
    }
    needed_ = 0; // cut short: the bytes so far are lost, as nothing could show them
  }
  begin(c);
  if (byte == 0x1BU) {
    escape_ = escape::begun;
    return piece::invisible;
  }
  needed_ = byte >= 0xF8U ? 0U : byte >= 0xF0U ? 3U : byte >= 0xE0U ? 2U : byte >= 0xC0U ? 1U : 0U;
  return needed_ == 0 ? complete() : piece::none;
}

MICROFMT_API void terminal_scanner::begin(char c) noexcept {
  held_[0] = c;
  size_ = 1;
}

MICROFMT_API terminal_scanner::piece terminal_scanner::complete() noexcept {
  const reloco::utf_decoded d = reloco::decode_utf8(bytes(), 0);
  width_ = d.valid ? char_width(d.code_point) : 1;
  return piece::character;
}

MICROFMT_API terminal_scanner::piece terminal_scanner::in_escape(unsigned char byte) noexcept {
  switch (escape_) {
  case escape::begun:
    escape_ = byte == '[' ? escape::csi : byte == ']' ? escape::osc : escape::none;
    break;
  case escape::csi: // ends with a byte from @ to ~
    escape_ = byte >= 0x40U && byte <= 0x7EU ? escape::none : escape::csi;
    break;
  case escape::osc: // ends with BEL or ESC backslash
    escape_ = byte == 0x07U ? escape::none : byte == 0x1BU ? escape::osc_end : escape::osc;
    break;
  default:
    escape_ = escape::none;
    break;
  }
  return piece::invisible;
}

MICROFMT_API void width_sink::write(microfmt::string_view text) noexcept {
  for (const char c : text) {
    if (scanner_.take(c) == terminal_scanner::piece::character) {
      width_ += static_cast<std::size_t>(scanner_.width());
    }
  }
}

MICROFMT_API std::size_t text_width(microfmt::string_view text) noexcept {
  width_sink w;
  w.write(text);
  return w.width();
}

} // namespace microfmt
