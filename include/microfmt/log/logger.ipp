// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file logger.ipp @brief Out-of-line process-default logger (see logger.hpp). Included from that header, inside
 * namespace microfmt::log, guarded on MICROFMT_SHARED_PROVIDE_DEFINITIONS. Never included directly.
 *
 * Under MICROFMT_SHARED the configured logger pointer below exists only in the MICROFMT_SHARED_BUILD translation unit
 * (microfmt_compile.hpp), so every module reads and writes the same one. */

namespace detail {

[[nodiscard]] inline logger *&configured_default_logger() noexcept {
  static logger *instance = nullptr;
  return instance;
}

} // namespace detail

MICROFMT_API logger *default_logger() noexcept {
  logger *configured = detail::configured_default_logger();
  if (configured != nullptr) {
    return configured;
  }

#if defined(MICROFMT_ENABLE_DEFAULT_LOGGER)
  return &detail::built_in_default_logger();
#else
  return nullptr;
#endif
}

MICROFMT_API void set_default_logger(logger *instance) noexcept { detail::configured_default_logger() = instance; }
