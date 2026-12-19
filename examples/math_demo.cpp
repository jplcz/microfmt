// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/formatters/math.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  const reloco::array<int, 4> transform{1, 0, 0, 1};
  const auto vector = microfmt::format<32>("position={}", microfmt::vec3(4, 8, 15));
  const auto matrix = microfmt::format<64>("transform={}", microfmt::mat<2, 2>(transform));

  microfmt::println("{}\n{}", vector.view(), matrix.view());
}
