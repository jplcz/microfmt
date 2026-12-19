// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstdint>

#include <microfmt/formatters/base_views.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  const reloco::array<uint8_t, 3> payload{'M', 'a', 'n'};
  const auto encoded = microfmt::format<32>("base64={}", microfmt::base64(payload));
  const auto bits = microfmt::format<32>("bits={}", microfmt::bin_grouped(uint8_t{0xa5}, 2, ':'));

  microfmt::println("{}\n{}", encoded.view(), bits.view());
}
