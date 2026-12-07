// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file printf_stdio.hpp
 * @brief `microfmt::printf` / `microfmt::fprintf`: the type-safe printf aimed at `stdout` or a `FILE*`.
 *
 * Opt-in because it needs `<cstdio>` (see `sinks/stdio.hpp`); bare-metal builds simply do not include it.
 * Both return a `printf_result`, so a caller that cares can check `ok` and `written`.
 */

#include "printf.hpp"
#include "sinks/stdio.hpp"

namespace microfmt {

/** @brief Type-safe `printf`: writes to standard output. @p fmt is a string view or `MICROFMT_STRING("...")`. */
template <typename Fmt, typename... Args> inline printf_result printf(const Fmt &fmt, const Args &...args) noexcept {
  const sink out = stdout_sink();
  return printf_to(out, fmt, args...);
}

/** @brief Type-safe `fprintf`: writes to @p file. */
template <typename Fmt, typename... Args>
inline printf_result fprintf(std::FILE *file, const Fmt &fmt, const Args &...args) noexcept {
  const sink out = file_sink(file);
  return printf_to(out, fmt, args...);
}

} // namespace microfmt
