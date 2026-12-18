// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file stdio.hpp @brief C stdio stream (`reloco::c_file`), standard-stream, and POSIX descriptor sinks. */

#include "../microfmt.hpp"
#include <reloco/c_file.hpp>
#include <cstdio>
#include <string_view>

#include <reloco/c_fd.hpp>

namespace microfmt {

// ============================================================================
// C stdio stream sinks
// ============================================================================

using reloco::c_file;
using reloco::owned_c_file;

/** @brief A sink that writes to @p file; it must not outlive the stream being open. */
[[nodiscard]] inline sink file_sink(c_file file RELOCO_LIFETIMEBOUND) noexcept { return file.as_sink(); }

[[nodiscard]] inline sink stdout_sink() noexcept { return c_file::out().as_sink(); }

[[nodiscard]] inline sink stderr_sink() noexcept { return c_file::err().as_sink(); }

// ============================================================================
// POSIX File Descriptor Sink Adapter (write(2))
// ============================================================================

#if RELOCO_HAS_POSIX_FD
using reloco::c_fd;
using reloco::owned_c_fd;

/**
 * @brief A sink that writes to @p fd with `write(2)` (`c_fd::write_all`): it continues short and interrupted writes
 * and drops the rest on an error. It must not outlive the descriptor. Get one with `c_fd::out()`/`c_fd::err()` or
 * `owned_c_fd::borrow()`.
 */
[[nodiscard]] inline sink fd_sink(c_fd fd RELOCO_LIFETIMEBOUND) noexcept { return fd.as_sink(); }
#endif

// =============================================================================
// Direct stdout printing
// =============================================================================

// Compile-time stdout overloads
template <typename StrProvider, typename... Args>
inline void print(compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  auto s = stdout_sink();
  format_to(s, fmt, args...);
}

template <typename StrProvider, typename... Args>
inline void println(compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  auto s = stdout_sink();
  format_to(s, fmt, args...);
  s.put('\n');
}

// Runtime stdout overloads
template <typename... Args> inline void print(microfmt::string_view fmt_str, const Args &...args) noexcept {
  auto s = stdout_sink();
  format_to(s, fmt_str, args...);
}

template <typename... Args> inline void println(microfmt::string_view fmt_str, const Args &...args) noexcept {
  auto s = stdout_sink();
  format_to(s, fmt_str, args...);
  s.put('\n');
}

// =============================================================================
// Target C stdio stream printing
// =============================================================================

// Compile-time c_file overloads
template <typename StrProvider, typename... Args>
inline void print(c_file file, compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  auto s = file_sink(file);
  format_to(s, fmt, args...);
}

template <typename StrProvider, typename... Args>
inline void println(c_file file, compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  auto s = file_sink(file);
  format_to(s, fmt, args...);
  s.put('\n');
}

// Runtime c_file overloads
template <typename... Args>
inline void print(c_file file, microfmt::string_view fmt_str, const Args &...args) noexcept {
  auto s = file_sink(file);
  format_to(s, fmt_str, args...);
}

template <typename... Args>
inline void println(c_file file, microfmt::string_view fmt_str, const Args &...args) noexcept {
  auto s = file_sink(file);
  format_to(s, fmt_str, args...);
  s.put('\n');
}

// =============================================================================
// Target POSIX FD printing
// =============================================================================

#if RELOCO_HAS_POSIX_FD
// Compile-time FD overloads
template <typename StrProvider, typename... Args>
inline void print(c_fd fd, compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  auto s = fd_sink(fd);
  format_to(s, fmt, args...);
}

template <typename StrProvider, typename... Args>
inline void println(c_fd fd, compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  auto s = fd_sink(fd);
  format_to(s, fmt, args...);
  s.put('\n');
}

// Runtime FD overloads
template <typename... Args> inline void print(c_fd fd, microfmt::string_view fmt_str, const Args &...args) noexcept {
  auto s = fd_sink(fd);
  format_to(s, fmt_str, args...);
}

template <typename... Args> inline void println(c_fd fd, microfmt::string_view fmt_str, const Args &...args) noexcept {
  auto s = fd_sink(fd);
  format_to(s, fmt_str, args...);
  s.put('\n');
}
#endif

// =============================================================================
// Target Sink printing
// =============================================================================

// Compile-time Sink overloads
template <typename StrProvider, typename... Args>
inline void print(sink s, compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  format_to(s, fmt, args...);
}

template <typename StrProvider, typename... Args>
inline void println(sink s, compile_string_holder<StrProvider> fmt, const Args &...args) noexcept {
  format_to(s, fmt, args...);
  s.put('\n');
}

// Runtime Sink overloads
template <typename... Args> inline void print(sink s, microfmt::string_view fmt_str, const Args &...args) noexcept {
  format_to(s, fmt_str, args...);
}

template <typename... Args> inline void println(sink s, microfmt::string_view fmt_str, const Args &...args) noexcept {
  format_to(s, fmt_str, args...);
  s.put('\n');
}

// =============================================================================
// Bare newline helpers
// =============================================================================

inline void println(sink s) noexcept { s.put('\n'); }

inline void println() noexcept { stdout_sink().put('\n'); }

inline void println(c_file file) noexcept { file_sink(file).put('\n'); }

#if RELOCO_HAS_POSIX_FD
inline void println(c_fd fd) noexcept { fd_sink(fd).put('\n'); }
#endif

} // namespace microfmt
