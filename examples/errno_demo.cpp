// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/formatters/errno.hpp>
#include <microfmt/sinks/stdio.hpp>

#include <cerrno>
#include <cstdio>

int main() {
  microfmt::println("Explicit: {}", microfmt::format_errno(ENOENT));
  microfmt::println("Explicit: {}", microfmt::format_errno(EACCES));

  // Fail an open to set errno; a C call with a C string, so the call is unsafe.
  bool opened = false;
  RELOCO_UNSAFE("fopen reads two NUL-terminated literals; a stream it opens is closed at once") {
    std::FILE *file = std::fopen("/nonexistent/path/file.txt", "r");
    opened = file != nullptr;
    if (opened) {
      std::fclose(file);
    }
  }
  if (!opened) {
    microfmt::println("Current:  {}", microfmt::current_errno());
  }

  return 0;
}
