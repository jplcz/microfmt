// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file stack_usage.hpp
 * @brief Stack high-water marks, overflow guards and canaries, read through an `address_space_ref`.
 *
 * Most RTOSes fill a thread's stack with a known pattern when they create it (FreeRTOS `0xa5`, Zephyr `0xaa`,
 * ThreadX `0xef`). Bytes the thread has ever used no longer hold the pattern, so scanning from the far end of the
 * stack (the end it grows towards) for the first byte that differs gives the deepest point it ever reached:
 *
 * @code
 * microfmt::stack_region region{stack_base, stack_size};          // lowest address, size; grows down
 * microfmt::stack_check_options options;
 * options.pattern = microfmt::stack_fill_pattern::freertos();
 * options.guard_bytes = 16;                                         // like configCHECK_FOR_STACK_OVERFLOW 2
 * options.sp = regs_sp;                                             // optional: the current depth too
 * reloco::array<std::byte, 64> scratch{};
 * auto report = microfmt::measure_stack_usage(space, region, options, scratch.as_span());
 * if (report) {
 *   microfmt::format_to(out, "{}", *report);  // 1840/4096 B (44%), current 512 B
 *   microfmt::set_thread_stack_usage(thread, *report);
 * }
 * @endcode
 *
 * The scan reads `scratch`-sized chunks and stops at the first used byte, so it reads only the unused part of
 * the stack (plus one chunk), never the whole of it. A used byte that happens to equal the pattern makes the
 * high-water mark look a few bytes lower than it was; a guard zone (`guard_bytes`) catches a stack that ran past
 * its end in a way the scan alone would miss.
 *
 * `paint_stack` writes the pattern, for stacks the RTOS does not fill (painting below the current stack pointer
 * lets a running thread be measured from then on).
 *
 * **In a kernel** (or any code inspecting stacks in its own address space), use the direct forms, which need no
 * address space or scratch, use constant stack, allocate and lock nothing, and are marked
 * `RELOCO_NO_SANITIZE_ADDRESS` so reading unused stack does not trip KASAN or ASan:
 *
 * - `measure_local_stack(region, options)`: the full scan, e.g. when a kernel thread exits.
 * - `quick_local_stack_check(region, options)`: guard zone, stack pointer and canary only, in time proportional
 *   to `guard_bytes`, for an exception or interrupt handler (`approximate_stack_pointer()` for its own stack).
 * - `paint_local_stack(region, pattern[, sp, margin])`: at thread creation.
 *
 * @code
 * // In the thread-exit path:
 * const auto r = microfmt::measure_local_stack({t->stack_base, t->stack_size}, options);
 * if (r.overflowed()) { panic(...); }
 * stats.record(t->id, r.high_water);
 *
 * // In an exception handler, on the faulting thread's stack:
 * options.sp = frame->sp;
 * if (microfmt::quick_local_stack_check({cur->stack_base, cur->stack_size}, options).overflowed()) { ... }
 * @endcode
 */

#include "../microfmt.hpp"
#include "address_space.hpp"
#include "thread.hpp"

#include <cstddef>
#include <cstdint>

namespace microfmt {

/** @brief Which way a stack grows. */
enum class stack_growth : uint8_t { down, up };

/** @brief A stack: its lowest address, its size in bytes, and which way it grows. */
struct MICROFMT_API_CLASS stack_region {
  uintptr_t base{0};
  size_t size{0};
  stack_growth growth{stack_growth::down};

  /** @brief The address one past the highest byte. */
  [[nodiscard]] constexpr uintptr_t end() const noexcept { return base + size; }
};

/**
 * @brief The pattern a stack is filled with: 1 to 8 bytes, repeated so that byte `i` of the pattern sits at
 * every address `a` with `a % length == i` (a word pattern is laid down on aligned words).
 */
struct MICROFMT_API_CLASS stack_fill_pattern {
  reloco::array<std::byte, 8> bytes{};
  uint8_t length{0};

