// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

// std-interop-file: builds on number_parse_float.hpp, which wraps the hosted C library strto* functions.

/**
 * @file scan_float.hpp
 * @brief `float` / `double` / `long double` targets for `scan`; see `scan.hpp`.
 *
 * Pulled in automatically when both `scan.hpp` and `parsing/number_parse_float.hpp` are included (any order);
 * never by `scan.hpp` alone, because floating-point parsing needs the hosted `strto*` functions, which
 * freestanding and embedded builds may not have. Including this header directly also works. Plain decimal numbers only
 * (`float_options` defaults). Only with `RELOCO_ENABLE_FLOAT`.
 */

#include "parsing/number_parse_float.hpp"
#include "scan.hpp"

#ifdef RELOCO_ENABLE_FLOAT

namespace microfmt {

/** @brief Floating-point scanner. Takes no spec; reads the longest valid decimal prefix. */
template <typename T> struct scanner<T, std::enable_if_t<detail::is_parsable_float_v<T>>> {
  constexpr void parse(format_parse_context &) noexcept {}

  [[nodiscard]] detail::scan_outcome scan(microfmt::string_view in, T &out, const scan_context &) const noexcept {
    auto parsed_value = parse_prefix<T>(in, float_options{});
    if (!parsed_value) {
      return reloco::unexpected(
          scan_error{scan_errc::invalid_value, parsed_value.error().offset, 0, parsed_value.error().code});
    }
    out = parsed_value->value;
    return parsed_value->consumed;
  }
};

} // namespace microfmt

#endif // RELOCO_ENABLE_FLOAT
