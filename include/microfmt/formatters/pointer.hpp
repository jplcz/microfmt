// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file pointer.hpp
 *  @brief Format raw addresses and contiguous pointer ranges deterministically.
 *
 *  Use @ref microfmt::raw_ptr for an address view with native, 32-bit, or
 *  64-bit compatibility widths. Use @ref microfmt::raw_range to render the
 *  values in a raw contiguous pointer range. Pointer specs support `p`, `P`,
 *  `x`, `X`, `32`, `64`, zero-padded widths, and `z`; range specs support
 *  `b`, `c`, and `n` and forward the remainder to each element.
 */

#include "../microfmt.hpp"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <type_traits>

namespace microfmt {

/** Address-width policy used by @ref raw_ptr_view. */
enum class ptr_width_mode : uint8_t {
  native = 0, // 8 hex digits on 32-bit arch, 16 on 64-bit arch
  compat32,   // Always 8 hex digits (32-bit address space, e.g. ARM Cortex-M /
              // RISC-V 32)
  compat64    // Always 16 hex digits
};

/** Non-owning raw address representation for formatting. */
struct MICROFMT_API_CLASS raw_ptr_view {
  uintptr_t address{0};
  bool is_null{false};
  ptr_width_mode width_mode{ptr_width_mode::native};
};

/** Create a raw address view from a typed pointer. */
template <typename T>
/** Create a null raw address view. */
[[nodiscard]] constexpr raw_ptr_view raw_ptr(const T *ptr, ptr_width_mode mode = ptr_width_mode::native) noexcept {
  return raw_ptr_view{reinterpret_cast<uintptr_t>(ptr), ptr == nullptr, mode};
}

/** Create a raw address view from an integer address. An address of zero is
 *  formatted as null. */
[[nodiscard]] constexpr raw_ptr_view raw_ptr(std::nullptr_t, ptr_width_mode mode = ptr_width_mode::native) noexcept {
  return raw_ptr_view{0, true, mode};
}

[[nodiscard]] constexpr raw_ptr_view raw_ptr(uintptr_t addr, ptr_width_mode mode = ptr_width_mode::native) noexcept {
  return raw_ptr_view{addr, addr == 0, mode};
}

/** Create a raw address view with an 8-hex-digit, 32-bit compatible width. */
template <typename T> [[nodiscard]] constexpr raw_ptr_view raw_ptr32(const T *ptr) noexcept {
  return raw_ptr(ptr, ptr_width_mode::compat32);
}

/** Create a 32-bit-compatible null raw address view. */
[[nodiscard]] constexpr raw_ptr_view raw_ptr32(std::nullptr_t) noexcept {
  return raw_ptr(nullptr, ptr_width_mode::compat32);
}

/** Create a 32-bit-compatible raw address view from an integer address. */
[[nodiscard]] constexpr raw_ptr_view raw_ptr32(uintptr_t addr) noexcept {
  return raw_ptr(addr, ptr_width_mode::compat32);
}

/** Non-owning contiguous range of values, made from raw pointers by the unsafe `raw_range`. */
template <typename T> struct RELOCO_POINTER raw_range_view {
  span<const T> items{};
  microfmt::string_view separator{", "};
  char open_delim{'['};
  char close_delim{']'};

  /** Return the number of elements. */
  [[nodiscard]] constexpr size_t size() const noexcept { return items.size(); }
};

/** Create a value range from begin and one-past-end pointers (empty when either is null or the range is reversed).
 *  Unsafe: prefer `join(span)`. */
template <typename T>
RELOCO_UNSAFE("first..last lie in one array whose elements outlive the view")
[[nodiscard]] constexpr raw_range_view<T> raw_range(const T *first RELOCO_LIFETIMEBOUND,
                                                    const T *last RELOCO_LIFETIMEBOUND) noexcept {
  RELOCO_UNSAFE("first..last lie in one array whose elements outlive the view") {
    if (first == nullptr || last == nullptr || last < first) {
      return raw_range_view<T>{};
    }
    return raw_range_view<T>{span<const T>(first, static_cast<size_t>(last - first))};
  }
}

/** Create a value range from a pointer and element count (empty when @p first is null). Unsafe: prefer
 *  `join(span)`. */
template <typename T>
RELOCO_UNSAFE("first is null or points to count readable elements that outlive the view")
[[nodiscard]] constexpr raw_range_view<T> raw_range(const T *first RELOCO_LIFETIMEBOUND, size_t count) noexcept {
  RELOCO_UNSAFE("the caller passes count elements at first") {
    return raw_range_view<T>{first == nullptr ? span<const T>() : span<const T>(first, count)};
  }
}

/** Formatter for @ref raw_ptr_view.
 *
 *  `p` and `P` emit lower- or upper-case hexadecimal with `0x`/`0X` prefixes;
 *  `x` and `X` omit those prefixes. `32` and `64` select fixed compatibility
 *  widths, `0N` selects a minimum N-digit width, and `z` renders null as
 *  `0x0` instead of `(nil)`.
 */
template <> struct formatter<raw_ptr_view> {
  static constexpr size_t native_hex_width = sizeof(uintptr_t) * 2;

  bool uppercase_hex{false};
  bool show_prefix{true};
  ptr_width_mode mode{ptr_width_mode::native};
  size_t custom_width{0};
  microfmt::string_view null_representation{"(nil)"};

  MICROFMT_API_CONSTEXPR void parse(format_parse_context &ctx) noexcept;

  MICROFMT_API void format(const raw_ptr_view &ptr, const sink &out) const noexcept;
};

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "pointer.ipp"
#endif

/** Formatter for @ref raw_range_view.
 *
 *  `b` writes square brackets, `c` writes braces, and `n` omits outer
 *  delimiters. The remaining specifier is forwarded to every range element.
 */
template <typename T> struct formatter<raw_range_view<T>> {
  char open_c{'['};
  char close_c{']'};
  microfmt::string_view forwarded_spec{""};

  constexpr void parse(format_parse_context &ctx) noexcept {
    auto spec = ctx.spec();
    if (spec.empty())
      return;

    size_t i = 0;
    if (spec[0] == 'b' || spec[0] == 'B') {
      open_c = '[';
      close_c = ']';
      i = 1;
    } else if (spec[0] == 'c' || spec[0] == 'C') {
      open_c = '{';
      close_c = '}';
      i = 1;
    } else if (spec[0] == 'n' || spec[0] == 'N') {
      open_c = '\0';
      close_c = '\0';
      i = 1;
    }

    forwarded_spec = spec.substr(i);
  }

  void format(const raw_range_view<T> &range, const sink &out) const noexcept {
    if (open_c != '\0') {
      out.put(open_c);
    }

    formatter<T> elem_fmt;
    format_parse_context elem_ctx(forwarded_spec);
    elem_fmt.parse(elem_ctx);

    bool first = true;
    for (const T &item : range.items) {
      if (!first) {
        out.write(range.separator);
      }
      first = false;
      elem_fmt.format(item, out);
    }

    if (close_c != '\0') {
      out.put(close_c);
    }
  }
};

} // namespace microfmt
