// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <array>
#include <cstdint>
#include <microfmt/formatters/fixed_point.hpp>
#include <microfmt/formatters/ranges.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  const microfmt::sink term = microfmt::stdout_sink();

  // ------------------------------------------------------------------------
  // Basic Arrays & Default vs Custom Delimiters
  // ------------------------------------------------------------------------
  microfmt::format_to(term, "=== 1. Basic Arrays & Delimiters ===\n");

  const reloco::array<int32_t, 5> pin_numbers{2, 4, 12, 13, 15};
  microfmt::format_to(term, "Default delimiter : [{}]\n", microfmt::join(pin_numbers));

  const reloco::array<reloco::string_view, 5> breadcrumbs{"sys", "bus", "i2c", "devices", "0-0048"};
  microfmt::format_to(term, "Custom delimiter  : /{}/\n\n", microfmt::join(breadcrumbs, "/"));

  // ------------------------------------------------------------------------
  // Formatting std::array and Memory Spans
  // ------------------------------------------------------------------------
  microfmt::format_to(term, "=== 2. Spans & Sub-Ranges ===\n");

  std::array<int16_t, 6> dac_samples{0, 512, 1024, 2048, 3072, 4095};

  // Pass entire container
  microfmt::format_to(term, "Full DAC buffer   : {}\n", microfmt::join(dac_samples, " -> "));

  // Sub-span view over memory slice (samples 1 to 4)
  const reloco::span<const int16_t> sample_slice = reloco::span<const int16_t>(dac_samples).subspan(1, 3);
  microfmt::format_to(term, "Active slice      : [{}]\n\n", microfmt::join(sample_slice, ", "));

  // ------------------------------------------------------------------------
  // Part of a range
  // ------------------------------------------------------------------------
  microfmt::format_to(term, "=== 3. Subranges ===\n");

  const reloco::array<reloco::string_view, 4> sensor_names{"BMP280", "MPU6050", "INA219", "MAX31865"};
  // Join only the first 2 elements: a subspan checks its bounds (an iterator pair would be unsafe)
  const reloco::span<const reloco::string_view> sensors(sensor_names);
  microfmt::format_to(term, "Primary sensors   : {}\n\n", microfmt::join(sensors.first(2), " & "));

  // ------------------------------------------------------------------------
  // Formatting Ranges of Complex / Custom Types
  // ------------------------------------------------------------------------
  microfmt::format_to(term, "=== 4. Ranges of Custom Formatted Views ===\n");

  // Array of zero-float fixed-point voltage readings (millivolts -> volts)
  const reloco::array<microfmt::milli_view<int32_t>, 4> voltages{microfmt::milli(3305), microfmt::milli(1812),
                                                                 microfmt::milli(1198), microfmt::milli(5004)};

  microfmt::format_to(term, "Rail Voltages (V) : [{}]\n\n", microfmt::join(voltages, " | "));

  // ------------------------------------------------------------------------
  // Compile-Time join_as with Custom Element Specifiers
  // ------------------------------------------------------------------------
  microfmt::format_to(term, "=== 5. Compile-Time join_as Specifiers ===\n");

  const reloco::array<uint8_t, 6> mac_raw{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};
  const reloco::array<uint16_t, 4> reg_dump{0x00A1, 0x000F, 0x1234, 0xBEEF};

  // Compile-time separator + 2-digit uppercase hex per element
  microfmt::format_to(term, "MAC (join_as)     : {}\n", microfmt::join_as<":", "02X">(mac_raw));

  // Compile-time separator + 4-digit lowercase hex with prefix
  microfmt::format_to(term, "Registers         : [{}]\n", microfmt::join_as<", ", "04x">(reg_dump));

  // Format string specifier forwarding ({:08b} applied to each element)
  const reloco::array<uint8_t, 3> flag_masks{0b00000001, 0b00100100, 0b11000000};
  microfmt::format_to(term, "Bitmasks          : {:08b}\n\n", microfmt::join(flag_masks, " | "));

  // ------------------------------------------------------------------------
  // Formatting Directly into Bounded Stack Buffer
  // ------------------------------------------------------------------------
  microfmt::format_to(term, "=== 6. Format into Fixed Stack Buffer ===\n");

  auto msg = microfmt::format<128>("Device MAC: [{}] (Length: {} bytes)", microfmt::join_as<":", "02X">(mac_raw),
                                   mac_raw.size());

  microfmt::format_to(term, "{}\n", msg.view());

  return 0;
}
