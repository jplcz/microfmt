// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <string>
#include <vector>

#include <microfmt/formatters/string.hpp>
#include <microfmt/sinks/container_sink.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  std::string message = "telemetry: ";
  microfmt::format_to_container(message, "temperature={} C", 24);

  const auto packet = microfmt::format_as_container<std::vector<char>>("id={:04x}, status={}", 0x2a, "ready");

  microfmt::println("{}\npacket: {}", message, microfmt::string_view(microfmt::span<const char>(packet)));
}
