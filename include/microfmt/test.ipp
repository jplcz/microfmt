// SPDX-FileCopyrightText: 2027 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file test.ipp
 * @brief The bodies of test.hpp. Included by test.hpp only, see MICROFMT_SHARED_PROVIDE_DEFINITIONS in
 * detail/compat.hpp.
 */

#include <algorithm>

namespace microfmt::test::detail {

/** @brief Bytes are short numbers in a row, or so many that only an offset beside them helps to find one. So up to one
 * line of a hexdump they stay behind the word that says whose they are, and more get lines of their own below it, each
 * moved to the right as the rest of a failure is. Only the first 16 lines are printed. */
MICROFMT_API void write_bytes(const reloco::test::output &out, reloco::span<const std::byte> bytes) noexcept {
  constexpr std::size_t per_line = 16;
  constexpr std::size_t most = 16 * per_line;
  if (bytes.size() <= per_line) {
    out.text("[");
    for (std::size_t i = 0; i < bytes.size(); ++i) {
      microfmt::format_to(as_sink(out), i == 0 ? "{:02x}" : " {:02x}", std::to_integer<unsigned>(bytes[i]));
    }
    out.text("]");
    return;
  }
  microfmt::format_to(as_sink(out), "{} bytes", bytes.size());
  for (std::size_t at = 0; at < std::min(bytes.size(), most); at += per_line) {
    const auto line = bytes.subspan(at, std::min(per_line, bytes.size() - at));
    microfmt::format_to(as_sink(out), "\n        {:04x}: ", at);
    for (std::size_t i = 0; i < per_line; ++i) {
      if (i < line.size()) {
        microfmt::format_to(as_sink(out), "{:02x} ", std::to_integer<unsigned>(line[i]));
      } else {
        out.text("   ");
      }
    }
    out.text("|");
    for (const std::byte b : line) {
      const auto c = std::to_integer<unsigned char>(b);
      as_sink(out).put(c >= 32 && c <= 126 ? static_cast<char>(c) : '.');
    }
    out.text("|");
  }
  if (bytes.size() > most) {
    out.text("\n        ...");
  }
}

} // namespace microfmt::test::detail
