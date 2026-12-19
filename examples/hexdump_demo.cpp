// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstdint>
#include <microfmt/formatters/hexdump.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

// Hardware callback example: streams formatted characters directly to a UART (here stdout).
struct uart {
  void write(reloco::string_view sv) const noexcept { (void)microfmt::c_file::out().write(sv); }
};

struct SystemConfig {
  uint32_t magic;
  uint16_t version;
  uint8_t flags;
  reloco::array<char, 9> tag;
};

int main() {
  // Sample 28-byte network packet payload
  const reloco::array<uint8_t, 28> packet{0x45, 0x00, 0x00, 0x3c, 0x1c, 0x46, 0x40, 0x00, 0x40, 0x06,
                                          0xb1, 0xe6, 0xc0, 0xa8, 0x01, 0x64, 0x48, 0x65, 0x6c, 0x6c,
                                          0x6f, 0x20, 0x57, 0x6f, 0x72, 0x6c, 0x64, 0x21};

  // ------------------------------------------------------------------------
  // Stream hexdump directly to a custom sink (e.g. UART / stdout)
  // ------------------------------------------------------------------------
  microfmt::println("=== 1. Direct UART / Sink Stream ===");
  const uart port;
  const microfmt::sink uart_sink = microfmt::sink::to<&uart::write>(port);

  microfmt::format_to(uart_sink, "Packet Dump ({} bytes):\n{}", packet.size(),
                      microfmt::hexdump(reloco::span<const uint8_t>(packet)));

  // ------------------------------------------------------------------------
  // Format into a fixed-size stack buffer with a custom base address
  // ------------------------------------------------------------------------
  microfmt::println("\n=== 2. Format to Stack Buffer with Base Address ===");
  auto buf = microfmt::format<512>("{}", microfmt::hexdump(reloco::span<const uint8_t>(packet),
                                                           /*base_address=*/0x20000000));

  microfmt::println("{}", buf.view());

  // ------------------------------------------------------------------------
  // Inspect raw struct memory
  // ------------------------------------------------------------------------
  microfmt::println("=== 3. Raw Struct Inspection ===");
  const SystemConfig config{0xDEADBEEF, 0x0102, 0x80, {'P', 'R', 'O', 'D', '_', 'v', '2', '\0', '\0'}};
  const auto config_address = reinterpret_cast<uintptr_t>(&config);

  auto struct_dump =
      microfmt::format<512>("Config @ 0x{:08x}:\n{}", config_address,
                            microfmt::hexdump(reloco::from_ref(config).cast_to<const uint8_t>(), config_address));

  microfmt::println("{}", struct_dump.view());

  return 0;
}
