// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file reloco_modbus.ipp @brief Out-of-line bodies for reloco_modbus.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt {

namespace detail::modbus {
using reloco::modbus::exception;
using reloco::modbus::function;

[[nodiscard]] constexpr microfmt::string_view name(function f) noexcept {
  switch (f) {
  case function::read_coils:
    return "read_coils";
  case function::read_discrete_inputs:
    return "read_discrete_inputs";
  case function::read_holding_registers:
    return "read_holding_registers";
  case function::read_input_registers:
    return "read_input_registers";
  case function::write_single_coil:
    return "write_single_coil";
  case function::write_single_register:
    return "write_single_register";
  case function::write_multiple_coils:
    return "write_multiple_coils";
  case function::write_multiple_registers:
    return "write_multiple_registers";
  case function::mask_write_register:
    return "mask_write_register";
  case function::read_write_registers:
    return "read_write_registers";
  }
  return {};
}
[[nodiscard]] constexpr microfmt::string_view name(exception e) noexcept {
  switch (e) {
  case exception::none:
    return "none";
  case exception::illegal_function:
    return "illegal_function";
  case exception::illegal_address:
    return "illegal_address";
  case exception::illegal_value:
    return "illegal_value";
  case exception::device_failure:
    return "device_failure";
  case exception::acknowledge:
    return "acknowledge";
  case exception::device_busy:
    return "device_busy";
  case exception::parity_error:
    return "parity_error";
  case exception::gateway_unavailable:
    return "gateway_unavailable";
  case exception::gateway_no_answer:
    return "gateway_no_answer";
  }
  return {};
}
/** @brief The number in two bytes, which are there. */
[[nodiscard]] inline unsigned word(reloco::span<const std::byte> in, std::size_t at) noexcept {
  return std::to_integer<unsigned>(in[at]) << 8U | std::to_integer<unsigned>(in[at + 1U]);
}
/** @brief The first bit is that of the lowest value. */
inline void write_bits(reloco::span<const std::byte> bytes, std::size_t count, const sink &out) noexcept {
  for (std::size_t i = 0; i < count; ++i) {
    out.put((std::to_integer<unsigned>(bytes[i / 8U]) >> (i % 8U) & 1U) != 0 ? '1' : '0');
  }
}
} // namespace detail::modbus

MICROFMT_API void formatter<reloco::modbus::function>::format(reloco::modbus::function f,
                                                              const sink &out) const noexcept {
  if (const microfmt::string_view name = detail::modbus::name(f); !name.empty()) {
    out.write(name);
  } else {
    microfmt::format_to(out, "function_{}", static_cast<unsigned>(f));
  }
}

MICROFMT_API void formatter<reloco::modbus::exception>::format(reloco::modbus::exception e,
                                                               const sink &out) const noexcept {
  if (const microfmt::string_view name = detail::modbus::name(e); !name.empty()) {
    out.write(name);
  } else {
    microfmt::format_to(out, "exception_{}", static_cast<unsigned>(e));
  }
}

MICROFMT_API void formatter<modbus_view>::number(unsigned v, const sink &out) const noexcept {
  if (hex) {
    microfmt::format_to(out, "{:#x}", v);
  } else {
    microfmt::format_to(out, "{}", v);
  }
}

MICROFMT_API void formatter<modbus_view>::words(reloco::span<const std::byte> bytes, const sink &out) const noexcept {
  for (std::size_t i = 0; i + 1U < bytes.size(); i += 2) {
    out.put(' ');
    number(detail::modbus::word(bytes, i), out);
  }
}

