// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file gdb_packet_metadata.hpp @brief Metadata table for GDB RSP packet types. */

#include "../microfmt.hpp"
#include "gdb_packet_types.hpp"
#include <cstdint>

namespace microfmt::gdb {

/**
 * @brief Metadata descriptor for a GDB RSP packet.
 */
struct MICROFMT_API_CLASS RELOCO_POINTER packet_metadata {
  packet_type type{};
  string_view name;   // Human-readable identifier for logging/diagnostics
  string_view prefix; // The GDB RSP protocol prefix string (e.g., "qSupported", "m", "Z")
};

/**
 * @brief Compile-time lookup table mapping packet_type to its metadata.
 * Generated from INSPECTOR_GDB_PACKET_LIST, the list packet_type itself is made from, so the rows follow the enum.
 */
#define __INSPECTOR_GDB_PACKET_METADATA_X(name, str) packet_metadata{packet_type::name, #name, str},
inline constexpr reloco::array<packet_metadata, static_cast<size_t>(packet_type::_count)> packet_metadata_table{
    {INSPECTOR_GDB_PACKET_LIST(__INSPECTOR_GDB_PACKET_METADATA_X)}};
#undef __INSPECTOR_GDB_PACKET_METADATA_X

namespace detail {
// Every entry sits at its own packet_type's index (a missing entry would leave a default one, of type unknown).
[[nodiscard]] constexpr bool packet_metadata_table_in_sync() noexcept {
  for (size_t i = 0; i < packet_metadata_table.size(); ++i) {
    if (static_cast<size_t>(packet_metadata_table[i].type) != i)
      return false;
  }
  return true;
}
} // namespace detail

// Guarantee the table matches the enum exactly at compile time
static_assert(detail::packet_metadata_table_in_sync(),
              "GDB Packet metadata table is missing entries or out of sync with packet_type enum.");

/**
 * @brief Retrieves metadata for a specific packet type with strict bounds checking.
 *
 * @param type The packet_type to query.
 * @return A reference to the metadata descriptor. Falls back to `unknown` if out of bounds.
 */
[[nodiscard]] constexpr const packet_metadata &get_packet_metadata(packet_type type) noexcept {
  const auto index = static_cast<size_t>(type);
  if (index >= static_cast<size_t>(packet_type::_count)) {
    return packet_metadata_table[static_cast<size_t>(packet_type::unknown)];
  }
  return packet_metadata_table[index];
}

} // namespace microfmt::gdb
