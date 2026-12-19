// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file borrowed_range.hpp
 * @brief What formatting views (`join`, `map_view`) iterate: a borrow of a range, or an iterator pair the caller
 * vouches for. Both are iterated with range-for.
 */

#include "../microfmt.hpp"
#include <iterator>

namespace microfmt::detail {

/** @brief A borrowed range (a list, a map): iterated with range-for, as Rust iterates `&collection`. */
template <typename Range> class RELOCO_POINTER range_ref {
public:
  explicit constexpr range_ref(const Range &range RELOCO_LIFETIMEBOUND) noexcept : range_(range) {}

  [[nodiscard]] constexpr auto begin() const noexcept {
    using std::begin;
    return begin(range_);
  }
  [[nodiscard]] constexpr auto end() const noexcept {
    using std::end;
    return end(range_);
  }

private:
  const Range &range_;
};

/** @brief An iterator pair the caller vouches for (unsafe to make): `[first, last)` is valid while it is used. */
template <typename It, typename Sentinel> class RELOCO_POINTER iterator_range {
public:
  RELOCO_UNSAFE("first..last is a valid range whose elements outlive this object")
  constexpr iterator_range(It first, Sentinel last) noexcept : first_(first), last_(last) {}

  [[nodiscard]] constexpr It begin() const noexcept { return first_; }
  [[nodiscard]] constexpr Sentinel end() const noexcept { return last_; }

private:
  It first_;
  Sentinel last_;
};

} // namespace microfmt::detail
