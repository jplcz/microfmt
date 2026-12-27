// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file table.ipp @brief Out-of-line bodies for table.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::detail::table {

MICROFMT_API void cell_writer::write(microfmt::string_view text) noexcept {
  for (const char raw : text) {
    const char c = raw == '\n' || raw == '\t' || raw == '\r' ? ' ' : raw;
    switch (scanner_.take(c)) {
    case terminal_scanner::piece::none:
      break;
    case terminal_scanner::piece::invisible: // colors too: a cut cell must still reset them
      out_.write(scanner_.bytes());
      break;
    case terminal_scanner::piece::character:
      used_ += static_cast<std::size_t>(scanner_.width());
      if (used_ <= limit_) {
        if (markdown_ && c == '|') {
          out_.put('\\');
        }
        out_.write(scanner_.bytes());
        shown_ = used_;
      } else {
        limit_ = shown_; // nothing after the first character that does not fit
      }
      break;
    }
  }
}

MICROFMT_API void cell_width::write(microfmt::string_view text) noexcept {
  for (const char raw : text) {
    const char c = raw == '\n' || raw == '\t' || raw == '\r' ? ' ' : raw;
    if (scanner_.take(c) == terminal_scanner::piece::character) {
      width_ += static_cast<std::size_t>(scanner_.width());
    }
  }
}

} // namespace microfmt::detail::table
