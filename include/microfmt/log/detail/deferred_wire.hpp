// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file deferred_wire.hpp
 * @brief What log/deferred.hpp and log/deferred_decoder.hpp agree on.
 *
 * On the wire, a frame is COBS (Consistent Overhead Byte Stuffing), so that it has no zeros, and then a zero:
 *     sequence u8 | id u32 | microseconds ULEB128 | arguments | CRC-16/CCITT-FALSE u16     (little-endian)
 * In the program, each message has an entry, which no code reads:
 *     magic (8 bytes) | id u32 | size of the texts u16 | level u8 | line u32 | kinds \0 format \0 file \0
 * The id is a hash of what comes after it. */

#include "../../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/hash.hpp>

namespace microfmt::log::detail::deferred {

/** @brief How an argument is sent. */
enum class kind : char {
  boolean = 'b',          // u8
  character = 'c',        // u8
  signed_integer = 'i',   // zigzag ULEB128
  unsigned_integer = 'u', // ULEB128
  single = 'f',           // 4 bytes
  number = 'd',           // 8 bytes
  pointer = 'p',          // ULEB128
  text = 's',             // u16 and the bytes
  printed = 't',          // the same, but printed by the device with the spec of its placeholder
};

/** @brief Written with its first byte apart, so that no program has it by accident, not even the decoder. */
inline constexpr reloco::array<char, 7> magic_tail{{'m', 'f', 'D', 'E', 'F', '1', '\n'}};
inline constexpr char magic_head = '\x93';
inline constexpr std::size_t entry_fixed = 19;
/** @brief With more, COBS would need a second byte. */
inline constexpr std::size_t max_payload = 254;
inline constexpr std::size_t max_arguments = 16;

/** @brief The id of an entry whose bytes after the id are @p rest. */
[[nodiscard]] constexpr std::uint32_t id_of(microfmt::string_view rest) noexcept {
  reloco::fnv1a_hasher h;
  for (const char c : rest) {
    h.write_u8(static_cast<unsigned char>(c));
  }
  return static_cast<std::uint32_t>(h.finish() ^ h.finish() >> 32U);
}

} // namespace microfmt::log::detail::deferred
