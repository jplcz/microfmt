// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
// SPDX-License-Identifier: BSD-2-Clause

/**
 * @file advanced_scanners.hpp
 * @brief Type-erased, zero-allocation memory scanners for bounded value ranges and complex data dependencies.
 *
 * Provides specialized scanners to search remote address spaces for specific conditions
 * without allocating heap memory. Includes a value range scanner to find scalars within
 * [min, max] bounds, and a dependent value scanner to evaluate sliding-window predicates
 * (useful for verifying multi-field invariants in OS thread blocks without symbols).
 */

#pragma once

#include "../microfmt.hpp"
#include "../reloco.hpp"
#include "address_space.hpp"
#include "memory_pattern_scanner.hpp" // For memory_scan_result and linear_memory_scanner_context
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <reloco/function_ref.hpp>
#include <reloco/int_ops.hpp>
#include <type_traits>
#include <utility>

namespace microfmt {

// ============================================================================
// Value Range Scanner (Finds T where min <= val <= max)
// ============================================================================

/**
 * @brief Static customization point for scanning memory for a scalar within a specific range.
 * @tparam Tag Tag identifying the scanner implementation.
 * @tparam T Trivially copyable scalar type being scanned.
 */
template <typename Tag, typename T> struct value_range_scanner_traits;

/**
 * @brief Type-erased reference for scanning memory for a scalar value within a [min, max] range.
 *
 * Abstracts the underlying memory traversal and chunking logic. Iterates over the address
 * space at a specified stride, interpreting bytes as type `T` and comparing them against bounds.
 *
 * @tparam T Trivially copyable type to interpret from memory.
 */
template <typename T> class RELOCO_POINTER value_range_scanner_ref {
public:
  static_assert(reloco::is_from_bytes_v<T>, "a value range scan makes T values from memory bytes: T must be valid for "
                                            "every bit pattern (RELOCO_FROM_BYTES, zerocopy's FromBytes)");

  struct vtable {
    expected<memory_scan_result, address_space_error> (*scan)(const void *ctx, uintptr_t start_addr,
                                                              size_t search_length, const T &min_val, const T &max_val,
                                                              size_t stride) noexcept;
  };

  constexpr value_range_scanner_ref() noexcept = default;

  template <typename Tag, typename Traits = value_range_scanner_traits<Tag, T>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  constexpr explicit value_range_scanner_ref(Tag) noexcept : ctx_(nullptr), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()) {}

  template <typename Tag, typename Context, typename Traits = value_range_scanner_traits<Tag, T>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type> &&
                                 std::is_convertible_v<const Context *, const typename Traits::context_type *>,
                             int> = 0>
  constexpr value_range_scanner_ref(Tag,
                                    const Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : ctx_(static_cast<const typename Traits::context_type *>(&ctx)), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()) {}

  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr value_range_scanner_ref(Tag, Context &&) = delete;

  template <typename Tag, typename Traits = value_range_scanner_traits<Tag, T>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  [[nodiscard]] static constexpr value_range_scanner_ref make() noexcept {
    return value_range_scanner_ref(Tag{});
  }

  template <typename Tag, typename Context, typename Traits = value_range_scanner_traits<Tag, T>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type>, int> = 0>
  [[nodiscard]] static constexpr value_range_scanner_ref make(const Context &context RELOCO_LIFETIMEBOUND) noexcept {
    return value_range_scanner_ref(Tag{}, context);
  }

  /**
   * @brief Scans memory for a value falling within the inclusive bounds [min_val, max_val].
   * @param start_addr Absolute memory address to begin scanning.
   * @param search_length Maximum number of bytes to inspect.
   * @param min_val Minimum acceptable value (inclusive).
   * @param max_val Maximum acceptable value (inclusive).
   * @param stride Byte alignment to step forward after each window check.
   */
  [[nodiscard]] expected<memory_scan_result, address_space_error> scan(uintptr_t start_addr, size_t search_length,
                                                                       const T &min_val, const T &max_val,
                                                                       size_t stride = alignof(T)) const noexcept {
    if (!vtbl_)
      return reloco::unexpected(address_space_error::invalid_handle);
    return vtbl_->scan(ctx_.get(), start_addr, search_length, min_val, max_val, stride);
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return static_cast<bool>(vtbl_); }

private:
  template <typename Tag>
  static expected<memory_scan_result, address_space_error> scan_entry(const void *context, uintptr_t start_addr,
                                                                      size_t search_length, const T &min_val,
                                                                      const T &max_val, size_t stride) noexcept {
    using context_type = typename value_range_scanner_traits<Tag, T>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      return value_range_scanner_traits<Tag, T>::scan(start_addr, search_length, min_val, max_val, stride);
    } else {
      const auto &typed_context = context_as<const context_type>(context);
      return value_range_scanner_traits<Tag, T>::scan(typed_context, start_addr,
                                                      search_length, min_val, max_val, stride);
    }
  }

  // The context a constructor stored next to Tag's table: entries of s_vtbl<Tag> run only on it.
  template <typename Context> [[nodiscard]] static Context &context_as(const void *context RELOCO_LIFETIMEBOUND) noexcept {
    RELOCO_UNSAFE("s_vtbl<Tag> is paired only with a context of Tag's context_type, stored by the constructor, which "
                  "keeps it borrowed for as long as the handle lives") {
      return *static_cast<Context *>(const_cast<void *>(context));
    }
  }

  template <typename Tag> static constexpr vtable s_vtbl{&scan_entry<Tag>};

  value_ptr<const void> ctx_{};
  reloco::static_ptr<const vtable> vtbl_{};
};