  /** @brief One byte, repeated. */
  [[nodiscard]] static constexpr stack_fill_pattern byte(uint8_t value) noexcept {
    stack_fill_pattern p;
    p.bytes[0] = static_cast<std::byte>(value);
    p.length = 1;
    return p;
  }
  /** @brief A 32-bit word, in little-endian byte order (the target's, for most). */
  [[nodiscard]] static constexpr stack_fill_pattern word32_le(uint32_t value) noexcept {
    stack_fill_pattern p;
    for (unsigned i = 0; i < 4; ++i) {
      p.bytes[i] = static_cast<std::byte>((value >> (8U * i)) & 0xFFU);
    }
    p.length = 4;
    return p;
  }
  /** @brief A 32-bit word, in big-endian byte order. */
  [[nodiscard]] static constexpr stack_fill_pattern word32_be(uint32_t value) noexcept {
    stack_fill_pattern p;
    for (unsigned i = 0; i < 4; ++i) {
      p.bytes[i] = static_cast<std::byte>((value >> (8U * (3U - i))) & 0xFFU);
    }
    p.length = 4;
    return p;
  }

  /** @brief FreeRTOS (`tskSTACK_FILL_BYTE`). */
  [[nodiscard]] static constexpr stack_fill_pattern freertos() noexcept { return byte(0xA5); }
  /** @brief Zephyr (`CONFIG_INIT_STACKS`). */
  [[nodiscard]] static constexpr stack_fill_pattern zephyr() noexcept { return byte(0xAA); }
  /** @brief ThreadX (`TX_STACK_FILL`, `0xefefefef`). */
  [[nodiscard]] static constexpr stack_fill_pattern threadx() noexcept { return byte(0xEF); }

  /** @brief The pattern byte expected at @p address. */
  [[nodiscard]] constexpr std::byte at(uintptr_t address) const noexcept {
    return bytes[static_cast<size_t>(address % length)];
  }
};

/** @brief A canary: @p size bytes (at most 8) at @p address that must still read as @p value. */
struct MICROFMT_API_CLASS stack_canary {
  uintptr_t address{0};
  reloco::array<std::byte, 8> value{};
  uint8_t size{0};

  /** @brief A 32-bit canary, in little-endian byte order. */
  [[nodiscard]] static constexpr stack_canary word32_le(uintptr_t at, uint32_t word) noexcept {
    stack_canary c;
    c.address = at;
    for (unsigned i = 0; i < 4; ++i) {
      c.value[i] = static_cast<std::byte>((word >> (8U * i)) & 0xFFU);
    }
    c.size = 4;
    return c;
  }
};

/** @brief What `measure_stack_usage` checks. */
struct MICROFMT_API_CLASS stack_check_options {
  stack_fill_pattern pattern{stack_fill_pattern::byte(0xA5)};
  /** @brief Bytes at the far end of the stack that must still hold the pattern (0: no guard zone). */
  size_t guard_bytes{0};
  /** @brief The current stack pointer, when known (0: unknown). */
  uintptr_t sp{0};
  /** @brief A canary to check (size 0: none). */
  stack_canary canary{};
};

enum class canary_state : uint8_t { not_checked, intact, corrupted };

/** @brief The result of `measure_stack_usage`. Sizes are in bytes. */
struct MICROFMT_API_CLASS stack_usage_report {
  size_t size{0};
  /** @brief The most the stack has ever used: from its start to the deepest byte that lost the pattern. */
  size_t high_water{0};
  /** @brief Never used: `size - high_water`. */
  size_t unused{0};
  /** @brief In use now, from the stack pointer (when known and inside the stack). */
  size_t current{0};
  /** @brief The whole stack was scanned, so `high_water` and `unused` are known (not after a quick check). */
  bool scanned{false};
  bool sp_known{false};
  bool sp_in_range{false};
  /** @brief The guard zone still holds the pattern (always true without one). */
  bool guard_intact{true};
  canary_state canary{canary_state::not_checked};

