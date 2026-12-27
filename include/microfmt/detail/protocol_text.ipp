// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file protocol_text.ipp @brief Out-of-line bodies for protocol_text.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::detail::protocol {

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

MICROFMT_API void write_hex(reloco::span<const std::byte> bytes, const sink &out) noexcept {
  constexpr microfmt::string_view digits("0123456789abcdef");
  for (const std::byte b : bytes) {
    out.put(digits[std::to_integer<std::size_t>(b) >> 4U]);
    out.put(digits[std::to_integer<std::size_t>(b) & 15U]);
  }
}

MICROFMT_API void write_data(reloco::span<const std::byte> bytes, const sink &out) noexcept {
  constexpr std::size_t most = 64;
  const reloco::span<const std::byte> some = bytes.first(bytes.size() < most ? bytes.size() : most);
  bool text = reloco::string_view(bytes.as_chars()).is_valid_utf8();
  for (const std::byte b : some) {
    const auto c = std::to_integer<unsigned>(b);
    text = text && (c >= 0x20 || c == '\t' || c == '\n' || c == '\r') && c != 0x7F;
  }
  out.put(text ? '"' : '<');
  if (text) {
    write_safe(some.as_chars(), out);
  } else {
    write_hex(some, out);
  }
  if (some.size() != bytes.size()) {
    out.write("...");
  }
  out.put(text ? '"' : '>');
}

MICROFMT_API void payload_spec::write(reloco::span<const std::byte> bytes, const sink &out) const noexcept {
  if (bytes.empty()) {
    return;
  }
  if (payload) {
    out.write(": ");
    write_data(bytes, out);
  } else {
    microfmt::format_to(out, bytes.size() == 1 ? " {} byte" : " {} bytes", bytes.size());
  }
}

} // namespace microfmt::detail::protocol
