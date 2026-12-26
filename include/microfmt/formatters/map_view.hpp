// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file map_view.hpp
 *  @brief Format map-like ranges with zero-allocation key and value views.
 *
 *  Use @ref microfmt::map_view with standard map containers (borrowed), or
 *  custom key/value extractors for intrusive and flat containers. The
 *  iterator-pair overload is unsafe: nothing proves the pair is a valid range. Default
 *  formatting renders `{key: value}` entries. Use `b`, `c`, or `n` to select
 *  brackets, braces, or no outer delimiters; remaining format characters are
 *  forwarded to both keys and values.
 */

#include "../detail/borrowed_range.hpp"
#include "../microfmt.hpp"
#include <cstddef>
#include <string_view>
#include <type_traits>
#include <utility>

namespace microfmt {

/**
 * Non-owning map range and its key/value extraction configuration. @p Source is `detail::range_ref<Map>` (a
 * borrowed container), a `span`, or, made only by unsafe code, `detail::iterator_range<It, Sentinel>`.
 */
template <typename KeyExtractor, typename ValExtractor, typename Source> struct RELOCO_POINTER map_range_view {
  Source source;
  KeyExtractor key_fn;
  ValExtractor val_fn;
  microfmt::string_view open_delim{"{"};
  microfmt::string_view close_delim{"}"};
  microfmt::string_view sep{", "};
  microfmt::string_view kv_sep{": "};
};

namespace detail {

template <typename T> using remove_cvref_map_t = typename std::remove_cv<typename std::remove_reference<T>::type>::type;

template <typename T, typename = void> struct has_first_member : std::false_type {};

template <typename T>
struct has_first_member<T, std::void_t<decltype(std::declval<const T &>().first)>> : std::true_type {};

template <typename T, typename = void> struct has_second_member : std::false_type {};

template <typename T>
struct has_second_member<T, std::void_t<decltype(std::declval<const T &>().second)>> : std::true_type {};

template <typename T, typename = void> struct has_key_method : std::false_type {};

template <typename T>
struct has_key_method<T, std::void_t<decltype(std::declval<const T &>().key())>> : std::true_type {};

template <typename T, typename = void> struct has_value_method : std::false_type {};

template <typename T>
struct has_value_method<T, std::void_t<decltype(std::declval<const T &>().value())>> : std::true_type {};

template <typename T>
inline constexpr bool is_span_map_v = reloco::detail::is_span_v<std::remove_cv_t<std::remove_reference_t<T>>>;

template <typename T, typename = void> struct is_dereferenceable : std::false_type {};

template <typename T> struct is_dereferenceable<T, std::void_t<decltype(*std::declval<T &>())>> : std::true_type {};

} // namespace detail

/** Default key extractor for pair-like and key-bearing values. */
struct MICROFMT_API_CLASS default_key_fn {
  template <typename T> constexpr decltype(auto) operator()(const T &item RELOCO_LIFETIMEBOUND) const noexcept {
    if constexpr (detail::has_first_member<T>::value) {
      return (item.first);
    } else if constexpr (detail::has_key_method<T>::value) {
      return item.key();
    } else {
      return (item);
    }
  }
};

/** Default value extractor for pair-like and value-bearing values. */
struct MICROFMT_API_CLASS default_val_fn {
  template <typename T> constexpr decltype(auto) operator()(const T &item RELOCO_LIFETIMEBOUND) const noexcept {
    if constexpr (detail::has_second_member<T>::value) {
      return (item.second);
    } else if constexpr (detail::has_value_method<T>::value) {
      return item.value();
    } else {
      return (item);
    }
  }
};

/** Create a view using pair-like or key/value-member extraction. */
template <typename MapContainer>
[[nodiscard]] constexpr auto map_view(const MapContainer &m RELOCO_LIFETIMEBOUND) noexcept {
  return map_range_view<default_key_fn, default_val_fn, detail::range_ref<MapContainer>>{
      detail::range_ref<MapContainer>(m), default_key_fn{}, default_val_fn{}};
}

template <typename MapContainer,
          std::enable_if_t<!std::is_lvalue_reference_v<MapContainer> && !detail::is_span_map_v<MapContainer>, int> = 0>
[[nodiscard]] constexpr auto map_view(MapContainer &&) noexcept = delete;

/** Create a view over a span (`entries.subspan(1)`, say), which is held by value: it is already a view. */
template <typename T> [[nodiscard]] constexpr auto map_view(span<T> entries RELOCO_LIFETIMEBOUND) noexcept {
  return map_range_view<default_key_fn, default_val_fn, span<T>>{entries, default_key_fn{}, default_val_fn{}};
}

/** Create a view using custom extractors for each range element. */
template <typename MapContainer, typename KeyFn, typename ValFn>
[[nodiscard]] constexpr auto map_view(const MapContainer &m RELOCO_LIFETIMEBOUND, KeyFn &&kfn, ValFn &&vfn) noexcept {
  return map_range_view<std::decay_t<KeyFn>, std::decay_t<ValFn>, detail::range_ref<MapContainer>>{
      detail::range_ref<MapContainer>(m), std::forward<KeyFn>(kfn), std::forward<ValFn>(vfn)};
}

template <typename MapContainer, typename KeyFn, typename ValFn,
          std::enable_if_t<!std::is_lvalue_reference_v<MapContainer> && !detail::is_span_map_v<MapContainer>, int> = 0>
[[nodiscard]] constexpr auto map_view(MapContainer &&, KeyFn &&, ValFn &&) noexcept = delete;

/** Create a view over a span with custom extractors. */
template <typename T, typename KeyFn, typename ValFn>
[[nodiscard]] constexpr auto map_view(span<T> entries RELOCO_LIFETIMEBOUND, KeyFn &&kfn, ValFn &&vfn) noexcept {
  return map_range_view<std::decay_t<KeyFn>, std::decay_t<ValFn>, span<T>>{entries, std::forward<KeyFn>(kfn),
                                                                           std::forward<ValFn>(vfn)};
}

/** Create a view over an iterator/sentinel range with optional extractors. Unsafe: prefer `map_view(container)`. */
template <typename Iterator, typename Sentinel, typename KeyFn = default_key_fn, typename ValFn = default_val_fn,
          typename std::enable_if<detail::is_dereferenceable<Iterator>::value, int>::type = 0>
RELOCO_UNSAFE("first..last is a valid range whose elements outlive the view")
[[nodiscard]] constexpr auto map_view(Iterator first, Sentinel last, KeyFn &&kfn = KeyFn{},
                                      ValFn &&vfn = ValFn{}) noexcept {
  RELOCO_UNSAFE("the caller promises the range") {
    return map_range_view<std::decay_t<KeyFn>, std::decay_t<ValFn>, detail::iterator_range<Iterator, Sentinel>>{
        detail::iterator_range<Iterator, Sentinel>(first, last), std::forward<KeyFn>(kfn), std::forward<ValFn>(vfn)};
  }
}

/** Formatter for @ref map_range_view.
 *
 *  `b` writes square brackets, `c` writes braces, and `n` omits outer
 *  delimiters. Remaining format characters are applied to each key and value,
 *  for example `{:b04X}`.
 */
template <typename KeyExtractor, typename ValExtractor, typename Source>
struct formatter<map_range_view<KeyExtractor, ValExtractor, Source>> {
  char open_c{'{'};
  char close_c{'}'};
  microfmt::string_view forwarded_spec{""};

