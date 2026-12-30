// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file pcapng.hpp
 * @brief Writes packets as a pcapng file, which Wireshark and tcpdump open. For one-line summaries of packets see
 * `packet_summary.hpp`.
 *
 * @code
 * microfmt::capture::pcapng_writer capture(file_sink, "my-board 1.2");
 * const auto eth = capture.add_interface("eth0", microfmt::capture::link_type::ethernet);
 * capture.packet(eth, time_since_1970, frame);                       // each packet
 * @endcode
 *
 * It streams: nothing is kept or allocated, and a capture cut short is readable up to there. Use one writer from one
 * thread at a time.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/duration.hpp>
#include <reloco/int_ops.hpp>

namespace microfmt::capture {

/** @brief What the packets of an interface start with; the numbers of `LINKTYPE_` at tcpdump.org. Any other can be
 * given as `link_type{n}`. */
enum class link_type : std::uint16_t {
  ethernet = 1,
  raw_ip = 101, ///< Starts with an IPv4 or IPv6 header.
  ieee802_11 = 105,
  bluetooth_h4 = 187,
  usb_linux = 220, ///< With the 64-byte header of usbmon.
  can_socketcan = 227,
  user0 = 147, ///< Your own format.
};

enum class direction : std::uint8_t { unknown = 0, inbound = 1, outbound = 2 };

class RELOCO_POINTER pcapng_writer {
public:
  /** @brief Writes the header of the file. @param application Named in it; may be empty. */
  explicit pcapng_writer(sink out RELOCO_LIFETIMEBOUND, microfmt::string_view application = {}) noexcept : out_(out) {
    application = cut(application);
    const std::size_t options = application.empty() ? 0 : option_size(application.size()) + 4;
    const std::uint32_t total = block_size(16 + options);
    u32(0x0A0D0D0AU);
    u32(total);
    u32(0x1A2B3C4DU); // tells the byte order
    u16(1);           // version 1.0
    u16(0);
    u32(0xFFFFFFFFU); // length of the section: not known
    u32(0xFFFFFFFFU);
    if (options != 0) {
      text_option(4, application);
      u32(0);
    }
    u32(total);
  }
  pcapng_writer(const pcapng_writer &) = delete;
  pcapng_writer &operator=(const pcapng_writer &) = delete;
  ~pcapng_writer() = default;

  /** @brief Adds an interface and returns its number. @param snapshot The most bytes kept of a packet; 0 for all. */
  [[nodiscard]] MICROFMT_API std::uint32_t add_interface(microfmt::string_view name, link_type link,
                                                         std::uint32_t snapshot = 0) noexcept;

  /**
   * @brief Adds a packet.
   * @param interface What `add_interface` returned.
   * @param time Since 1970; since the start is also understood by the tools.
   * @param original How long the packet was, if @p data is only its beginning.
   */
  MICROFMT_API void packet(std::uint32_t interface_id, reloco::duration time, microfmt::span<const std::byte> data,
                           std::size_t original = 0, direction way = direction::unknown) noexcept;

private:
  static constexpr std::size_t padded(std::size_t n) noexcept { return reloco::next_multiple_of<std::size_t>(n, 4); }
  static constexpr std::size_t option_size(std::size_t n) noexcept { return 4 + padded(n); }
  static constexpr std::uint32_t block_size(std::size_t body) noexcept { return static_cast<std::uint32_t>(12 + body); }
  static microfmt::string_view cut(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept { return s.substr(0, 255); }

  MICROFMT_API void u16(std::uint32_t v) noexcept;
  MICROFMT_API void u32(std::uint32_t v) noexcept;
  static constexpr char byte(std::uint32_t v) noexcept {
    return static_cast<char>(static_cast<unsigned char>(v & 0xFFU));
  }
  MICROFMT_API void pad(std::size_t n) noexcept;
  MICROFMT_API void text_option(std::uint16_t code, microfmt::string_view text) noexcept;

  sink out_;
  std::uint32_t interfaces_{0};
};

} // namespace microfmt::capture

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "pcapng.ipp"
#endif
