// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/formatters/fixed_point.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

int main() {
  // Standard stdout & stderr formatting
  microfmt::print("System init: {:s}\n", "starting");
  microfmt::println(microfmt::c_file::err(), "Log [WARN]: rail voltage low ({} V)", microfmt::milli(3120));

  // Composing sinks
  auto out = microfmt::stdout_sink();
  microfmt::format_to(out, "Core Clock: {} MHz\n", 168);

#if RELOCO_HAS_POSIX_FD
  // Direct unbuffered POSIX fd output (write(2) on standard output)
  microfmt::println(microfmt::c_fd::out(), "Direct syscall write on fd={}", microfmt::c_fd::out().as_raw());
#endif

  return 0;
}
