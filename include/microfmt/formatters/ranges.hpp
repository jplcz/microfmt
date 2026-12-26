// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file ranges.hpp
 * @brief Joining formatting views over ranges.
 *
 * `join(range)` borrows the range, as Rust's `Itertools::join` borrows what it iterates: a contiguous range (a C
 * array, `std::array`, `std::vector`, a span) is viewed as a `span<const T>`, any other lvalue range is borrowed
 * whole and iterated with range-for. `join(first, last)` over an iterator pair is unsafe: nothing proves the pair is a
 * valid range that outlives the view (Rust's `slice::from_raw_parts`); prefer `join(span.subspan(...))`.
 */

#include "../detail/borrowed_range.hpp"
#include "../microfmt.hpp"
#include <iterator>
#include <type_traits>
#include <utility>

namespace microfmt {

namespace detail {

template <typename T, typename = void> struct is_range : std::false_type {};

template <typename T>
struct is_range<
    T, std::void_t<decltype(std::begin(std::declval<const T &>())), decltype(std::end(std::declval<const T &>()))>>
    : std::true_type {};

// A span is itself a borrow of its elements (Rust's &[T]): join takes it by value, temporaries included.
template <typename Range>
inline constexpr bool is_owning_range_v =
    is_range<Range>::value && !reloco::detail::is_span_v<std::remove_cv_t<std::remove_reference_t<Range>>>;

template <typename Range>
using range_element_t = std::remove_cv_t<std::remove_reference_t<decltype(*std::begin(std::declval<const Range &>()))>>;

// Contiguous ranges of their own element type share one view type, span<const T>, whatever container they come from.
template <typename Range>
inline constexpr bool is_contiguous_range_v =
    std::is_constructible_v<span<const range_element_t<Range>>, const Range &>;

/** What a join view iterates: a span for contiguous ranges, a borrow of the range otherwise. */
template <typename Range> [[nodiscard]] constexpr auto join_source(const Range &range RELOCO_LIFETIMEBOUND) noexcept {
  if constexpr (is_contiguous_range_v<Range>) {
    return span<const range_element_t<Range>>(range);
  } else {
    return range_ref<Range>(range);
  }
}

/** The same for an iterator pair; a pointer pair becomes a span. */
template <typename It, typename Sentinel>
RELOCO_UNSAFE("first..last is a valid range whose elements outlive the result")
[[nodiscard]] constexpr auto join_source(It first, Sentinel last) noexcept {
  if constexpr (std::is_pointer_v<It> && std::is_same_v<It, Sentinel>) {
    using Elem = std::remove_cv_t<std::remove_pointer_t<It>>;
    RELOCO_UNSAFE("the caller promises the range") {
      return span<const Elem>(first, static_cast<std::size_t>(last - first));
    }
  } else {
    RELOCO_UNSAFE("the caller promises the range") { return iterator_range<It, Sentinel>(first, last); }
  }
}

template <typename Source>
using source_element_t = std::remove_cv_t<std::remove_reference_t<decltype(*std::declval<const Source &>().begin())>>;

/** Formats every element of @p source with @p spec, separated by @p delimiter. */
template <typename Source>
void format_joined(const Source &source, microfmt::string_view spec, microfmt::string_view delimiter,
                   const sink &out) noexcept {
  element_formatter<source_element_t<Source>> element_fmt;
  format_parse_context elem_ctx(spec);
  element_fmt.parse(elem_ctx);
  bool is_first = true;
  for (const auto &element : source) {
    if (!is_first) {
      out.write(delimiter);
    }
    is_first = false;
    element_fmt.format(element, out);
  }
}

#if RELOCO_CXX20
// Fixed string helper for compile-time delimiter and element-spec NTTPs (a structural type: every member public).
template <size_t N> struct fixed_string {
  reloco::array<char, N + 1> buf{};
  size_t size{N};

  // Implicit on purpose: a string literal must convert to the class-type NTTP (`join_as<", ">(r)`).
  constexpr fixed_string(const char (&str)[N + 1]) noexcept {
    const span<const char> text(str);
    for (size_t i = 0; i < N; ++i) {
      buf[i] = text[i];
    }
    buf[N] = '\0';
  }

  [[nodiscard]] constexpr microfmt::string_view view() const & noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view(buf.as_span().first(N));
  }

  [[nodiscard]] constexpr microfmt::string_view view() const && = delete;
};

template <size_t N> fixed_string(const char (&)[N]) -> fixed_string<N - 1>;
#endif

} // namespace detail

// ============================================================================
// Join View Adapter
// ============================================================================

/**
 * @brief Elements of a borrowed range, separated by @p delimiter; the format spec applies to each element.
 * @tparam Source `span<const T>`, `detail::range_ref<Range>` or (made only by unsafe code) `detail::iterator_range`.
 */
template <typename Source> struct RELOCO_POINTER join_view {
  Source source;
  microfmt::string_view delimiter{", "};
};

#if RELOCO_CXX20
/** @brief A join whose delimiter and element spec are template arguments: no runtime state beyond the source. */
template <typename Source, detail::fixed_string Delim, detail::fixed_string ElemSpec>
struct RELOCO_POINTER join_as_view {
  Source source;
};
#endif

// ============================================================================
// Factory Functions
// ============================================================================

/** @brief Joins the elements of @p range (borrowed). */
template <typename Range, std::enable_if_t<detail::is_owning_range_v<Range>, int> = 0>
[[nodiscard]] constexpr auto join(const Range &range RELOCO_LIFETIMEBOUND,
                                  microfmt::string_view delimiter RELOCO_LIFETIMEBOUND = ", ") noexcept {
  using source = decltype(detail::join_source(range));
  return join_view<source>{detail::join_source(range), delimiter};
}

template <typename Range,
          std::enable_if_t<!std::is_lvalue_reference_v<Range> && detail::is_owning_range_v<Range>, int> = 0>
[[nodiscard]] constexpr auto join(Range &&, microfmt::string_view = ", ") noexcept = delete;

/** @brief Joins the elements @p items borrows (a temporary span such as `values.subspan(1, 2)` included). */
template <typename T>
[[nodiscard]] constexpr join_view<span<const T>>
join(span<T> items RELOCO_LIFETIMEBOUND, microfmt::string_view delimiter RELOCO_LIFETIMEBOUND = ", ") noexcept {
  return join_view<span<const T>>{span<const T>(items), delimiter};
}

/** @brief Joins `[first, last)`. Unsafe: prefer `join(range)` or `join(span.subspan(...))`. */
template <typename It, typename Sentinel,
          std::enable_if_t<!std::is_convertible_v<Sentinel, microfmt::string_view>, int> = 0>
RELOCO_UNSAFE("first..last is a valid range whose elements outlive the view")
[[nodiscard]] constexpr auto join(It first, Sentinel last,
                                  microfmt::string_view delimiter RELOCO_LIFETIMEBOUND = ", ") noexcept {
  using source = decltype(detail::join_source(first, last));
  RELOCO_UNSAFE("the caller promises the range") {
    return join_view<source>{detail::join_source(first, last), delimiter};
  }
}

#if RELOCO_CXX20
/** @brief Joins @p range (borrowed) with a compile-time delimiter and element spec: `join_as<":", "02X">(mac)`. */
template <detail::fixed_string Delim, detail::fixed_string ElemSpec = "", typename Range,
          std::enable_if_t<detail::is_owning_range_v<Range>, int> = 0>
[[nodiscard]] constexpr auto join_as(const Range &range RELOCO_LIFETIMEBOUND) noexcept {
  using source = decltype(detail::join_source(range));
  return join_as_view<source, Delim, ElemSpec>{detail::join_source(range)};
}

template <detail::fixed_string Delim, detail::fixed_string ElemSpec = "", typename Range,
          std::enable_if_t<!std::is_lvalue_reference_v<Range> && detail::is_owning_range_v<Range>, int> = 0>
[[nodiscard]] constexpr auto join_as(Range &&) noexcept = delete;

/** @brief `join_as` over the elements @p items borrows. */
template <detail::fixed_string Delim, detail::fixed_string ElemSpec = "", typename T>
[[nodiscard]] constexpr join_as_view<span<const T>, Delim, ElemSpec>
join_as(span<T> items RELOCO_LIFETIMEBOUND) noexcept {
  return join_as_view<span<const T>, Delim, ElemSpec>{span<const T>(items)};
}

/** @brief `join_as` over `[first, last)`. Unsafe, as `join(first, last)`. */
template <detail::fixed_string Delim, detail::fixed_string ElemSpec = "", typename It, typename Sentinel,
          std::enable_if_t<!std::is_convertible_v<Sentinel, microfmt::string_view>, int> = 0>
RELOCO_UNSAFE("first..last is a valid range whose elements outlive the view")
[[nodiscard]] constexpr auto join_as(It first, Sentinel last) noexcept {
  using source = decltype(detail::join_source(first, last));
  return join_as_view<source, Delim, ElemSpec>{detail::join_source(first, last)};
}
#endif

// ============================================================================
// Formatters
// ============================================================================

/** Receives the element spec from the format string: `{:02x}` formats each element as `{:02x}`. */
template <typename Source> struct formatter<join_view<Source>> {
  microfmt::string_view elem_spec{""};

  constexpr void parse(format_parse_context &ctx) noexcept { elem_spec = ctx.spec(); }

  void format(const join_view<Source> &jv, const sink &out) const noexcept {
    detail::format_joined(jv.source, elem_spec, jv.delimiter, out);
  }
};

#if RELOCO_CXX20
/** The compile-time element spec wins; without one, the format string's spec applies. */
template <typename Source, detail::fixed_string Delim, detail::fixed_string ElemSpec>
struct formatter<join_as_view<Source, Delim, ElemSpec>> {
  microfmt::string_view runtime_spec{""};

  constexpr void parse(format_parse_context &ctx) noexcept { runtime_spec = ctx.spec(); }

  void format(const join_as_view<Source, Delim, ElemSpec> &jv, const sink &out) const noexcept {
    constexpr microfmt::string_view ct_elem_spec = ElemSpec.view();
    const microfmt::string_view effective_spec = !ct_elem_spec.empty() ? ct_elem_spec : runtime_spec;
    detail::format_joined(jv.source, effective_spec, Delim.view(), out);
  }
};
#endif

} // namespace microfmt
