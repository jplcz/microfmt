// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstdint>

#include <microfmt/formatters/cbor.hpp>
#include <microfmt/formatters/hexdump.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  const reloco::array<uint8_t, 4> identifier{0xDE, 0xAD, 0xBE, 0xEF};
  microfmt::buffer_sink<512> encoded;
  {
    microfmt::cbor::map_writer telemetry(encoded.as_sink());
    telemetry.kv("device", "sensor-7").kv("online", true).kv("identifier", reloco::span<const uint8_t>(identifier));

    auto readings = telemetry.nested_array("readings");
    readings.val(24).val(25).val(24);
  }

  const microfmt::string_view text = encoded.view();
  const auto bytes = text.as_uint8();
  microfmt::println("=== Synthesized CBOR telemetry ===");
  microfmt::println("{}", microfmt::hexdump(bytes, 0, 16, false));
}