  /** @brief The stack ran out: no unused byte left (when scanned), the guard zone or canary was overwritten, or
   * the stack pointer is outside the stack. */
  [[nodiscard]] constexpr bool overflowed() const noexcept {
    return (scanned && unused == 0) || !guard_intact || canary == canary_state::corrupted || (sp_known && !sp_in_range);
  }
  /** @brief `high_water` as a whole percentage of `size`. */
  [[nodiscard]] constexpr unsigned percent_used() const noexcept {
    return size == 0 ? 0U : static_cast<unsigned>((static_cast<uint64_t>(high_water) * 100U) / size);
  }
};

namespace detail {

/** @brief Fills in the stack-pointer fields of @p report. */
constexpr void record_stack_pointer(stack_usage_report &report, const stack_region &region, uintptr_t sp) noexcept {
  if (sp == 0) {
    return;
  }
  report.sp_known = true;
  report.sp_in_range = sp >= region.base && sp <= region.end();
  if (report.sp_in_range) {
    report.current = region.growth == stack_growth::down ? static_cast<size_t>(region.end() - sp)
                                                         : static_cast<size_t>(sp - region.base);
  }
}

[[nodiscard]] constexpr bool valid_pattern(const stack_fill_pattern &p) noexcept {
  return p.length != 0 && p.length <= p.bytes.size();
}

/** @brief Checks @p canary in the caller's own address space. Unsafe: its `size` bytes at `address` are readable. */
RELOCO_UNSAFE("canary.address is readable for canary.size bytes")
RELOCO_NO_SANITIZE_ADDRESS inline canary_state check_local_canary(const stack_canary &canary) noexcept {
  RELOCO_UNSAFE("canary.address is readable for canary.size bytes") {
    if (canary.size == 0 || canary.size > canary.value.size()) {
      return canary_state::not_checked;
    }
    canary_state state = canary_state::intact;
    const auto *seen = reinterpret_cast<const std::byte *>(canary.address);
    for (size_t i = 0; i < canary.size; ++i) {
      if (seen[i] != canary.value[i]) {
        state = canary_state::corrupted;
      }
    }
    return state;
  }
}

} // namespace detail

/**
 * @brief Measures the stack in @p region of @p space: its high-water mark, the guard zone, the canary and the
 * current depth (see the file comment). @p scratch holds one chunk of stack at a time (any size from 1; 32 to
 * 256 bytes is a good choice).
 *
 * @return The report, or the error reading @p space (`empty_buffer` for an empty @p scratch, `invalid_address`
 * for an empty region or pattern).
 */
[[nodiscard]] inline expected<stack_usage_report, address_space_error>
measure_stack_usage(const address_space_ref &space, const stack_region &region, const stack_check_options &options,
                    span<std::byte> scratch) noexcept {
  if (scratch.empty()) {
    return reloco::unexpected(address_space_error::empty_buffer);
  }
  if (region.size == 0 || options.pattern.length == 0 || options.pattern.length > options.pattern.bytes.size()) {
    return reloco::unexpected(address_space_error::invalid_address);
  }
  stack_usage_report report;
  report.size = region.size;
  report.scanned = true;

  // Walk from the far end (where the stack grows to) towards its start, counting bytes that hold the pattern.
  const bool down = region.growth == stack_growth::down;
  size_t unused = 0;
  bool done = false;
  while (!done && unused < region.size) {
    const size_t n = region.size - unused < scratch.size() ? region.size - unused : scratch.size();
    const uintptr_t chunk = down ? region.base + unused : region.end() - unused - n;
    if (auto r = space.read_bytes(chunk, scratch.first(n)); !r) {
      return reloco::unexpected(r.error());
    }
    for (size_t i = 0; i < n; ++i) {
      const size_t at = down ? i : n - 1 - i;
      if (scratch[at] != options.pattern.at(chunk + at)) {
        done = true;
        break;
      }
      ++unused;
    }
  }
  report.unused = unused;
  report.high_water = region.size - unused;
  report.guard_intact = unused >= options.guard_bytes;

  detail::record_stack_pointer(report, region, options.sp);

  if (options.canary.size != 0) {
    if (options.canary.size > options.canary.value.size()) {
      return reloco::unexpected(address_space_error::invalid_buffer);
    }
    reloco::array<std::byte, 8> seen{};
    if (auto r = space.read_bytes(options.canary.address, seen.as_span().first(options.canary.size)); !r) {
      return reloco::unexpected(r.error());
    }
    report.canary = canary_state::intact;
    for (size_t i = 0; i < options.canary.size; ++i) {
      if (seen[i] != options.canary.value[i]) {
        report.canary = canary_state::corrupted;
      }
    }
  }
  return report;
}

/**
 * @brief Fills the stack in @p region with @p pattern, through @p space (which must support writes), so that
 * `measure_stack_usage` can measure it later. Only a stack nothing is using may be painted whole. For a running
 * thread, pass its stack pointer @p sp: only the part beyond it, less @p margin bytes, is painted. That part
 * must not be in use while it is painted (stop the thread, or leave a margin it will not reach meanwhile).
 * @p scratch holds one chunk of the pattern at a time.
 */
[[nodiscard]] inline expected<void, address_space_error>
paint_stack(const address_space_ref &space, const stack_region &region, const stack_fill_pattern &pattern,
            span<std::byte> scratch, uintptr_t sp = 0, size_t margin = 0) noexcept {
  if (scratch.empty()) {
    return reloco::unexpected(address_space_error::empty_buffer);
  }
  if (pattern.length == 0 || pattern.length > pattern.bytes.size()) {
    return reloco::unexpected(address_space_error::invalid_address);
  }
  const bool down = region.growth == stack_growth::down;
  // The part to paint: [first, last).
  uintptr_t first = region.base;
  uintptr_t last = region.end();
  if (sp != 0) {
    if (sp < region.base || sp > region.end()) {
      return reloco::unexpected(address_space_error::invalid_address); // the stack pointer is not in this stack
    }
    if (down) {
      last = sp - region.base > margin ? sp - margin : region.base;
    } else {
      first = region.end() - sp > margin ? sp + margin : region.end();
    }
  }
  for (uintptr_t at = first; at < last;) {
    const size_t n = last - at < scratch.size() ? static_cast<size_t>(last - at) : scratch.size();
    for (size_t i = 0; i < n; ++i) {
      scratch[i] = pattern.at(at + i);
    }
    if (auto r = space.write_bytes(at, scratch.first(n)); !r) {
      return reloco::unexpected(r.error());
    }
    at += n;
  }
  return {};
}

// ---- In the same address space: kernel threads, exception handlers ----------------------------------------------

/**
 * @brief The current frame address: an approximation of the stack pointer (within one frame), for
 * `stack_check_options::sp` when checking the stack the caller runs on.
 */
[[nodiscard]] inline uintptr_t approximate_stack_pointer() noexcept {
#if defined(__GNUC__) || defined(__clang__)
  return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
#else
  volatile unsigned char marker = 0;
  return reinterpret_cast<uintptr_t>(&marker);
#endif
}

/**
 * @brief `measure_stack_usage` for a stack in the caller's own address space, read directly: a kernel measuring a
 * thread's stack when the thread exits, or its own. No address space, scratch, allocation or lock, constant
 * stack use, and no sanitizer reports for reading unused (poisoned) stack. An empty region or pattern gives a
 * report that was not scanned. Unsafe, as reading through a raw pointer is: @p region, and the canary in
 * @p options when it has one, must be readable memory.
 */
RELOCO_UNSAFE("region, and the canary when set, are readable memory of this address space")
[[nodiscard]] RELOCO_NO_SANITIZE_ADDRESS inline stack_usage_report
measure_local_stack(const stack_region &region, const stack_check_options &options) noexcept {
  RELOCO_UNSAFE("region, and the canary when set, are readable memory of this address space") {
    stack_usage_report report;
    report.size = region.size;
    if (region.size == 0 || !detail::valid_pattern(options.pattern)) {
      return report;
    }
    report.scanned = true;
    const bool down = region.growth == stack_growth::down;
    size_t unused = 0;
    const auto *bytes = reinterpret_cast<const std::byte *>(region.base);
    while (unused < region.size) {
      const size_t at = down ? unused : region.size - 1 - unused;
      if (bytes[at] != options.pattern.bytes[static_cast<size_t>((region.base + at) % options.pattern.length)]) {
        break;
      }
      ++unused;
    }
    report.unused = unused;
    report.high_water = region.size - unused;
    report.guard_intact = unused >= options.guard_bytes;
    report.canary = detail::check_local_canary(options.canary);
    detail::record_stack_pointer(report, region, options.sp);
    return report;
  }
}

/**
 * @brief The quick check for an exception or interrupt handler: the guard zone, the stack pointer and the canary
 * only, in time proportional to `guard_bytes`, without scanning the stack (`scanned` stays false). Same
 * guarantees as `measure_local_stack`, and unsafe for the same reason; formats nothing, so a handler can test
 * `overflowed()` and report later.
 */
RELOCO_UNSAFE("region, and the canary when set, are readable memory of this address space")
[[nodiscard]] RELOCO_NO_SANITIZE_ADDRESS inline stack_usage_report
quick_local_stack_check(const stack_region &region, const stack_check_options &options) noexcept {
  RELOCO_UNSAFE("region, and the canary when set, are readable memory of this address space") {
    stack_usage_report report;
    report.size = region.size;
    const size_t guard = options.guard_bytes < region.size ? options.guard_bytes : region.size;
    if (guard != 0 && detail::valid_pattern(options.pattern)) {
      const bool down = region.growth == stack_growth::down;
      const auto *bytes = reinterpret_cast<const std::byte *>(region.base);
      for (size_t i = 0; i < guard; ++i) {
        const size_t at = down ? i : region.size - 1 - i;
        if (bytes[at] != options.pattern.bytes[static_cast<size_t>((region.base + at) % options.pattern.length)]) {
          report.guard_intact = false;
          break;
        }
      }
    }
    report.canary = detail::check_local_canary(options.canary);
    detail::record_stack_pointer(report, region, options.sp);
    return report;
  }
}

/**
 * @brief `paint_stack` for a stack in the caller's own address space, written directly (at kernel thread
 * creation, or below a running thread's stack pointer @p sp less @p margin). Returns false, painting nothing,
 * when the pattern is empty or @p sp is outside the stack. Unsafe: @p region is writable memory that nothing else
 * uses (below @p sp less @p margin, for a running thread's stack).
 */
RELOCO_UNSAFE("region is writable memory of this address space that nothing else uses")
[[nodiscard]] RELOCO_NO_SANITIZE_ADDRESS inline bool paint_local_stack(const stack_region &region,
                                                                       const stack_fill_pattern &pattern,
                                                                       uintptr_t sp = 0, size_t margin = 0) noexcept {
  RELOCO_UNSAFE("region is writable memory of this address space that nothing else uses") {
    if (!detail::valid_pattern(pattern) || (sp != 0 && (sp < region.base || sp > region.end()))) {
      return false;
    }
    uintptr_t first = region.base;
    uintptr_t last = region.end();
    if (sp != 0) {
      if (region.growth == stack_growth::down) {
        last = sp - region.base > margin ? sp - margin : region.base;
      } else {
        first = region.end() - sp > margin ? sp + margin : region.end();
      }
    }
    auto *bytes = reinterpret_cast<std::byte *>(first);
    for (uintptr_t at = first; at < last; ++at) {
      bytes[at - first] = pattern.bytes[static_cast<size_t>(at % pattern.length)];
    }
    return true;
  }
}

/** @brief Records @p report in @p thread's `stack_size` and `stack_usage` (the high-water mark), clamped to 32 bits. */
inline void set_thread_stack_usage(thread_info &thread, const stack_usage_report &report) noexcept {
  constexpr size_t limit = 0xFFFFFFFFU;
  thread.stack_size = static_cast<uint32_t>(report.size < limit ? report.size : limit);
  thread.stack_usage = static_cast<uint32_t>(report.high_water < limit ? report.high_water : limit);
}

/**
 * @brief Formats a `stack_usage_report`: `1840/4096 B (44%)`, then `, current 512 B` when the stack pointer is
 * known, and the problems found (`, guard overwritten`, `, canary corrupted`, `, SP outside stack`,
 * `, OVERFLOW`).
 */
template <> struct formatter<stack_usage_report> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const stack_usage_report &r, const sink &out) const noexcept {
    if (r.scanned) {
      microfmt::format_to(out, "{}/{} B ({}%)", r.high_water, r.size, r.percent_used());
    } else {
      microfmt::format_to(out, "{} B, not scanned", r.size);
    }
    if (r.sp_known && r.sp_in_range) {
      microfmt::format_to(out, ", current {} B", r.current);
    }
    if (!r.guard_intact) {
      out.write(", guard overwritten");
    }
    if (r.canary == canary_state::corrupted) {
      out.write(", canary corrupted");
    }
    if (r.sp_known && !r.sp_in_range) {
      out.write(", SP outside stack");
    }
    if (r.overflowed()) {
      out.write(", OVERFLOW");
    }
  }
};

} // namespace microfmt
