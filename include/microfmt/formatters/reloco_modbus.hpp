// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file reloco_modbus.hpp
 * @brief Formatters for reloco's Modbus messages (`reloco/modbus.hpp`).
 *
 * The bytes do not tell a request from an answer, so say which it is:
 *
 * | Value | `{}` |
 * |---|---|
 * | `modbus_request(pdu.bytes())` | `read_holding_registers 100 count=2` |
 * | | `write_single_coil 7 = on` |
 * | | `write_multiple_registers 3 count=2: 11 22` |
 * | `modbus_answer(pdu.bytes())` | `read_holding_registers: 11 22` |
 * | | `read_coils: 10110000` (the first coil is the first digit; up to 7 more than asked for) |
 * | | `read_coils refused: illegal_address` |
 * | `modbus::function`, `modbus::exception` | their names, or `function_43`, `exception_9` |
 *
 * Addresses and values are decimal, `{:x}` hexadecimal. What is no message, or one of a function of the device's own,
 * prints as `function_43 <0e0100>`.
 */

#include "../detail/protocol_text.hpp"
#include "../microfmt.hpp"

#include <reloco/modbus.hpp>

namespace microfmt {

/** @brief A request or an answer without its frame; made by `modbus_request` and `modbus_answer`. */
struct RELOCO_POINTER modbus_view {
  reloco::span<const std::byte> bytes{};
  bool answer{false};
};
[[nodiscard]] constexpr modbus_view modbus_request(reloco::span<const std::byte> pdu RELOCO_LIFETIMEBOUND) noexcept {
  return {pdu, false};
}
[[nodiscard]] constexpr modbus_view modbus_answer(reloco::span<const std::byte> pdu RELOCO_LIFETIMEBOUND) noexcept {
  return {pdu, true};
}

template <> struct formatter<reloco::modbus::function> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(reloco::modbus::function f, const sink &out) const noexcept;
};

template <> struct formatter<reloco::modbus::exception> {
  constexpr void parse(format_parse_context &) noexcept {}
  MICROFMT_API void format(reloco::modbus::exception e, const sink &out) const noexcept;
};

template <> struct formatter<modbus_view> {
  bool hex{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('x')) {
      ctx.consume();
      hex = true;
    }
  }
  MICROFMT_API void format(const modbus_view &v, const sink &out) const noexcept;

private:
  MICROFMT_API void number(unsigned v, const sink &out) const noexcept;
  MICROFMT_API void words(reloco::span<const std::byte> bytes, const sink &out) const noexcept;
  /** @brief What follows the name; whether it is as it should be. Prints nothing if it is not. */
  MICROFMT_API bool request(reloco::modbus::function f, reloco::span<const std::byte> all,
                            const sink &out) const noexcept;
  MICROFMT_API bool answer(reloco::modbus::function f, reloco::span<const std::byte> all,
                           const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "reloco_modbus.ipp"
#endif
