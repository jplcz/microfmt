// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file pcapng.ipp @brief Out-of-line bodies for pcapng.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::capture {

MICROFMT_API std::uint32_t pcapng_writer::add_interface(microfmt::string_view name, link_type link,
                                                        std::uint32_t snapshot) noexcept {
  name = cut(name);
  const std::size_t options = (name.empty() ? 0 : option_size(name.size())) + option_size(1) + 4;
  const std::uint32_t total = block_size(8 + options);
  u32(1);
  u32(total);
  u16(static_cast<std::uint16_t>(link));
  u16(0);
  u32(snapshot);
  if (!name.empty()) {
    text_option(2, name);
  }
  text_option(9, "\x09"); // times in nanoseconds
  u32(0);
  u32(total);
  return interfaces_++;
}

MICROFMT_API void pcapng_writer::packet(std::uint32_t interface_id, reloco::duration time,
                                        microfmt::span<const std::byte> data, std::size_t original,
                                        direction way) noexcept {
  RELOCO_ASSERT(interface_id < interfaces_, "pcapng: a packet of an interface that was not added");
  const bool flags = way != direction::unknown;
  const std::uint32_t total = block_size(20 + padded(data.size()) + (flags ? option_size(4) + 4 : 0));
  const std::uint64_t nanos = time.as_secs() * 1'000'000'000U + time.subsec_nanos();
  u32(6);
  u32(total);
  u32(interface_id);
  u32(static_cast<std::uint32_t>(nanos >> 32U));
  u32(static_cast<std::uint32_t>(nanos & 0xFFFFFFFFU));
  u32(static_cast<std::uint32_t>(data.size()));
  u32(static_cast<std::uint32_t>(original < data.size() ? data.size() : original));
  out_.write(microfmt::string_view::from_bytes(data));
  pad(data.size());
  if (flags) {
    u16(2);
    u16(4);
    u32(static_cast<std::uint32_t>(way));
    u32(0);
  }
  u32(total);
}

MICROFMT_API void pcapng_writer::u16(std::uint32_t v) noexcept {
  const reloco::array<char, 2> b{{byte(v), byte(v >> 8U)}};
  out_.write(microfmt::string_view(b.as_span()));
}

MICROFMT_API void pcapng_writer::u32(std::uint32_t v) noexcept {
  const reloco::array<char, 4> b{{byte(v), byte(v >> 8U), byte(v >> 16U), byte(v >> 24U)}};
  out_.write(microfmt::string_view(b.as_span()));
}

MICROFMT_API void pcapng_writer::pad(std::size_t n) noexcept {
  for (std::size_t i = n; i != padded(n); ++i) {
    out_.put('\0');
  }
}

MICROFMT_API void pcapng_writer::text_option(std::uint16_t code, microfmt::string_view text) noexcept {
  u16(code);
  u16(static_cast<std::uint32_t>(text.size()));
  out_.write(text);
  pad(text.size());
}

} // namespace microfmt::capture