/**
 * @brief Typed wrapper owning the context for a value range scanner.
 *
 * Retains state necessary for the scanning operation and provides a type-erased
 * `value_range_scanner_ref` for interoperability with generic scanning algorithms.
 *
 * @tparam Tag Tag identifying the scanner implementation.
 * @tparam T Trivially copyable type to interpret from memory.
 */
template <typename Tag, typename T,
          bool Stateless = std::is_void_v<typename value_range_scanner_traits<Tag, T>::context_type>>
class value_range_scanner;

template <typename Tag, typename T> class RELOCO_OWNER value_range_scanner<Tag, T, false> {
public:
  using traits_type = value_range_scanner_traits<Tag, T>;
  using context_type = typename value_range_scanner_traits<Tag, T>::context_type;

  constexpr explicit value_range_scanner(context_type context) noexcept : context_(std::move(context)) {}

  [[nodiscard]] constexpr context_type &context() & noexcept RELOCO_LIFETIMEBOUND {
    return context_;
  }

  [[nodiscard]] constexpr const context_type &context() const & noexcept RELOCO_LIFETIMEBOUND {
    return context_;
  }

  [[nodiscard]] constexpr value_range_scanner_ref<T> ref() const & noexcept RELOCO_LIFETIMEBOUND {
    return value_range_scanner_ref<T>(Tag{}, context_);
  }

  [[nodiscard]] explicit constexpr operator value_range_scanner_ref<T>() const & noexcept RELOCO_LIFETIMEBOUND {
    return ref();
  }

  context_type &context() && = delete;
  const context_type &context() const && = delete;
  value_range_scanner_ref<T> ref() const && = delete;
  operator value_range_scanner_ref<T>() const && = delete;

private:
  context_type context_;
};

template <typename Tag, typename T> class value_range_scanner<Tag, T, true> {
public:
  using traits_type = value_range_scanner_traits<Tag, T>;
  using context_type = void;

  [[nodiscard]] static constexpr value_range_scanner_ref<T> ref() noexcept { return value_range_scanner_ref<T>(Tag{}); }
};

// ============================================================================
// Dependent Value Scanner (Custom predicate over a sliding window)
// ============================================================================

/**
 * @brief A logical predicate over a memory window, as Rust's `&dyn Fn(&[u8]) -> bool`: any callable, its state
 * borrowed for the call.
 * @return True if the memory window (`window_size` bytes) satisfies the predicate.
 */
using dependent_predicate_fn = reloco::function_ref<bool(span<const std::byte> window)>;

/**
 * @brief Static customization point for scanning memory using a sliding-window predicate.
 * @tparam Tag Tag identifying the scanner implementation.
 */
template <typename Tag> struct dependent_value_scanner_traits;

/**
 * @brief Type-erased reference for scanning memory using a custom logical predicate.
 *
 * Iterates a sliding window over the remote address space, invoking a caller-provided
 * callback on each chunk. Ideal for locating complex data structures (like OS control
 * blocks) by validating internal constraints (e.g., magic numbers combined with
 * bounds-checked enums) when debugging symbols are unavailable.
 */
class RELOCO_POINTER dependent_value_scanner_ref {
public:
  struct vtable {
    expected<memory_scan_result, address_space_error> (*scan)(const void *ctx, uintptr_t start_addr,
                                                              size_t search_length, size_t window_size, size_t stride, dependent_predicate_fn predicate) noexcept = nullptr;
  };

  constexpr dependent_value_scanner_ref() noexcept = default;

