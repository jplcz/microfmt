// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <optional>

#include <microfmt/formatters/monad.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  const auto present = microfmt::format<32>("result={}", std::optional<int>{42});
  const auto absent = microfmt::format<32>("result={}", std::optional<int>{});

  microfmt::println("{}\n{}", present.view(), absent.view());
}
