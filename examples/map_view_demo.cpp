// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <array>
#include <cstdint>
#include <map>
#include <microfmt/formatters/map_view.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>
#include <string_view>
#include <utility>

namespace {

void stdout_write(void * /*context*/, microfmt::string_view text) noexcept { microfmt::print("{}", text); }

} // namespace

int main() {
  const microfmt::sink output{nullptr, stdout_write};
  const std::map<uint16_t, uint16_t> registers{{0x0001, 0x00A1}, {0x000F, 0xBEEF}};
  const microfmt::array<std::pair<uint8_t, int>, 3> rails{{{1, 3305}, {2, 1812}, {3, 5004}}};

  microfmt::format_to(output, "registers: {}\n", microfmt::map_view(registers));
  microfmt::format_to(output, "hex registers: {:b04X}\n", microfmt::map_view(registers));

  microfmt::format_to(output, "rail slice: {}\n",
                      microfmt::map_view(
                          rails.as_span().subspan(1), [](const auto &rail) noexcept { return rail.first; },
                          [](const auto &rail) noexcept { return rail.second; }));
}
