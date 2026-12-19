// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/log/logger.hpp>

int main() {
  microfmt::log::stdout_color_sink<128> console;
  microfmt::log::logger application_logger("application", console.as_sink());
  application_logger.set_level(microfmt::log::level::trace);

  // Unsafe: nothing tracks who still logs through the default, so the logger must outlive every such use. Here
  // one thread logs, and the default is cleared before application_logger goes away. A logger with static storage
  // duration needs no such care.
  RELOCO_UNSAFE("application_logger outlives its use as the default: it is cleared before main returns") {
    microfmt::log::set_default_logger(&application_logger);
  }
  microfmt::log::debug("Default logger configured");
  microfmt::log::info("Request {} completed in {} ms", 42, 3);
  RELOCO_UNSAFE("clearing the default: nothing borrows application_logger afterwards") {
    microfmt::log::set_default_logger(nullptr);
  }
}