MICROFMT_API bool formatter<modbus_view>::request(reloco::modbus::function f, reloco::span<const std::byte> all,
                                                  const sink &out) const noexcept {
  using detail::modbus::word;
  using reloco::modbus::function;
  const bool writes = f == function::write_multiple_registers || f == function::write_multiple_coils;
  const std::size_t least = writes                                ? 6
                            : f == function::mask_write_register  ? 7
                            : f == function::read_write_registers ? 10
                                                                  : 5;
  if (all.size() < least) {
    return false;
  }
  // For those that write several: how many bytes there have to be.
  const std::size_t data = all.size() - least;
  const std::size_t second = f == function::read_write_registers ? word(all, 7) : word(all, 3);
  if (writes || f == function::read_write_registers) {
    const std::size_t wanted = f == function::write_multiple_coils ? (second + 7U) / 8U : 2U * second;
    if (data != wanted || std::to_integer<std::size_t>(all[least - 1U]) != data) {
      return false;
    }
  } else if (data != 0) {
    return false;
  }
  out.put(' ');
  number(word(all, 1), out);
  switch (f) {
  case function::write_single_coil:
    if (word(all, 3) == 0 || word(all, 3) == 0xFF00) {
      out.write(word(all, 3) != 0 ? " = on" : " = off");
      break;
    }
    [[fallthrough]];
  case function::write_single_register:
    out.write(" = ");
    number(word(all, 3), out);
    break;
  case function::mask_write_register:
    microfmt::format_to(out, " keep={:#06x} set={:#06x}", word(all, 3), word(all, 5));
    break;
  case function::write_multiple_coils:
    microfmt::format_to(out, " count={}: ", second);
    detail::modbus::write_bits(all.subspan(6), second, out);
    break;
  case function::write_multiple_registers:
    microfmt::format_to(out, " count={}:", second);
    words(all.subspan(6), out);
    break;
  case function::read_write_registers:
    microfmt::format_to(out, " count={}, write ", word(all, 3));
    number(word(all, 5), out);
    microfmt::format_to(out, " count={}:", second);
    words(all.subspan(10), out);
    break;
  default:
    microfmt::format_to(out, " count={}", word(all, 3));
  }
  return true;
}

MICROFMT_API bool formatter<modbus_view>::answer(reloco::modbus::function f, reloco::span<const std::byte> all,
                                                 const sink &out) const noexcept {
  using reloco::modbus::function;
  switch (f) {
  case function::read_coils:
  case function::read_discrete_inputs:
  case function::read_holding_registers:
  case function::read_input_registers:
  case function::read_write_registers: {
    const bool bits = f == function::read_coils || f == function::read_discrete_inputs;
    if (all.size() < 2 || std::to_integer<std::size_t>(all[1]) != all.size() - 2U || (!bits && all.size() % 2U != 0)) {
      return false;
    }
    out.put(':');
    if (bits) {
      out.put(' ');
      detail::modbus::write_bits(all.subspan(2), 8U * (all.size() - 2U), out);
    } else {
      words(all.subspan(2), out);
    }
    return true;
  }
  case function::write_multiple_coils:
  case function::write_multiple_registers:
    if (all.size() != 5) {
      return false;
    }
    out.put(' ');
    number(detail::modbus::word(all, 1), out);
    microfmt::format_to(out, " count={}", detail::modbus::word(all, 3));
    return true;
  default:
    return request(f, all, out); // repeats it
  }
}

MICROFMT_API void formatter<modbus_view>::format(const modbus_view &v, const sink &out) const noexcept {
  if (v.bytes.empty()) {
    out.write("<>");
    return;
  }
  const auto code = std::to_integer<unsigned>(v.bytes[0]);
  const auto f = static_cast<reloco::modbus::function>(code & 0x7FU);
  if (v.answer && code >= 0x80 && v.bytes.size() == 2) {
    microfmt::format_to(out, "{} refused: {}", f, reloco::modbus::exception_in(v.bytes));
    return;
  }
  const auto name = static_cast<reloco::modbus::function>(code);
  microfmt::format_to(out, "{}", name);
  const bool known = !detail::modbus::name(name).empty();
  if (!known || !(v.answer ? answer(f, v.bytes, out) : request(f, v.bytes, out))) {
    out.write(" <");
    detail::protocol::write_hex(v.bytes.subspan(1), out);
    out.put('>');
  }
}

} // namespace microfmt
