// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

namespace microfmt {

MICROFMT_API void formatter<base64_view, void>::format(const base64_view &bv, const sink &out) const noexcept {
  static constexpr microfmt::string_view B64_TABLE = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

  const size_t len = bv.data.size();
  size_t i = 0;

  while (i + 2 < len) {
    const uint32_t triple = (static_cast<uint32_t>(bv.data[i]) << 16) | (static_cast<uint32_t>(bv.data[i + 1]) << 8) |
                            static_cast<uint32_t>(bv.data[i + 2]);
    out.put(B64_TABLE[(triple >> 18) & 0x3F]);
    out.put(B64_TABLE[(triple >> 12) & 0x3F]);
    out.put(B64_TABLE[(triple >> 6) & 0x3F]);
    out.put(B64_TABLE[triple & 0x3F]);
    i += 3;
  }

  if (i < len) {
    uint32_t triple = static_cast<uint32_t>(bv.data[i]) << 16;
    if (i + 1 < len) {
      triple |= static_cast<uint32_t>(bv.data[i + 1]) << 8;
      out.put(B64_TABLE[(triple >> 18) & 0x3F]);
      out.put(B64_TABLE[(triple >> 12) & 0x3F]);
      out.put(B64_TABLE[(triple >> 6) & 0x3F]);
      out.put('=');
    } else {
      out.put(B64_TABLE[(triple >> 18) & 0x3F]);
      out.put(B64_TABLE[(triple >> 12) & 0x3F]);
      out.put('=');
      out.put('=');
    }
  }
}

MICROFMT_API void formatter<base32_view, void>::format(const base32_view &bv, const sink &out) const noexcept {
  static constexpr microfmt::string_view STANDARD = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
  static constexpr microfmt::string_view EXTENDED_HEX = "0123456789ABCDEFGHIJKLMNOPQRSTUV";
  const microfmt::string_view table = bv.extended_hex ? EXTENDED_HEX : STANDARD;

  const size_t len = bv.data.size();
  for (size_t i = 0; i < len; i += 5) {
    const size_t n = (len - i < 5) ? len - i : 5;
    uint64_t block = 0;
    for (size_t j = 0; j < 5; ++j) {
      block = (block << 8) | (j < n ? static_cast<uint64_t>(bv.data[i + j]) : 0U);
    }
    // 1..5 input bytes fill 2, 4, 5, 7 or 8 characters; the rest of the group of 8 is padding.
    const size_t chars = (n * 8 + 4) / 5;
    for (size_t c = 0; c < 8; ++c) {
      if (c < chars) {
        out.put(table[static_cast<size_t>((block >> (35 - 5 * c)) & 0x1FU)]);
      } else if (bv.padding) {
        out.put('=');
      }
    }
  }
}

} // namespace microfmt