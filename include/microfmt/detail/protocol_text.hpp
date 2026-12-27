// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file protocol_text.hpp
 * @brief Prints what came over a network, so that it cannot forge lines of a log or move the cursor of a terminal.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <reloco/span.hpp>

namespace microfmt::detail::protocol {

/** @brief @p text with `.` instead of control characters. */
MICROFMT_API void write_safe(microfmt::string_view text, const sink &out) noexcept;
/** @brief Two digits for each byte. */
MICROFMT_API void write_hex(reloco::span<const std::byte> bytes, const sink &out) noexcept;
/** @brief `"text"` if it is that, else `<00 ff ...>`; only the first 64 bytes. */
MICROFMT_API void write_data(reloco::span<const std::byte> bytes, const sink &out) noexcept;

/** @brief `p`: what a message carries is printed too, and not only its size. */
struct payload_spec {
  bool payload{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('p')) {
      ctx.consume();
      payload = true;
    }
  }
  /** @brief ` 5 bytes`, or `: "hello"`; nothing for nothing. */
  MICROFMT_API void write(reloco::span<const std::byte> bytes, const sink &out) const noexcept;
};

} // namespace microfmt::detail::protocol

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "protocol_text.ipp"
#endif
