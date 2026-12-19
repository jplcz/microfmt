// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <array>
#include <cstddef>
#include <memory_resource>

#include <microfmt/formatters/string.hpp>
#include <microfmt/sinks/pmr_sink.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  std::array<std::byte, 512> storage{};
  std::pmr::monotonic_buffer_resource resource(storage.data(), storage.size());

  const auto message = microfmt::pmr::format(&resource, "temperature={} C", 24);

  microfmt::pmr::arena_sink packet(&resource, 16);
  microfmt::format_to(packet.as_sink(), "id={:04x}, status={}", 0x2a, "ready");

  microfmt::println("{}\npacket: {}", message, packet.view());
}