  template <typename Tag, typename Traits = dependent_value_scanner_traits<Tag>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  constexpr explicit dependent_value_scanner_ref(Tag) noexcept : ctx_(nullptr), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()) {}

  template <typename Tag, typename Context, typename Traits = dependent_value_scanner_traits<Tag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type> &&
                                 std::is_convertible_v<const Context *, const typename Traits::context_type *>,
                             int> = 0>
  constexpr dependent_value_scanner_ref(
      Tag, const Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : ctx_(static_cast<const typename Traits::context_type *>(&ctx)), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()) {}

  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr dependent_value_scanner_ref(Tag, Context &&) = delete;

  template <typename Tag, typename Traits = dependent_value_scanner_traits<Tag>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  [[nodiscard]] static constexpr dependent_value_scanner_ref make() noexcept {
    return dependent_value_scanner_ref(Tag{});
  }

  template <typename Tag, typename Context, typename Traits = dependent_value_scanner_traits<Tag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type>, int> = 0>
  [[nodiscard]] static constexpr dependent_value_scanner_ref
  make(const Context &context RELOCO_LIFETIMEBOUND) noexcept {
    return dependent_value_scanner_ref(Tag{}, context);
  }

  /**
   * @brief Scans memory using a custom sliding-window callback.
   * @param start_addr Absolute memory address to begin scanning.
   * @param search_length Maximum number of bytes to inspect.
   * @param window_size Byte width passed to the predicate function.
   * @param stride Byte alignment to step forward after each window check.
   * @param predicate Callback returning true if the window contents match the target structure.
   */
  [[nodiscard]] expected<memory_scan_result, address_space_error> scan(uintptr_t start_addr, size_t search_length,
                                                                       size_t window_size, size_t stride,
                                                                       dependent_predicate_fn predicate) const noexcept {
    if (!vtbl_)
      return reloco::unexpected(address_space_error::invalid_handle);
    return vtbl_->scan(ctx_.get(), start_addr, search_length, window_size, stride, predicate);
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return static_cast<bool>(vtbl_); }

private:
  template <typename Tag>
  static expected<memory_scan_result, address_space_error>
  scan_entry(const void *context, uintptr_t start_addr, size_t search_length, size_t window_size, size_t stride,
             dependent_predicate_fn predicate) noexcept {
    using context_type = typename dependent_value_scanner_traits<Tag>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      return dependent_value_scanner_traits<Tag>::scan(start_addr, search_length, window_size, stride, predicate);
    } else {
      const auto &typed_context = context_as<const context_type>(context);
      return dependent_value_scanner_traits<Tag>::scan(typed_context, start_addr,
                                                       search_length, window_size, stride, predicate);
    }
  }

  // The context a constructor stored next to Tag's table: entries of s_vtbl<Tag> run only on it.
  template <typename Context> [[nodiscard]] static Context &context_as(const void *context RELOCO_LIFETIMEBOUND) noexcept {
    RELOCO_UNSAFE("s_vtbl<Tag> is paired only with a context of Tag's context_type, stored by the constructor, which "
                  "keeps it borrowed for as long as the handle lives") {
      return *static_cast<Context *>(const_cast<void *>(context));
    }
  }

  template <typename Tag> static constexpr vtable s_vtbl{&scan_entry<Tag>};

  value_ptr<const void> ctx_{};
  reloco::static_ptr<const vtable> vtbl_{};
};

/**
 * @brief Typed wrapper owning the context for a dependent value scanner.
 *
 * Retains state necessary for sliding-window memory traversal and provides a type-erased
 * `dependent_value_scanner_ref` for interoperability.
 *
 * @tparam Tag Tag identifying the scanner implementation.
 */
template <typename Tag, bool Stateless = std::is_void_v<typename dependent_value_scanner_traits<Tag>::context_type>>
class dependent_value_scanner;

template <typename Tag> class RELOCO_OWNER dependent_value_scanner<Tag, false> {
public:
  using traits_type = dependent_value_scanner_traits<Tag>;
  using context_type = typename dependent_value_scanner_traits<Tag>::context_type;

  constexpr explicit dependent_value_scanner(context_type context) noexcept : context_(std::move(context)) {}

  [[nodiscard]] constexpr context_type &context() & noexcept RELOCO_LIFETIMEBOUND {
    return context_;
  }

  [[nodiscard]] constexpr const context_type &context() const & noexcept RELOCO_LIFETIMEBOUND {
    return context_;
  }

  [[nodiscard]] constexpr dependent_value_scanner_ref ref() const & noexcept RELOCO_LIFETIMEBOUND {
    return dependent_value_scanner_ref(Tag{}, context_);
  }

  [[nodiscard]] explicit constexpr operator dependent_value_scanner_ref() const & noexcept RELOCO_LIFETIMEBOUND {
    return ref();
  }

  context_type &context() && = delete;
  const context_type &context() const && = delete;
  dependent_value_scanner_ref ref() const && = delete;
  operator dependent_value_scanner_ref() const && = delete;

private:
  context_type context_;
};

