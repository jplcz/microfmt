// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstdint>
#include <microfmt/inspector/concrete_metadata_map.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  reloco::array<microfmt::property_entry, 6> entries{};
  microfmt::concrete_metadata_map metadata{reloco::span<microfmt::property_entry>(entries)};

  const microfmt::string_view device = "EdgeGateway-01";
  const microfmt::string_view firmware = "1.4.2";
  const std::uint32_t build_id = 1842;
  const std::uint32_t uptime_seconds = 86437;
  const int temperature_celsius = 42;
  const bool healthy = true;

  metadata.set("Device", device);
  metadata.set("Firmware", firmware);
  metadata.set("Build ID", build_id);
  metadata.set("Uptime (s)", uptime_seconds);
  metadata.set("Temperature (C)", temperature_celsius);
  metadata.set("Healthy", healthy);

  auto output = microfmt::stdout_sink();
  microfmt::md::writer document(output);
  microfmt::concrete_metadata_map::span_iteration_state iteration;
  reloco::array<char, 64> value_scratch{};

  document.h1("Device Diagnostics").newline();
  microfmt::md::write_metadata_table(document, metadata.make_view(iteration), reloco::span<char>(value_scratch),
                                     "Runtime Metadata");

  return 0;
}