  constexpr void parse(format_parse_context &ctx) noexcept {
    auto spec = ctx.spec();
    if (spec.empty())
      return;

    size_t i = 0;
    if (spec[0] == 'b' || spec[0] == 'B') { // Bracketed: [k: v, ...]
      open_c = '[';
      close_c = ']';
      i = 1;
    } else if (spec[0] == 'n' || spec[0] == 'N') { // Naked: k: v, ...
      open_c = '\0';
      close_c = '\0';
      i = 1;
    } else if (spec[0] == 'c' || spec[0] == 'C') { // Curly: {k: v, ...}
      open_c = '{';
      close_c = '}';
      i = 1;
    }

    forwarded_spec = spec.substr(i);
  }

  void format(const map_range_view<KeyExtractor, ValExtractor, Source> &view, const sink &out) const noexcept {
    if (open_c != '\0') {
      out.put(open_c);
    }

    size_t idx = 0;

    for (const auto &item : view.source) {
      if (idx++ > 0) {
        out.write(view.sep);
      }

      const auto &k = view.key_fn(item);
      const auto &v = view.val_fn(item);

      using KeyType = detail::remove_cvref_map_t<decltype(k)>;
      using ValType = detail::remove_cvref_map_t<decltype(v)>;

      detail::element_formatter<KeyType> key_fmt;
      detail::element_formatter<ValType> val_fmt;

      format_parse_context kctx(forwarded_spec);
      key_fmt.parse(kctx);
      key_fmt.format(k, out);

      out.write(view.kv_sep);

      format_parse_context vctx(forwarded_spec);
      val_fmt.parse(vctx);
      val_fmt.format(v, out);
    }

    if (close_c != '\0') {
      out.put(close_c);
    }
  }
};

} // namespace microfmt
