// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file redact.ipp @brief The process-wide redaction policy (see redact.hpp). Included from redact.hpp itself,
 * guarded on MICROFMT_SHARED_PROVIDE_DEFINITIONS: once in every header-only build, and once more from whichever
 * single translation unit builds a MICROFMT_SHARED library (see microfmt_compile.hpp), so a shared build holds
 * one policy. Never included directly. */

namespace detail::redact {

/** @brief The policy, in 32-bit atomics (no 64-bit atomics needed: Cortex-M, 32-bit RISC-V). Only atomics: Sync. */
struct RELOCO_UNSAFE("every member is a std::atomic: all access is synchronized") RELOCO_SYNC policy_state {
  std::atomic<uint32_t> mode_keep{static_cast<uint32_t>(MICROFMT_REDACTION_DEFAULT) | (4U << 8U)};
  reloco::array<std::atomic<uint32_t>, 4> key{};
};

MICROFMT_API policy_state &state() noexcept {
  static policy_state s;
  return s;
}

} // namespace detail::redact

MICROFMT_API redaction_policy get_redaction_policy() noexcept {
  auto &s = detail::redact::state();
  const uint32_t mode_keep = s.mode_keep.load(std::memory_order_acquire);
  redaction_policy p;
  p.mode = static_cast<redaction>(mode_keep & 0xFFU);
  p.keep = static_cast<uint8_t>((mode_keep >> 8U) & 0xFFU);
  p.key.k0 = (static_cast<uint64_t>(s.key[1].load(std::memory_order_relaxed)) << 32U) |
             s.key[0].load(std::memory_order_relaxed);
  p.key.k1 = (static_cast<uint64_t>(s.key[3].load(std::memory_order_relaxed)) << 32U) |
             s.key[2].load(std::memory_order_relaxed);
  return p;
}

MICROFMT_API void set_redaction_policy(const redaction_policy &policy) noexcept {
  auto &s = detail::redact::state();
  s.key[0].store(static_cast<uint32_t>(policy.key.k0), std::memory_order_relaxed);
  s.key[1].store(static_cast<uint32_t>(policy.key.k0 >> 32U), std::memory_order_relaxed);
  s.key[2].store(static_cast<uint32_t>(policy.key.k1), std::memory_order_relaxed);
  s.key[3].store(static_cast<uint32_t>(policy.key.k1 >> 32U), std::memory_order_relaxed);
  // Released after the key: a reader that sees the new mode sees the new key.
  s.mode_keep.store(static_cast<uint32_t>(policy.mode) | (static_cast<uint32_t>(policy.keep) << 8U),
                    std::memory_order_release);
}
