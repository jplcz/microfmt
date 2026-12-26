// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file detail/abi_check.hpp
 * @brief Link-time guard against mixing `MICROFMT_SHARED` modules built with different microfmt configurations.
 *
 * microfmt's counterpart of `reloco/detail/abi_check.hpp` (whose helpers it reuses): in the `MICROFMT_SHARED_BUILD`
 * translation unit (microfmt_compile.hpp) `MICROFMT_DETAIL_ABI_CHECK(setting)` defines an exported marker function
 * `microfmt_abi_<setting>`; every other `MICROFMT_SHARED` translation unit that includes the header using it keeps a
 * reference to it. A consumer built with a different setting than the microfmt shared library then fails to link
 * (or to load, for a plugin) with the marker's name in the error, instead of running with mismatched layouts.
 * Header-only builds do nothing.
 *
 * Covered: `MICROFMT_DISABLE_DEBUG_FLAG` (layout of the exported `detail::const_char_like` and the string
 * formatters). Settings that only change macros or inline code at the call site (`MICROFMT_COMPACT_STRING`,
 * `MICROFMT_ACTIVE_LEVEL`) may differ freely; `MICROFMT_ENABLE_DEFAULT_LOGGER` is decided by the library under
 * `MICROFMT_SHARED`. reloco's own settings are checked by reloco.
 *
 * Off by default, like reloco's: the markers become part of the shared library's exported interface, which causes
 * trouble once a distribution mixes packages built with and without them. Set `MICROFMT_ENABLE_ABI_CHECK` to 1 (in
 * `microfmt_user_config.hpp` or with `-D`) for the library and every consumer alike to turn it on.
 */

#include "compat.hpp"

#include <reloco/detail/abi_check.hpp>

#if !defined(MICROFMT_ENABLE_ABI_CHECK)
#define MICROFMT_ENABLE_ABI_CHECK 0
#endif

#if !MICROFMT_ENABLE_ABI_CHECK
#define MICROFMT_DETAIL_ABI_CHECK(setting) static_assert(true, "require a semicolon")
#elif defined(MICROFMT_SHARED) && defined(MICROFMT_SHARED_BUILD)
#define MICROFMT_DETAIL_ABI_CHECK(setting)                                                                             \
  extern "C" RELOCO_UNSAFE_ATTR("only microfmt_compile.hpp defines it, once") MICROFMT_API void RELOCO_DETAIL_ABI_CAT( \
      microfmt_abi_, setting)() noexcept {}                                                                            \
  static_assert(true, "require a semicolon")
#elif defined(MICROFMT_SHARED) && defined(_MSC_VER) && !defined(__clang__)
#define MICROFMT_DETAIL_ABI_CHECK(setting)                                                                             \
  extern "C" MICROFMT_API void RELOCO_DETAIL_ABI_CAT(microfmt_abi_, setting)() noexcept;                               \
  __pragma(comment(linker, "/include:" RELOCO_DETAIL_ABI_IMPORT_PREFIX RELOCO_DETAIL_ABI_STR(RELOCO_DETAIL_ABI_CAT(    \
                               microfmt_abi_, setting)))) static_assert(true, "require a semicolon")
#elif defined(MICROFMT_SHARED)
#define MICROFMT_DETAIL_ABI_CHECK(setting)                                                                             \
  extern "C" MICROFMT_API void RELOCO_DETAIL_ABI_CAT(microfmt_abi_, setting)() noexcept;                               \
  namespace {                                                                                                          \
  [[maybe_unused]] RELOCO_DETAIL_ABI_KEEP void (*const RELOCO_DETAIL_ABI_CAT(microfmt_abi_ref_, setting))() noexcept = \
      &RELOCO_DETAIL_ABI_CAT(microfmt_abi_, setting);                                                                  \
  }                                                                                                                    \
  static_assert(true, "require a semicolon")
#else
#define MICROFMT_DETAIL_ABI_CHECK(setting) static_assert(true, "require a semicolon")
#endif