template <typename Tag> class dependent_value_scanner<Tag, true> {
public:
  using traits_type = dependent_value_scanner_traits<Tag>;
  using context_type = void;

  [[nodiscard]] static constexpr dependent_value_scanner_ref ref() noexcept {
    return dependent_value_scanner_ref(Tag{});
  }
};

// ============================================================================
// Standard Implementations (Backed by linear_memory_scanner_context)
// ============================================================================

template <typename T> struct linear_value_range_scanner_tag {};
struct linear_dependent_value_scanner_tag {};

// Range Scanner Traits
template <typename T> struct value_range_scanner_traits<linear_value_range_scanner_tag<T>, T> {
  using context_type = linear_memory_scanner_context;

  static expected<memory_scan_result, address_space_error> scan(const context_type &ctx, uintptr_t start_addr,
                                                                size_t search_length, const T &min_val,
                                                                const T &max_val, size_t stride) noexcept {
    if (stride == 0)
      stride = 1;
    const size_t window_size = sizeof(T);
    if (ctx.scratch.size() < window_size)
      return reloco::unexpected(address_space_error::invalid_buffer);
    if (!ctx.space)
      return reloco::unexpected(address_space_error::invalid_handle);

    uintptr_t current_addr = start_addr;
    size_t remaining = search_length;

    while (remaining >= window_size) {
      size_t to_read = (remaining < ctx.scratch.size()) ? remaining : ctx.scratch.size();
      auto read_res = ctx.space.read_bytes(current_addr, ctx.scratch.first(to_read));
      if (!read_res)
        return reloco::unexpected(read_res.error());

      size_t search_limit = to_read - window_size;
      for (size_t offset = 0; offset <= search_limit; offset += stride) {
        const auto val = reloco::read_from_prefix<T>(ctx.scratch.subspan(offset, window_size));
        if (val && *val >= min_val && *val <= max_val) {
          if (current_addr > std::numeric_limits<uintptr_t>::max() - offset) {
            return reloco::unexpected(address_space_error::invalid_address);
          }
          return memory_scan_result{true, current_addr + offset};
        }
      }

      size_t advance = ((search_limit) / stride) * stride + stride;
      if (current_addr > std::numeric_limits<uintptr_t>::max() - advance) {
        return reloco::unexpected(address_space_error::invalid_address);
      }
      current_addr += advance;
      remaining = (advance > remaining) ? 0 : remaining - advance;
    }
    return memory_scan_result{false, 0};
  }
};

// Dependent Scanner Traits
template <> struct dependent_value_scanner_traits<linear_dependent_value_scanner_tag> {
  using context_type = linear_memory_scanner_context;

  static expected<memory_scan_result, address_space_error> scan(const context_type &ctx, uintptr_t start_addr,
                                                                size_t search_length, size_t window_size, size_t stride,
                                                                dependent_predicate_fn predicate) noexcept {
    if (stride == 0)
      stride = 1;
    if (window_size == 0)
      return reloco::unexpected(address_space_error::invalid_buffer);
    if (ctx.scratch.size() < window_size)
      return reloco::unexpected(address_space_error::invalid_buffer);
    if (!ctx.space)
      return reloco::unexpected(address_space_error::invalid_handle);

    uintptr_t current_addr = start_addr;
    size_t remaining = search_length;

    while (remaining >= window_size) {
      const size_t to_read = (remaining < ctx.scratch.size()) ? remaining : ctx.scratch.size();
      auto read_res = ctx.space.read_bytes(current_addr, ctx.scratch.first(to_read));
      if (!read_res)
        return reloco::unexpected(read_res.error());

      const size_t search_limit = to_read - window_size;
      for (size_t offset = 0; offset <= search_limit; offset += stride) {
        if (predicate(ctx.scratch.subspan(offset, window_size))) {
          if (current_addr > std::numeric_limits<uintptr_t>::max() - offset) {
            return reloco::unexpected(address_space_error::invalid_address);
          }
          return memory_scan_result{true, current_addr + offset};
        }
      }

      const size_t advance =
          reloco::saturating_sum(reloco::saturating_product((search_limit) / stride, stride), stride);
      if (current_addr > std::numeric_limits<uintptr_t>::max() - advance) {
        return reloco::unexpected(address_space_error::invalid_address);
      }
      current_addr += advance;
      remaining = (advance > remaining) ? 0 : remaining - advance;
    }
    return memory_scan_result{false, 0};
  }
};

} // namespace microfmt
