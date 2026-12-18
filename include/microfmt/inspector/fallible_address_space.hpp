// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file fallible_address_space.hpp @brief Fallible local address space with signal-safe fault recovery and
 * customizable TLS. */

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <setjmp.h>
#include <signal.h>
#include <type_traits>
#include <unistd.h>

// clang-format off
#include "../microfmt.hpp"
#include <reloco/tls_provider.hpp>
#include "address_space.hpp"
// clang-format on

/*
 * NOTE: This file works only on targets with support for POSIX signals
 */

namespace microfmt {

/**
 * @brief Tag identifying the fallible local address space.
 *
 * A read of an unmapped address fails instead of crashing, but a write through the space can still change any
 * mapped memory of this process, and a read races with whatever writes the memory: creating the tag is unsafe, as
 * for @ref local_space_tag.
 */
struct fallible_local_space_tag {
  RELOCO_UNSAFE("every address written through the space must be valid to write, and memory read through it must not "
                "be written concurrently: the space accesses this process's memory directly")
  constexpr explicit fallible_local_space_tag() noexcept = default;
};

namespace detail {

/**
 * @brief Context holding the jump buffer and active state for signal-safe memory fault recovery.
 */
struct MICROFMT_API_CLASS fault_recovery_context {
  RELOCO_UNSAFE("the C library's jump buffer, an array type; only sigsetjmp and siglongjmp touch it")
  sigjmp_buf env;
  bool active{false};
};

/**
 * @brief Unique tag to isolate the fallible address space's TLS storage slot.
 */
struct fallible_space_tls_tag {};

/**
 * @brief The calling thread's recovery context, or nullptr when no fallible
 * operation is active on it (also on a `tls_provider::get()` failure).
 *
 * `MICROFMT_API`, like `fallible_tls_set`: under `MICROFMT_SHARED` both
 * bodies, and with them the thread-local slot, exist only in the
 * `MICROFMT_SHARED_BUILD` translation unit (fallible_address_space.ipp,
 * pulled in by microfmt_compile.hpp). Otherwise every shared object would
 * get its own copy of the slot, while the SIGSEGV/SIGBUS handler is
 * process-wide: whichever module installed it last would read its own empty
 * copy when another module's guarded read faults, and re-raise the signal
 * instead of recovering.
 */
[[nodiscard]] MICROFMT_API fault_recovery_context *fallible_tls_get() noexcept;

/** @brief Sets the calling thread's recovery-context slot; returns `false`
 * if the underlying `tls_provider::set()` itself failed (surfaced to
 * callers the same way a fault during the guarded copy is). */
MICROFMT_API bool fallible_tls_set(fault_recovery_context *ctx) noexcept;

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "fallible_address_space.ipp"
#endif

inline void fallible_signal_handler(int sig, siginfo_t *, void *) noexcept {
  RELOCO_UNSAFE("a signal handler: the slot holds null or the context of a guarded copy still running on this "
                "thread, whose sigsetjmp frame is live; the jump skips only the copy, which owns nothing") {
    auto *ctx = fallible_tls_get();
    if (ctx && ctx->active) {
      siglongjmp(ctx->env, sig);
    }

    // If no fallible operation is active, restore default signal handler and re-raise
    struct sigaction sa{};
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, nullptr);
    raise(sig);
  }
}

inline bool install_fallible_handlers() noexcept {
  static const bool initialized = []() noexcept {
    RELOCO_UNSAFE("sigaction reads the local action it is given") {
      struct sigaction sa{};
      sa.sa_sigaction = fallible_signal_handler;
      sa.sa_flags = SA_SIGINFO;
      sigemptyset(&sa.sa_mask);
      sigaction(SIGSEGV, &sa, nullptr);
      sigaction(SIGBUS, &sa, nullptr);
    }
    return true;
  }();
  return initialized;
}

/**
 * @brief Runs @p copy with SIGSEGV/SIGBUS turned into a `false` result. Nesting-safe: the previous recovery
 * context is restored on every path.
 */
template <typename Copy> bool guarded_copy(Copy &&copy) noexcept {
  install_fallible_handlers();
  fault_recovery_context fault_ctx{};
  fault_ctx.active = true;
  fault_recovery_context *const old_ctx = fallible_tls_get();
  bool ok = false;
  RELOCO_UNSAFE("the slot points at fault_ctx only while this frame, which holds the jump target, is live; a fault "
                "jumps back over the copy alone, which owns nothing to destroy") {
    if (!fallible_tls_set(&fault_ctx))
      return false;
    if (sigsetjmp(fault_ctx.env, 1) == 0) {
      ok = static_cast<Copy &&>(copy)();
    }
    fallible_tls_set(old_ctx);
  }
  return ok;
}

} // namespace detail

/**
 * @brief Traits for @ref fallible_local_space_tag providing fault-safe memory reads and writes.
 */
template <> struct address_space_traits<fallible_local_space_tag> {
  using context_type = void;

  static bool read_bytes(uintptr_t addr, span<std::byte> dest) noexcept {
    if (addr == 0)
      return false;
    if (dest.empty())
      return true;
    return detail::guarded_copy([&]() noexcept {
      RELOCO_UNSAFE("a fallible_local_space_tag exists only where its creator vouched for the reads; an unmapped "
                    "address faults into guarded_copy") {
        std::memcpy(dest.data(), reinterpret_cast<const void *>(addr), dest.size());
      }
      return true;
    });
  }

  static bool write_bytes(uintptr_t addr, span<const std::byte> src) noexcept {
    if (addr == 0)
      return false;
    if (src.empty())
      return true;
    return detail::guarded_copy([&]() noexcept {
      RELOCO_UNSAFE("a fallible_local_space_tag exists only where its creator vouched that the addresses written are "
                    "valid") {
        std::memcpy(reinterpret_cast<void *>(addr), src.data(), src.size());
      }
      return true;
    });
  }

  static bool read_string(uintptr_t addr, span<char> dest, size_t &out_len, bool &null_term) noexcept {
    if (addr == 0)
      return false;
    size_t length = dest.size();
    bool terminated = false;
    const bool ok = detail::guarded_copy([&]() noexcept {
      for (size_t i = 0; i < dest.size(); ++i) {
        RELOCO_UNSAFE("a fallible_local_space_tag exists only where its creator vouched for the reads; an unmapped "
                      "address faults into guarded_copy") {
          dest[i] = reinterpret_cast<const char *>(addr)[i];
        }
        if (dest[i] == '\0') {
          length = i;
          terminated = true;
          break;
        }
      }
      return true;
    });
    if (ok) {
      out_len = length;
      null_term = terminated;
    }
    return ok;
  }
};

} // namespace microfmt
