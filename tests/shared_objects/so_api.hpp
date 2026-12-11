// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// The two plugin libraries' entry points (plugin.cpp, built as a and b), as
// the test program sees them. Plain C types only, so nothing but microfmt's
// own state crosses the boundary implicitly.

#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#define MF_SO_PLUGIN_IMPORT extern "C" __declspec(dllimport)
#else
#define MF_SO_PLUGIN_IMPORT extern "C"
#endif

#define MF_SO_PLUGIN_FUNCTIONS(attr, p)                                                                                \
  attr std::size_t p##_format_debug(char *out, std::size_t capacity) noexcept;                                         \
  attr std::size_t p##_format_red(char *out, std::size_t capacity) noexcept;                                           \
  attr void p##_log_info(int value) noexcept;                                                                          \
  attr int p##_fallible_read(std::uintptr_t address) noexcept

// Imports only for the program: a plugin defines (and exports) its own set.
#if !defined(MF_SO_PLUGIN)
MF_SO_PLUGIN_FUNCTIONS(MF_SO_PLUGIN_IMPORT, a);
MF_SO_PLUGIN_FUNCTIONS(MF_SO_PLUGIN_IMPORT, b);
#endif
