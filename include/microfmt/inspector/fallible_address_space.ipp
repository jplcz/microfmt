// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file fallible_address_space.ipp @brief Out-of-line bodies of
 * detail::fallible_tls_get/fallible_tls_set and the thread-local slot
 * behind them (see fallible_address_space.hpp). Included from that header,
 * inside namespace microfmt::detail, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp).
 * Never included directly. */

/** @brief The tag-differentiated TLS slot holding the active recovery context. */
using fallible_tls = reloco::tls_provider<fault_recovery_context *, fallible_space_tls_tag>;

/*
 * `reloco::tls_provider<T *, Tag>::get()` returns
 * `result<std::reference_wrapper<T *>>` for every model with genuine
 * addressable per-thread storage, or `result<T *>` by value for
 * `RELOCO_TLS_MODEL_PTHREAD`'s bit-packed-pointer specialization (see
 * reloco's `tls_provider.hpp`); this unwraps either shape to a plain
 * pointer, and treats an outright `get()` failure the same as "no fallible
 * operation active" (nullptr), matching the slot's un-set default.
 */
MICROFMT_API fault_recovery_context *fallible_tls_get() noexcept {
  auto result = fallible_tls::get();
  if (!result)
    return nullptr;
  using value_type = std::decay_t<decltype(*result)>;
  if constexpr (std::is_same_v<value_type, std::reference_wrapper<fault_recovery_context *>>) {
    return result->get();
  } else {
    return *result;
  }
}

MICROFMT_API bool fallible_tls_set(fault_recovery_context *ctx) noexcept { return fallible_tls::set(ctx).has_value(); }
