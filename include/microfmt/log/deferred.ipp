// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file deferred.ipp @brief Out-of-line bodies for deferred.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

#include <reloco/crc.hpp>

namespace microfmt::log::detail::deferred {

MICROFMT_API void record_writer::bytes(std::uint64_t v, unsigned count) noexcept {
  for (; count != 0; --count, v >>= 8U) {
    if (used_ >= limit) {
      full_ = true;
      return;
    }
    out_[used_++] = static_cast<char>(static_cast<unsigned char>(v & 0xFFU));
  }
}
MICROFMT_API void record_writer::uleb(std::uint64_t v) noexcept {
  for (; v > 0x7FU; v >>= 7U) {
    bytes((v & 0x7FU) | 0x80U, 1);
  }
  bytes(v, 1);
}
MICROFMT_API void record_writer::real(double v) noexcept {
  std::uint64_t bits = 0;
  reloco::from_ref(bits).as_writable_bytes().copy_from(reloco::from_ref(v).as_bytes());
  bytes(bits, 8);
}
MICROFMT_API void record_writer::real(float v) noexcept {
  std::uint32_t bits = 0;
  reloco::from_ref(bits).as_writable_bytes().copy_from(reloco::from_ref(v).as_bytes());
  bytes(bits, 4);
}

MICROFMT_API void record_writer::begin_text() noexcept {
  text_ = used_;
  bytes(0, 2);
}
MICROFMT_API void record_writer::write(microfmt::string_view s) noexcept {
  const std::size_t room = used_ + reserved_ < limit ? limit - used_ - reserved_ : 0;
  const std::size_t size = s.size() < room ? s.size() : room;
  out_.as_span().subspan(used_, size).copy_from(s.substr(0, size).as_span());
  used_ += size;
}
MICROFMT_API void record_writer::end_text() noexcept {
  if (!full_) {
    const std::size_t size = used_ - text_ - 2;
    out_[text_] = static_cast<char>(static_cast<unsigned char>(size & 0xFFU));
    out_[text_ + 1] = static_cast<char>(static_cast<unsigned char>(size >> 8U));
  }
}

MICROFMT_API microfmt::string_view record_writer::finish() noexcept {
  if (full_) {
    return {};
  }
  const std::uint16_t sum =
      reloco::crc16_ccitt_false().update(reloco::span<const char>(out_.as_span().subspan(1, used_ - 1))).value();
  out_[used_++] = static_cast<char>(static_cast<unsigned char>(sum & 0xFFU));
  out_[used_++] = static_cast<char>(static_cast<unsigned char>(sum >> 8U));
  // COBS: each zero becomes the distance to the next one.
  std::size_t last = 0;
  for (std::size_t i = 1; i < used_; ++i) {
    if (out_[i] == '\0') {
      out_[last] = static_cast<char>(static_cast<unsigned char>(i - last));
      last = i;
    }
  }
  out_[last] = static_cast<char>(static_cast<unsigned char>(used_ - last));
  out_[used_++] = '\0';
  return microfmt::string_view(reloco::span<const char>(out_.as_span().first(used_)));
}

} // namespace microfmt::log::detail::deferred
