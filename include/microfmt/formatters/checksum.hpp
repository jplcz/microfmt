// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file checksum.hpp
 * @brief CRC and xxHash values of a buffer, written as fixed-width hex: `crc32_of(bytes)` -> `cbf43926`.
 *
 * The factories compute the value when called (the log macros evaluate arguments only for enabled levels) and
 * return a `digest_view` holding just the number and its width, so the result can also be kept and printed
 * later. The hex is zero-padded to the algorithm's width (8 digits for CRC-32, 16 for XXH64); `{:X}` writes
 * upper case and `{:#}` adds `0x`. `as_digest(value, bits)` formats a value computed elsewhere the same way.
 *
 * The CRCs come from `reloco/crc.hpp`, in its smallest (bitwise) form; for long buffers pass a table-driven type,
 * `checksum_of<reloco::crc<reloco::crc32_params, reloco::crc_mode::table>>(bytes)`. For `std::hash` values
 * see `hash.hpp`.
 */

#include "../microfmt.hpp"
#include <cstddef>
#include <cstdint>
#include <reloco/crc.hpp>
#include <reloco/xxhash.hpp>

namespace microfmt {

/** @brief A checksum or hash value and how many hex digits to write it with. */
struct digest_view {
  uint64_t value{0};
  uint8_t hex_digits{16};
};

/** @brief Formats @p value, a checksum of @p bits bits (1-64), as zero-padded hex. */
[[nodiscard]] constexpr digest_view as_digest(uint64_t value, unsigned bits) noexcept {
  const unsigned clamped = bits == 0 ? 1 : (bits > 64 ? 64 : bits);
  return digest_view{value, static_cast<uint8_t>((clamped + 3) / 4)};
}

/** @brief The `Crc` (any `reloco::crc<Params, Mode>`) of @p bytes. */
template <typename Crc, typename B, std::enable_if_t<reloco::is_byte_like_v<B>, int> = 0>
[[nodiscard]] constexpr digest_view checksum_of(span<B> bytes) noexcept {
  return as_digest(static_cast<uint64_t>(Crc::compute(bytes)), Crc::params::width);
}

/** @brief The `Crc` of the bytes of @p text. */
template <typename Crc> [[nodiscard]] constexpr digest_view checksum_of(microfmt::string_view text) noexcept {
  return checksum_of<Crc>(span<const char>(text));
}

/** @brief CRC-32 (zlib, gzip, PNG, Ethernet) of @p bytes: `crc32_of("123456789")` -> `cbf43926`. */
template <typename B, std::enable_if_t<reloco::is_byte_like_v<B>, int> = 0>
[[nodiscard]] constexpr digest_view crc32_of(span<B> bytes) noexcept {
  return checksum_of<reloco::crc32>(bytes);
}
[[nodiscard]] constexpr digest_view crc32_of(microfmt::string_view text) noexcept {
  return checksum_of<reloco::crc32>(text);
}

/** @brief CRC-32C (iSCSI, ext4, Btrfs) of @p bytes: `crc32c_of("123456789")` -> `e3069283`. */
template <typename B, std::enable_if_t<reloco::is_byte_like_v<B>, int> = 0>
[[nodiscard]] constexpr digest_view crc32c_of(span<B> bytes) noexcept {
  return checksum_of<reloco::crc32c>(bytes);
}
[[nodiscard]] constexpr digest_view crc32c_of(microfmt::string_view text) noexcept {
  return checksum_of<reloco::crc32c>(text);
}

/** @brief XXH64 of @p bytes with @p seed, identical to the reference xxHash: `xxh64_of("")` -> `ef46db3751d8e999`. */
template <typename B, std::enable_if_t<reloco::is_byte_like_v<B>, int> = 0>
[[nodiscard]] digest_view xxh64_of(span<B> bytes, uint64_t seed = 0) noexcept {
  return as_digest(reloco::xxh64(bytes.as_bytes(), seed), 64);
}
[[nodiscard]] inline digest_view xxh64_of(microfmt::string_view text, uint64_t seed = 0) noexcept {
  return xxh64_of(span<const char>(text), seed);
}

template <> struct formatter<digest_view> {
  bool uppercase{false};
  bool prefix{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    for (char c : ctx.spec()) {
      if (c == 'X') {
        uppercase = true;
      } else if (c == '#') {
        prefix = true;
      }
    }
  }

  void format(const digest_view &d, const sink &out) const noexcept {
    if (prefix) {
      out.write(uppercase ? "0X" : "0x");
    }
    detail::format_unsigned<detail::radix::hex>(out, d.value, uppercase, d.hex_digits);
  }
};

} // namespace microfmt
