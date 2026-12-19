// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file uart_sink.hpp
 * @brief Generic polled UART (Universal Asynchronous Receiver-Transmitter) sink.
 *
 * Why: `pl011_sink` only fits one controller. Most chips differ only in how
 * you ask "can I send a byte?" and "send this byte", so this sink takes those
 * two operations as callbacks and works with any UART, including ones behind
 * a vendor HAL (hardware abstraction library).
 *
 * How: pass a `tx_ready` and a `put_byte` callback (`reloco::function_ref`, e.g. bound to your device with
 * `function_ref<bool()>(reloco::nontype<&my_uart::ready>, uart)`).
 * Newlines can be expanded to `\r\n` for terminals. If the transmitter stays
 * busy for `max_spins` polls the rest of the write is dropped and counted, so
 * an unplugged cable never hangs the program.
 */

#include "../microfmt.hpp"
#include "../reloco.hpp"
#include <cstddef>
#include <cstdint>
#include <reloco/function_ref.hpp>

namespace microfmt {

/** @brief Writes formatted output to a UART through user-supplied callbacks. */
class MICROFMT_API_CLASS RELOCO_POINTER uart_sink {
public:
  /** @brief Returns true when the transmitter can accept one more byte. */
  using tx_ready_fn = reloco::function_ref<bool()>;
  /** @brief Transmits one byte; only called after `tx_ready` returned true. */
  using put_byte_fn = reloco::function_ref<void(std::uint8_t)>;

  /** @brief Borrows the callbacks (and what they are bound to) for the sink's lifetime. */
  uart_sink(tx_ready_fn tx_ready RELOCO_LIFETIMEBOUND, put_byte_fn put_byte RELOCO_LIFETIMEBOUND,
            bool translate_crlf = true, std::uint32_t max_spins = 100000) noexcept
      : tx_ready_(tx_ready), put_byte_(put_byte), translate_crlf_(translate_crlf), max_spins_(max_spins) {}

  /** @brief Returns a type-erased `microfmt::sink` view over this instance. */
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&uart_sink::write>(*this); }

  /** @brief Sends @p data byte by byte; drops the unsent remainder if the transmitter stays busy. */
  void write(string_view data) noexcept {
    for (std::size_t i = 0; i < data.size(); ++i) {
      if (translate_crlf_ && data[i] == '\n' && !send('\r')) {
        dropped_ += data.size() - i;
        return;
      }
      if (!send(data[i])) {
        dropped_ += data.size() - i;
        return;
      }
    }
  }

  /** @brief Number of bytes dropped because the transmitter stayed busy. */
  [[nodiscard]] std::size_t dropped_bytes() const noexcept { return dropped_; }

private:
  bool send(char c) noexcept {
    for (std::uint32_t spin = 0; spin <= max_spins_; ++spin) {
      if (tx_ready_()) {
        put_byte_(static_cast<std::uint8_t>(c));
        return true;
      }
    }
    return false;
  }

  tx_ready_fn tx_ready_;
  put_byte_fn put_byte_;
  bool translate_crlf_{true};
  std::uint32_t max_spins_{0};
  std::size_t dropped_{0};
};

} // namespace microfmt
