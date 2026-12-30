#pragma once
#include <microfmt/formatters/floating.hpp>
#include <microfmt/formatters/tuple.hpp>
#include <microfmt/formatters/variant.hpp>
#include <microfmt/microfmt.hpp>
#include <reloco/binary_heap.hpp>
#include <reloco/boxed_slice.hpp>
#include <reloco/bytes.hpp>
#include <reloco/call_location.hpp>
#include <reloco/cell.hpp>
#include <reloco/checked.hpp>
#include <reloco/circular_list.hpp>
#include <reloco/collection_view.hpp>
#include <reloco/control_flow.hpp>
#include <reloco/cow.hpp>
#include <reloco/digraph.hpp>
#include <reloco/duration.hpp>
#include <reloco/error.hpp>
#include <reloco/error_context.hpp>
#include <reloco/external_vector.hpp>
#include <reloco/fixed_int.hpp>
#include <reloco/fixed_point.hpp>
#include <reloco/flag_set.hpp>
#include <reloco/flat_hash_map.hpp>
#include <reloco/flat_hash_set.hpp>
#include <reloco/flat_map.hpp>
#include <reloco/flat_set.hpp>
#include <reloco/inline_flat_map.hpp>
#include <reloco/inline_flat_set.hpp>
#include <reloco/inline_string.hpp>
#include <reloco/inline_vec_deque.hpp>
#include <reloco/inline_vector.hpp>
#include <reloco/instant.hpp>
#include <reloco/intrusive_c_list.hpp>
#include <reloco/lazy_cell.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/list.hpp>
#include <reloco/lru_cache.hpp>
#include <reloco/map.hpp>
#include <reloco/masked_pointer.hpp>
#include <reloco/non_zero.hpp>
#include <reloco/obfuscated_string.hpp>
#include <reloco/once_cell.hpp>
#include <reloco/ordering.hpp>
#include <reloco/outline_vec_deque.hpp>
#include <reloco/outline_vector.hpp>
#include <reloco/packed_bits.hpp>
#include <reloco/rc.hpp>
#include <reloco/ring_buffer.hpp>
#include <reloco/saturating.hpp>
#include <reloco/set.hpp>
#include <reloco/shared_ptr.hpp>
#include <reloco/slist.hpp>
#include <reloco/sso_flat_map.hpp>
#include <reloco/sso_flat_set.hpp>
#include <reloco/sso_string.hpp>
#include <reloco/sso_vec_deque.hpp>
#include <reloco/sso_vector.hpp>
#include <reloco/stailq.hpp>
#include <reloco/string.hpp>
#include <reloco/tailq.hpp>
#include <reloco/tree_map.hpp>
#include <reloco/tree_set.hpp>
#include <reloco/tuple.hpp>
#include <reloco/type_id.hpp>
#include <reloco/unique_polymorphic_ptr.hpp>
#include <reloco/unique_ptr.hpp>
#include <reloco/variant.hpp>
#include <reloco/vec_deque.hpp>
#include <reloco/vector.hpp>
#include <reloco/wrapping.hpp>

namespace microfmt {

namespace detail {

template <typename Bytes> void write_reloco_hex(const sink &out, const Bytes &bytes) noexcept {
  const auto digit = [](unsigned nibble) noexcept {
    return static_cast<char>(nibble < 10U ? '0' + nibble : 'a' + (nibble - 10U));
  };
  for (const std::byte b : bytes) {
    const auto value = static_cast<unsigned>(b);
    out.put(digit(value >> 4U));
    out.put(digit(value & 0xFU));
  }
}

template <typename Formatter, typename Range>
void format_reloco_sequence(const Formatter &elem_formatter, const Range &range, const sink &out) noexcept {
  out.put('[');
  bool is_first = true;
  for (const auto &elem : range) {
    if (!is_first) {
      out.write(", ");
    }
    is_first = false;
    elem_formatter.format(elem, out);
  }
  out.put(']');
}

template <typename KeyFormatter, typename ValueFormatter, typename Range>
void format_reloco_map(const KeyFormatter &key_formatter, const ValueFormatter &value_formatter, const Range &range,
                       const sink &out) noexcept {
  out.put('{');
  bool is_first = true;
  for (const auto &entry : range) {
    if (!is_first) {
      out.write(", ");
    }
    is_first = false;
    key_formatter.format(entry.first, out);
    out.write(": ");
    value_formatter.format(entry.second, out);
  }
  out.put('}');
}

} // namespace detail

/**
 * @brief Core formatter for type-erased collection views.
 *
 * Instantiated exactly once per element type `T`. Because it formats
 * through `collection_view`'s vtable, it natively handles bounds-checking
 * and data access for *any* underlying container without template bloat,
 * reusing the same instruction cache for vector<T>, span<T>, array<T, N>.
 */
template <typename T> struct formatter<reloco::collection_view<T>> {
  using value_type = std::remove_cv_t<T>;

  // Holds the parsed state (e.g., width, hex flags) for the underlying elements
  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    // Delegate parsing of the format specifier to the element formatter.
    // e.g., "{:04x}" parsed here will configure `underlying_formatter` to pad hex.
    underlying_formatter.parse(ctx);
  }

  void format(const reloco::collection_view<T> &view, const sink &out) const noexcept {
    out.put('[');

    bool is_first = true;

    // Type-erased visit across the container's elements
    view.for_each([this, &is_first, &out](const T &elem) noexcept {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;

      // Delegate formatting to the pre-configured element formatter
      underlying_formatter.format(elem, out);
    });

    out.put(']');
  }
};

/**
 * @brief Explicit adapter to format any reloco-adapted container.
 *
 * @example
 *   reloco::vector<int> my_vec = ...;
 *   microfmt::format("{}", microfmt::as_collection_view(my_vec));
 */
template <typename Container,
          std::enable_if_t<reloco::detail::has_collection_view_traits<std::remove_const_t<Container>>::value, int> = 0>
constexpr auto as_collection_view(Container &c RELOCO_LIFETIMEBOUND) noexcept {
  using traits = reloco::collection_view_traits<std::remove_const_t<Container>>;
  using element_type = typename traits::element_type;

  // Force a const view for formatting so it can safely bind to both const and non-const containers
  return reloco::collection_view<const element_type>(c);
}

/**
 * @brief Formatter for sequence container references (e.g. vector adapter).
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`
 * Format specifiers (e.g. `{:04X}`) cascade down to the elements.
 */
template <typename T> struct formatter<reloco::detail::mutable_sequence_container_ref<T>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::detail::mutable_sequence_container_ref<T> &cref, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;

    cref.for_each([this, &is_first, &out](T &elem) noexcept {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    });

    out.put(']');
  }
};

/**
 * @brief Formatter for associative container references (e.g. flat_set, map adapters).
 *
 * Formats as a JSON-like object: `{key1: val1, key2: val2, ...}`
 * Format specifiers cascade down to the **values**, not the keys, which matches
 * standard telemetry/structured logging expectations.
 */
template <typename T, typename Key> struct formatter<reloco::detail::mutable_associative_container_ref<T, Key>> {
  using value_type = std::remove_cv_t<T>;
  using key_type = std::remove_cv_t<Key>;

  detail::element_formatter<key_type> key_formatter;
  detail::element_formatter<value_type> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    // Apply parsed specs (like hex formatting) to the values
    value_formatter.parse(ctx);
  }

  void format(const reloco::detail::mutable_associative_container_ref<T, Key> &cref, const sink &out) const noexcept {
    out.put('{');
    bool is_first = true;

    cref.for_each([this, &is_first, &out](const Key &key, T &value) noexcept {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;

      key_formatter.format(key, out);
      out.write(": ");
      value_formatter.format(value, out);
    });

    out.put('}');
  }
};

// ============================================================================
// Direct Formatters for Concrete reloco Containers
// ============================================================================
//
// The `collection_view`/`container_ref` formatters above are a type-erased
// *fallback* -- they let one formatter instantiation serve any adapted
// container, at the cost of an explicit `as_collection_view(...)` call at
// each use site. The formatters below are the "normal" path: they let
// `microfmt::format("{}", my_vec)` work directly on `reloco::vector<T>` and
// friends, with no wrapper call needed.

/**
 * @brief Formatter for `reloco::vector<T>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`. Format specifiers cascade
 * down to each element.
 */
template <typename T> struct formatter<reloco::vector<T>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::vector<T> &vec, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : vec) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::flat_set<T, Compare>`.
 *
 * Formats as a JSON-like array of its (sorted, unique) elements:
 * `[val1, val2, ...]`. Format specifiers cascade down to each element.
 */
template <typename T, typename Compare> struct formatter<reloco::flat_set<T, Compare>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::flat_set<T, Compare> &set, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : set) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::basic_string<CharT, TraitsT>`.
 *
 * Writes the string's characters directly, the same way
 * `microfmt::string_view` (a `reloco::basic_string_view` alias) is formatted.
 */
template <typename CharT, typename TraitsT> struct formatter<reloco::basic_string<CharT, TraitsT>> {
  formatter<reloco::basic_string_view<CharT, TraitsT>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::basic_string<CharT, TraitsT> &str, const sink &out) const noexcept {
    underlying_formatter.format(str.view(), out);
  }
};

/**
 * @brief Formatter for `reloco::basic_inline_string<Capacity, CharT, TraitsT>`.
 *
 * Writes the string's characters directly, the same way
 * `microfmt::string_view` (a `reloco::basic_string_view` alias) is formatted.
 */
template <std::size_t Capacity, typename CharT, typename TraitsT>
struct formatter<reloco::basic_inline_string<Capacity, CharT, TraitsT>> {
  formatter<reloco::basic_string_view<CharT, TraitsT>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::basic_inline_string<Capacity, CharT, TraitsT> &str, const sink &out) const noexcept {
    underlying_formatter.format(str.view(), out);
  }
};

/**
 * @brief Formatter for `reloco::basic_sso_string<CharT, TraitsT>`.
 *
 * Writes the string's characters directly, the same way
 * `microfmt::string_view` (a `reloco::basic_string_view` alias) is formatted.
 */
template <typename CharT, typename TraitsT> struct formatter<reloco::basic_sso_string<CharT, TraitsT>> {
  formatter<reloco::basic_string_view<CharT, TraitsT>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::basic_sso_string<CharT, TraitsT> &str, const sink &out) const noexcept {
    underlying_formatter.format(str.view(), out);
  }
};

/**
 * @brief Formatter for `reloco::obfuscated_decrypted_view<N>` -- the type
 * returned by `obfuscated_string<N>::decrypt()`/`RELOCO_OBFUSCATED_STR`.
 *
 * `decrypted_view` already holds its plaintext in a materialized,
 * RAII-wiped buffer (that is its whole purpose), so there is no "no
 * storage" concern here: delegates to the non-template
 * `formatter<microfmt::string_view>`, so the only code instantiated per
 * distinct `N` is this one-line `view()`-and-forward call; the actual
 * width/fill/`{:?}` formatting logic (including debug-quoting) is
 * compiled exactly once and shared across every obfuscated-string length.
 */
template <std::size_t N> struct formatter<reloco::obfuscated_decrypted_view<N>> {
  formatter<microfmt::string_view> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::obfuscated_decrypted_view<N> &val, const sink &out) const noexcept {
    underlying_formatter.format(val.view(), out);
  }
};

/**
 * @brief Formatter for `reloco::obfuscated_string_ref` -- the type-erased
 * handle (see `RELOCO_DECLARE_OBFUSCATED_STR`/`RELOCO_DEFINE_OBFUSCATED_STR`
 * in `obfuscated_string.hpp`).
 *
 * Decodes and writes one byte at a time directly to `out` via
 * `for_each_byte()`: the plaintext is never materialized as a contiguous
 * buffer anywhere, not even transiently -- a stronger guarantee than
 * `formatter<reloco::obfuscated_decrypted_view<N>>` above. This is also
 * the single, non-template formatter `formatter<reloco::obfuscated_string<N>>`
 * below delegates to for every `N`, so no formatting logic is duplicated
 * per obfuscated-string length.
 *
 * Because there is no materialized `string_view` to inspect, this
 * formatter does not support `formatter<microfmt::string_view>`'s `{:?}`
 * debug-quoting flag -- `{}`/`{:?}` both write the raw decoded bytes,
 * exactly like `microfmt`'s own numeric formatters, whose `Debug` and
 * `Display` forms coincide. Reach for `obfuscated_string<N>::decrypt()`
 * directly if quoting is needed.
 */
template <> struct formatter<reloco::obfuscated_string_ref> {
  constexpr void parse(format_parse_context &) const noexcept {}

  void format(reloco::obfuscated_string_ref val, const sink &out) const noexcept {
    val.for_each_byte([&out](char ch) noexcept { out.put(ch); });
  }
};

/**
 * @brief Formatter for `reloco::obfuscated_string<N>` itself.
 *
 * Type-erases to `reloco::obfuscated_string_ref` and delegates to
 * `formatter<reloco::obfuscated_string_ref>` above, so decoding happens
 * byte-by-byte straight to the sink, without ever materializing the full
 * plaintext in a stack buffer -- and this specialization itself adds no
 * further per-`N` formatting logic, only the one-line `as_ref()` forward.
 */
template <std::size_t N> struct formatter<reloco::obfuscated_string<N>> {
  formatter<reloco::obfuscated_string_ref> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::obfuscated_string<N> &val, const sink &out) const noexcept {
    underlying_formatter.format(val.as_ref(), out);
  }
};

/**
 * @brief Formatter for `reloco::inline_vector<T, Capacity>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`. Format specifiers cascade
 * down to each element.
 */
template <typename T, std::size_t Capacity> struct formatter<reloco::inline_vector<T, Capacity>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::inline_vector<T, Capacity> &vec, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : vec) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::inline_flat_set<T, Capacity, Compare>`.
 *
 * Formats as a JSON-like array of its (sorted, unique) elements:
 * `[val1, val2, ...]`. Format specifiers cascade down to each element.
 */
template <typename T, std::size_t Capacity, typename Compare>
struct formatter<reloco::inline_flat_set<T, Capacity, Compare>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::inline_flat_set<T, Capacity, Compare> &set, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : set) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::flat_map<Key, Mapped, Compare>`.
 *
 * Formats as a JSON-like object: `{key1: val1, key2: val2, ...}`. Format
 * specifiers cascade down to both the keys and the values.
 */
template <typename Key, typename Mapped, typename Compare> struct formatter<reloco::flat_map<Key, Mapped, Compare>> {
  detail::element_formatter<std::remove_cv_t<Key>> key_formatter;
  detail::element_formatter<std::remove_cv_t<Mapped>> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    key_formatter.parse(ctx);
    value_formatter.parse(ctx);
  }

  void format(const reloco::flat_map<Key, Mapped, Compare> &map, const sink &out) const noexcept {
    out.put('{');
    bool is_first = true;
    for (const auto &entry : map) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;

      key_formatter.format(entry.first, out);
      out.write(": ");
      value_formatter.format(entry.second, out);
    }
    out.put('}');
  }
};

/**
 * @brief Formatter for `reloco::inline_flat_map<Key, Mapped, Capacity,
 * Compare>`.
 *
 * Formats as a JSON-like object: `{key1: val1, key2: val2, ...}`. Format
 * specifiers cascade down to both the keys and the values.
 */
template <typename Key, typename Mapped, std::size_t Capacity, typename Compare>
struct formatter<reloco::inline_flat_map<Key, Mapped, Capacity, Compare>> {
  detail::element_formatter<std::remove_cv_t<Key>> key_formatter;
  detail::element_formatter<std::remove_cv_t<Mapped>> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    key_formatter.parse(ctx);
    value_formatter.parse(ctx);
  }

  void format(const reloco::inline_flat_map<Key, Mapped, Capacity, Compare> &map, const sink &out) const noexcept {
    out.put('{');
    bool is_first = true;
    for (const auto &entry : map) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;

      key_formatter.format(entry.first, out);
      out.write(": ");
      value_formatter.format(entry.second, out);
    }
    out.put('}');
  }
};

/**
 * @brief Formatter for `reloco::boxed_slice<T>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`. Format specifiers
 * cascade down to each element.
 */
template <typename T> struct formatter<reloco::boxed_slice<T>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::boxed_slice<T> &slice, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : slice) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::binary_heap<T, Compare>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`, in the heap's
 * unspecified internal order (not sorted priority order -- matching
 * `begin()`/`end()`'s own documented behavior). Format specifiers cascade
 * down to each element.
 */
template <typename T, typename Compare> struct formatter<reloco::binary_heap<T, Compare>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::binary_heap<T, Compare> &heap, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : heap) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::sso_vector<T, InlineCapacity>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`. Format specifiers
 * cascade down to each element.
 */
template <typename T, std::size_t InlineCapacity> struct formatter<reloco::sso_vector<T, InlineCapacity>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::sso_vector<T, InlineCapacity> &vec, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : vec) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::sso_flat_set<T, InlineCapacity, Compare>`.
 *
 * Formats as a JSON-like array of its (sorted, unique) elements:
 * `[val1, val2, ...]`. Format specifiers cascade down to each element.
 */
template <typename T, std::size_t InlineCapacity, typename Compare>
struct formatter<reloco::sso_flat_set<T, InlineCapacity, Compare>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::sso_flat_set<T, InlineCapacity, Compare> &set, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : set) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::sso_flat_map<Key, Mapped, InlineCapacity,
 * Compare>`.
 *
 * Formats as a JSON-like object: `{key1: val1, key2: val2, ...}`. Format
 * specifiers cascade down to both the keys and the values.
 */
template <typename Key, typename Mapped, std::size_t InlineCapacity, typename Compare>
struct formatter<reloco::sso_flat_map<Key, Mapped, InlineCapacity, Compare>> {
  detail::element_formatter<std::remove_cv_t<Key>> key_formatter;
  detail::element_formatter<std::remove_cv_t<Mapped>> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    key_formatter.parse(ctx);
    value_formatter.parse(ctx);
  }

  void format(const reloco::sso_flat_map<Key, Mapped, InlineCapacity, Compare> &map, const sink &out) const noexcept {
    out.put('{');
    bool is_first = true;
    for (const auto &entry : map) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;

      key_formatter.format(entry.first, out);
      out.write(": ");
      value_formatter.format(entry.second, out);
    }
    out.put('}');
  }
};

/**
 * @brief Formatter for `reloco::outline_vector<T>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`. Format specifiers
 * cascade down to each element.
 */
template <typename T> struct formatter<reloco::outline_vector<T>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::outline_vector<T> &vec, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : vec) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::vec_deque<T>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`, front to back. Format
 * specifiers cascade down to each element. Iterates by index
 * (`operator[]`/`size()`) rather than `begin()`/`end()`: the deque's
 * physically-wrapping ring-buffer storage means it has no contiguous
 * iterator to offer (see `collection_view_traits<vec_deque<T>>::has_data`).
 */
template <typename T> struct formatter<reloco::vec_deque<T>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::vec_deque<T> &deque, const sink &out) const noexcept {
    out.put('[');
    const std::size_t n = deque.size();
    for (std::size_t i = 0; i < n; ++i) {
      if (i != 0) {
        out.write(", ");
      }
      underlying_formatter.format(deque[i], out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::sso_vec_deque<T, InlineCapacity>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`, front to back. Format
 * specifiers cascade down to each element. Iterates by index, same
 * rationale as the `vec_deque<T>` formatter above.
 */
template <typename T, std::size_t InlineCapacity> struct formatter<reloco::sso_vec_deque<T, InlineCapacity>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::sso_vec_deque<T, InlineCapacity> &deque, const sink &out) const noexcept {
    out.put('[');
    const std::size_t n = deque.size();
    for (std::size_t i = 0; i < n; ++i) {
      if (i != 0) {
        out.write(", ");
      }
      underlying_formatter.format(deque[i], out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::inline_vec_deque<T, Capacity>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`, front to back. Format
 * specifiers cascade down to each element. Iterates by index, same
 * rationale as the `vec_deque<T>` formatter above.
 */
template <typename T, std::size_t Capacity> struct formatter<reloco::inline_vec_deque<T, Capacity>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::inline_vec_deque<T, Capacity> &deque, const sink &out) const noexcept {
    out.put('[');
    const std::size_t n = deque.size();
    for (std::size_t i = 0; i < n; ++i) {
      if (i != 0) {
        out.write(", ");
      }
      underlying_formatter.format(deque[i], out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::outline_vec_deque<T>`.
 *
 * Formats as a JSON-like array: `[val1, val2, ...]`, front to back. Format
 * specifiers cascade down to each element. Iterates by index, same
 * rationale as the `vec_deque<T>` formatter above.
 */
template <typename T> struct formatter<reloco::outline_vec_deque<T>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::outline_vec_deque<T> &deque, const sink &out) const noexcept {
    out.put('[');
    const std::size_t n = deque.size();
    for (std::size_t i = 0; i < n; ++i) {
      if (i != 0) {
        out.write(", ");
      }
      underlying_formatter.format(deque[i], out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::flat_hash_set<T, Hash, KeyEqual>`.
 *
 * Formats as a JSON-like array of its (unique) elements: `[val1, val2,
 * ...]`, in the hash table's unspecified internal bucket order (not
 * insertion or sorted order -- matching `begin()`/`end()`'s own documented
 * behavior, the same caveat `binary_heap`'s formatter documents). Format
 * specifiers cascade down to each element.
 */
template <typename T, typename Hash, typename KeyEqual> struct formatter<reloco::flat_hash_set<T, Hash, KeyEqual>> {
  using value_type = std::remove_cv_t<T>;

  detail::element_formatter<value_type> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::flat_hash_set<T, Hash, KeyEqual> &set, const sink &out) const noexcept {
    out.put('[');
    bool is_first = true;
    for (const auto &elem : set) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;
      underlying_formatter.format(elem, out);
    }
    out.put(']');
  }
};

/**
 * @brief Formatter for `reloco::flat_hash_map<Key, Mapped, Hash, KeyEqual>`.
 *
 * Formats as a JSON-like object: `{key1: val1, key2: val2, ...}`, in the
 * hash table's unspecified internal bucket order (see the `flat_hash_set`
 * formatter's own doc comment). Format specifiers cascade down to both the
 * keys and the values.
 */
template <typename Key, typename Mapped, typename Hash, typename KeyEqual>
struct formatter<reloco::flat_hash_map<Key, Mapped, Hash, KeyEqual>> {
  detail::element_formatter<std::remove_cv_t<Key>> key_formatter;
  detail::element_formatter<std::remove_cv_t<Mapped>> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    key_formatter.parse(ctx);
    value_formatter.parse(ctx);
  }

  void format(const reloco::flat_hash_map<Key, Mapped, Hash, KeyEqual> &map, const sink &out) const noexcept {
    out.put('{');
    bool is_first = true;
    for (const auto &entry : map) {
      if (!is_first) {
        out.write(", ");
      }
      is_first = false;

      key_formatter.format(entry.first, out);
      out.write(": ");
      value_formatter.format(entry.second, out);
    }
    out.put('}');
  }
};

// ============================================================================
// Direct Formatters for reloco Pointer/Borrow Wrappers
// ============================================================================
//
// These format transparently: the pointee's value, not the wrapper's address
// (unlike the GDB pretty printers, which show addresses -- see
// docs/gdb-pretty-printers.md -- since debugging memory layout and logging a
// value are different goals). Each requires `formatter<T>` for the pointee
// type `T`.

/**
 * @brief Formatter for `microfmt::value_ptr<T>` (a `reloco::value_ptr<T>`
 * alias).
 *
 * Prints the address, as a raw pointer does (`0x...`, `0x0` when null; the
 * same width spec): nothing proves the pointee is alive, so reading it is
 * unsafe, as with Rust's `*const T`, whose formatting shows only the address.
 */
template <typename T> struct formatter<value_ptr<T>> : detail::raw_ptr_format {
  void format(const value_ptr<T> &ptr, const sink &out) const noexcept { do_format(ptr.get(), out); }
};

/**
 * @brief Formatter for `microfmt::value_ref<T>` (a `reloco::value_ref<T>`
 * alias): its address, as for `value_ptr<T>`.
 */
template <typename T> struct formatter<value_ref<T>> : detail::raw_ptr_format {
  void format(const value_ref<T> &ref, const sink &out) const noexcept { do_format(ref.get(), out); }
};

/**
 * @brief Formatter for `reloco::unique_ptr<T>`.
 *
 * Formats the pointee's value directly, or the literal text `(null)` when
 * empty.
 */
template <typename T> struct formatter<reloco::unique_ptr<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::unique_ptr<T> &ptr, const sink &out) const noexcept {
    if (!ptr) {
      out.write("(null)");
      return;
    }
    underlying_formatter.format(*ptr, out);
  }
};

/**
 * @brief Formatter for `reloco::shared_ptr<T>`.
 *
 * Formats the pointee's value directly, or the literal text `(null)` when
 * empty.
 */
template <typename T> struct formatter<reloco::shared_ptr<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::shared_ptr<T> &ptr, const sink &out) const noexcept {
    if (!ptr) {
      out.write("(null)");
      return;
    }
    underlying_formatter.format(*ptr, out);
  }
};

/**
 * @brief Formatter for `reloco::weak_ptr<T>`.
 *
 * Attempts to `lock()` the referenced object: formats its value directly if
 * still alive, or the literal text `(expired)` once the last owning
 * `shared_ptr` has released it.
 */
template <typename T> struct formatter<reloco::weak_ptr<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::weak_ptr<T> &weak, const sink &out) const noexcept {
    auto locked = weak.lock();
    if (!locked.has_value()) {
      out.write("(expired)");
      return;
    }
    underlying_formatter.format(*locked.value(), out);
  }
};

/**
 * @brief Formatter for `reloco::rc<T>`.
 *
 * Structurally identical to `shared_ptr<T>`'s formatter: formats the
 * pointee's value directly, or the literal text `(null)` when empty.
 */
template <typename T> struct formatter<reloco::rc<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::rc<T> &ptr, const sink &out) const noexcept {
    if (!ptr) {
      out.write("(null)");
      return;
    }
    underlying_formatter.format(*ptr, out);
  }
};

/**
 * @brief Formatter for `reloco::weak_rc<T>`.
 *
 * Attempts to `lock()` the referenced object: formats its value directly if
 * still alive, or the literal text `(expired)` once the last owning `rc`
 * has released it.
 */
template <typename T> struct formatter<reloco::weak_rc<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::weak_rc<T> &weak, const sink &out) const noexcept {
    auto locked = weak.lock();
    if (!locked.has_value()) {
      out.write("(expired)");
      return;
    }
    underlying_formatter.format(*locked.value(), out);
  }
};

/**
 * @brief Formatter for `reloco::cow<T>`.
 *
 * Formats the current value directly (borrowed or owned, transparently --
 * see `cow<T>::get()`); no wrapper-specific decoration, since a `cow<T>`
 * always holds a valid `T` once constructed.
 */
template <typename T> struct formatter<reloco::cow<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::cow<T> &value, const sink &out) const noexcept {
    underlying_formatter.format(value.get(), out);
  }
};

// ============================================================================
// Direct Formatters for reloco Numeric Newtypes
// ============================================================================
//
// `non_zero<T>`/`saturating<T>`/`wrapping<T>`/`checked<T>` all implicitly
// convert to their wrapped `T`, but formatter lookup is keyed on the exact
// argument type, so each still needs its own (trivial) specialization
// forwarding to `formatter<T>`.

/**
 * @brief Formatter for `reloco::non_zero<T>`. Formats the wrapped value.
 */
template <typename T> struct formatter<reloco::non_zero<T>> {
  detail::element_formatter<T> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::non_zero<T> &value, const sink &out) const noexcept {
    underlying_formatter.format(value.get(), out);
  }
};

/**
 * @brief Formatter for `reloco::saturating<T>`. Formats the wrapped value.
 */
template <typename T> struct formatter<reloco::saturating<T>> {
  detail::element_formatter<T> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::saturating<T> &value, const sink &out) const noexcept {
    underlying_formatter.format(value.get(), out);
  }
};

/**
 * @brief Formatter for `reloco::wrapping<T>`. Formats the wrapped value.
 */
template <typename T> struct formatter<reloco::wrapping<T>> {
  detail::element_formatter<T> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::wrapping<T> &value, const sink &out) const noexcept {
    underlying_formatter.format(value.get(), out);
  }
};

/**
 * @brief Formatter for `reloco::checked<T>`. Formats the wrapped value.
 *
 * Distinct from `microfmt::checked_value<T>` (a `reloco::checked_value<T>`
 * alias, formatted in `formatters/monad.hpp`): `checked<T>` wraps a plain
 * integral `T` with fallible `try_add`/`try_sub`/... arithmetic, whereas
 * `checked_value<T>` propagates a sticky first-error state through
 * unchecked-looking operator overloads.
 */
template <typename T> struct formatter<reloco::checked<T>> {
  detail::element_formatter<T> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::checked<T> &value, const sink &out) const noexcept {
    underlying_formatter.format(value.get(), out);
  }
};

// ============================================================================
// Direct Formatters for reloco Time Types (duration.hpp / instant.hpp)
// ============================================================================

/**
 * @brief Formatter for `reloco::duration`.
 *
 * Renders `sec.frac` with a trailing `s` unit, mirroring
 * `formatters/posix_time.hpp`'s `timespec`/`timeval` formatters (which
 * `reloco::duration` shares its `(seconds, subsec_nanoseconds)`
 * representation with). Accepts the same `m`/`3`, `u`/`6`, `n`/`9`
 * fractional-precision suffixes and the `r`/`R` flag to suppress the
 * trailing `s` unit.
 */
template <> struct formatter<reloco::duration> {
  /** @brief Fractional-digit precision (default 9 = nanoseconds). */
  uint8_t precision{9};
  /** @brief Set to `false` (via `r`/`R`) for raw seconds without `s` suffix. */
  bool show_unit{true};

  constexpr void parse(format_parse_context &ctx) noexcept {
    for (char c : ctx.spec()) {
      if (c == 'm' || c == '3')
        precision = 3;
      else if (c == 'u' || c == '6')
        precision = 6;
      else if (c == 'n' || c == '9')
        precision = 9;
      else if (c == 'r' || c == 'R')
        show_unit = false;
    }
  }

  void format(const reloco::duration &value, const sink &out) const noexcept {
    detail::format_unsigned<detail::radix::decimal>(out, value.as_secs(), false, 0);
    out.put('.');
    if (precision == 3) {
      detail::format_unsigned<detail::radix::decimal>(out, value.subsec_millis(), false, 3);
    } else if (precision == 6) {
      detail::format_unsigned<detail::radix::decimal>(out, value.subsec_micros(), false, 6);
    } else {
      detail::format_unsigned<detail::radix::decimal>(out, value.subsec_nanos(), false, 9);
    }

    if (show_unit) {
      out.put('s');
    }
  }
};

/**
 * @brief Formatter for `reloco::instant`.
 *
 * `instant` carries no defined epoch (see `<reloco/instant.hpp>`'s
 * file-level documentation), so it cannot be rendered as a calendar
 * timestamp the way `formatters/chrono.hpp`'s `system_clock` time-point
 * formatter renders `std::chrono::system_clock::time_point`. Instead this
 * mirrors that same header's `steady_clock` time-point formatter: the
 * value's own elapsed time since the default-constructed ("zero")
 * `instant` -- the closest analog to `steady_clock`'s own opaque,
 * monotonic epoch -- is rendered as `[HH:MM:SS.mmm]` uptime.
 */
template <> struct formatter<reloco::instant> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::instant &value, const sink &out) const noexcept {
    const reloco::duration since_epoch = value.duration_since(reloco::instant());

    const std::uint64_t total_secs = since_epoch.as_secs();
    const std::uint32_t hours = static_cast<std::uint32_t>(total_secs / 3600);
    const std::uint32_t mins = static_cast<std::uint32_t>((total_secs % 3600) / 60);
    const std::uint32_t secs = static_cast<std::uint32_t>(total_secs % 60);

    detail::format_unsigned<detail::radix::decimal>(out, hours, false, 2);
    out.put(':');
    detail::format_unsigned<detail::radix::decimal>(out, mins, false, 2);
    out.put(':');
    detail::format_unsigned<detail::radix::decimal>(out, secs, false, 2);
    out.put('.');
    detail::format_unsigned<detail::radix::decimal>(out, since_epoch.subsec_millis(), false, 3);
  }
};

/**
 * @brief Formatter for `reloco::ordering`.
 *
 * Writes one of the literal texts `less`, `equal`, `greater`, matching
 * Rust's `Debug` output for `std::cmp::Ordering`.
 */
template <> struct formatter<reloco::ordering> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(reloco::ordering value, const sink &out) const noexcept {
    switch (value) {
    case reloco::ordering::less:
      out.write("less");
      return;
    case reloco::ordering::equal:
      out.write("equal");
      return;
    case reloco::ordering::greater:
      out.write("greater");
      return;
    }
    out.write("unknown");
  }
};

/**
 * @brief Formatter for `reloco::type_id`, the RTTI-free process-wide type
 * identity from `<reloco/type_id.hpp>`.
 *
 * Writes the debug name registered for the type via `RELOCO_TYPE_ID_NAME`
 * (or the `RELOCO_IMPLICIT_TYPEID` `typeid(T).name()` fallback, if the
 * consumer opted into it), falling back to `<unnamed type>` when no name
 * is available, and to `<no type>` for the default-constructed ("no
 * type") sentinel. The identity itself (`type_id`'s underlying tag
 * pointer) is never printed: it is an opaque, process-local value with no
 * meaningful textual representation across runs.
 */
template <> struct formatter<reloco::type_id> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(reloco::type_id value, const sink &out) const noexcept {
    if (!value) {
      out.write("<no type>");
      return;
    }
    const char *name = value.name();
    if (name == nullptr) {
      out.write("<unnamed type>");
      return;
    }
    RELOCO_UNSAFE("type_id names are NUL-terminated constants") { out.write(name); }
  }
};

/**
 * @brief Formatter for `reloco::error`: the enum member's own name (e.g.
 * `out_of_range`), taken from `reloco::error_name()` so new enumerators need
 * no change here. A value outside the enum prints as `error(N)`.
 */
template <> struct formatter<reloco::error> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::error &val, const sink &out) const noexcept {
    const microfmt::string_view name{reloco::error_name(val)};
    if (name == "unknown") {
      microfmt::format_to(out, "error({})", static_cast<int>(val));
      return;
    }
    out.write(name);
  }
};

/**
 * @brief Formatter for `reloco::tree_set<T, Compare>`.
 *
 * Formats as a JSON-like array of its (sorted, unique) elements:
 * `[val1, val2, ...]`. Format specifiers cascade down to each element.
 */
template <typename T, typename Compare> struct formatter<reloco::tree_set<T, Compare>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::tree_set<T, Compare> &set, const sink &out) const noexcept {
    detail::format_reloco_sequence(underlying_formatter, set, out);
  }
};

/**
 * @brief Formatter for `reloco::tree_map<Key, Mapped, Compare>`.
 *
 * Formats as a JSON-like object in key order: `{key1: val1, key2: val2, ...}`.
 */
template <typename Key, typename Mapped, typename Compare> struct formatter<reloco::tree_map<Key, Mapped, Compare>> {
  detail::element_formatter<std::remove_cv_t<Key>> key_formatter;
  detail::element_formatter<std::remove_cv_t<Mapped>> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    key_formatter.parse(ctx);
    value_formatter.parse(ctx);
  }

  void format(const reloco::tree_map<Key, Mapped, Compare> &map, const sink &out) const noexcept {
    detail::format_reloco_map(key_formatter, value_formatter, map, out);
  }
};

/**
 * @brief Formatter for `reloco::lru_cache<Key, Mapped, Hash, KeyEqual>`.
 *
 * Formats as a JSON-like object from most- to least-recently used entry.
 * Does not promote any entry.
 */
template <typename Key, typename Mapped, typename Hash, typename KeyEqual>
struct formatter<reloco::lru_cache<Key, Mapped, Hash, KeyEqual>> {
  detail::element_formatter<std::remove_cv_t<Key>> key_formatter;
  detail::element_formatter<std::remove_cv_t<Mapped>> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    key_formatter.parse(ctx);
    value_formatter.parse(ctx);
  }

  void format(const reloco::lru_cache<Key, Mapped, Hash, KeyEqual> &cache, const sink &out) const noexcept {
    detail::format_reloco_map(key_formatter, value_formatter, cache, out);
  }
};

/** @brief Formatter for `reloco::external_vector<T>`: `[val1, val2, ...]`. */
template <typename T> struct formatter<reloco::external_vector<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::external_vector<T> &vec, const sink &out) const noexcept {
    detail::format_reloco_sequence(underlying_formatter, vec, out);
  }
};

/**
 * @brief Formatters for the `reloco::ring_buffer` family (`ring_buffer`,
 * `outline_ring_buffer`, `inline_ring_buffer`, `sso_ring_buffer`,
 * `ring_buffer_ref`): `[val1, val2, ...]` from oldest to newest element.
 */
#define MICROFMT_RELOCO_RING_FORMATTER(TEMPLATE_HEAD, TYPE)                                                            \
  TEMPLATE_HEAD struct formatter<TYPE> {                                                                               \
    detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;                                               \
    constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }                      \
    void format(const TYPE &ring, const sink &out) const noexcept {                                                    \
      detail::format_reloco_sequence(underlying_formatter, ring, out);                                                 \
    }                                                                                                                  \
  }

#define MICROFMT_COMMA ,
MICROFMT_RELOCO_RING_FORMATTER(template <typename T>, reloco::ring_buffer<T>);
MICROFMT_RELOCO_RING_FORMATTER(template <typename T>, reloco::outline_ring_buffer<T>);
MICROFMT_RELOCO_RING_FORMATTER(template <typename T>, reloco::ring_buffer_ref<T>);
MICROFMT_RELOCO_RING_FORMATTER(template <typename T MICROFMT_COMMA std::size_t N>,
                               reloco::inline_ring_buffer<T MICROFMT_COMMA N>);
MICROFMT_RELOCO_RING_FORMATTER(template <typename T MICROFMT_COMMA std::size_t N>,
                               reloco::sso_ring_buffer<T MICROFMT_COMMA N>);
#undef MICROFMT_COMMA
#undef MICROFMT_RELOCO_RING_FORMATTER

/** @brief Formatter for `reloco::variant<Ts...>`: formats the active alternative like `std::variant`. */
template <typename... Ts> struct formatter<reloco::variant<Ts...>> {
  formatter<std::variant<Ts...>> base_formatter; // std-interop-ok: reloco::variant derives from std::variant

  constexpr void parse(format_parse_context &ctx) noexcept { base_formatter.parse(ctx); }

  void format(const reloco::variant<Ts...> &var, const sink &out) const noexcept {
    base_formatter.format(static_cast<const std::variant<Ts...> &>(var), out); // std-interop-ok: base-class view
  }
};

/** @brief Formatter for `reloco::cell<T>`: formats the current value. */
template <typename T> struct formatter<reloco::cell<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::cell<T> &c, const sink &out) const noexcept { underlying_formatter.format(c.get(), out); }
};

/** @brief Formatter for `reloco::call_location`: `file:line`. */
template <> struct formatter<reloco::call_location> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::call_location &loc, const sink &out) const noexcept {
    out.write(loc.file != nullptr ? microfmt::string_view(loc.file) : microfmt::string_view("<unknown>"));
    out.put(':');
    microfmt::format_to(out, "{}", loc.line);
  }
};

/** @brief Formatter for `reloco::call_location_ref`: `file:line`, or `<no location>` when empty. */
template <> struct formatter<reloco::call_location_ref> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::call_location_ref &ref, const sink &out) const noexcept {
    if (!ref.has_value()) {
      out.write("<no location>");
      return;
    }
    formatter<reloco::call_location>{}.format(ref.value(), out);
  }
};

/** @brief Formatter for `reloco::packed_bits<T>`: the raw packed integer; specifiers apply to it. */
template <typename T> struct formatter<reloco::packed_bits<T>> {
  formatter<T> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::packed_bits<T> &bits, const sink &out) const noexcept {
    underlying_formatter.format(bits.value(), out);
  }
};

/**
 * @brief Formatter for `reloco::masked_pointer<T, AuthPolicy>`: the authenticated pointer address
 * (`0x...`), or `(null)`. Authenticating a corrupted pointer follows the policy's own failure behavior.
 */
template <typename T, typename AuthPolicy> struct formatter<reloco::masked_pointer<T, AuthPolicy>> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::masked_pointer<T, AuthPolicy> &ptr, const sink &out) const noexcept {
    const void *raw = static_cast<const void *>(ptr.get());
    if (raw == nullptr) {
      out.write("(null)");
      return;
    }
    microfmt::format_to(out, "{}", raw);
  }
};

namespace detail {

/** @brief Multiplies @p fraction, in units of 2^-64, by ten. @return The digit that leaves it. */
constexpr unsigned next_decimal_digit(std::uint64_t &fraction) noexcept {
  const std::uint64_t low = (fraction & 0xFFFFFFFFU) * 10U;
  const std::uint64_t high = (fraction >> 32U) * 10U + (low >> 32U);
  fraction = high << 32U | (low & 0xFFFFFFFFU);
  return static_cast<unsigned>(high >> 32U);
}

/**
 * @brief Writes `whole + fraction / 2^64` with integer arithmetic only.
 * @param half_step Half the distance between two values, in the units of @p fraction: without a precision, there are
 * as many digits as tell the value from its neighbours.
 */
MICROFMT_NOINLINE inline void write_fixed_binary(const sink &out, bool negative, std::uint64_t whole,
                                                 std::uint64_t fraction, std::uint64_t half_step,
                                                 const parsed_float_spec &spec) noexcept {
  constexpr std::size_t point = 20; // the digits of a 64-bit number are before it
  constexpr std::uint64_t half = std::uint64_t{1} << 63U;
  constexpr std::size_t most = 64; // after that many digits nothing is left of the fraction
  reloco::array<char, point + most> digits{};
  std::size_t used = 0;
  bool up = false;
  if (spec.precision >= 0) {
    const auto precision = static_cast<std::size_t>(spec.precision);
    while (used < precision && used < most) {
      digits[point + used++] = static_cast<char>('0' + next_decimal_digit(fraction));
    }
    // Half to even, as printf does it.
    const std::uint64_t last = used == 0 ? whole : static_cast<std::uint64_t>(digits[point + used - 1] - '0');
    up = fraction > half || (fraction == half && last % 2U != 0);
  } else {
    while (fraction > half_step && std::uint64_t{0} - fraction >= half_step && used < most) {
      digits[point + used++] = static_cast<char>('0' + next_decimal_digit(fraction));
      half_step = half_step > ~std::uint64_t{0} / 10U ? ~std::uint64_t{0} : half_step * 10U;
    }
    up = fraction > half;
  }
  for (std::size_t i = used; up && i-- > 0;) {
    up = digits[point + i] == '9';
    digits[point + i] = up ? '0' : static_cast<char>(digits[point + i] + 1);
  }
  whole += up ? 1U : 0U;
  std::size_t start = point;
  do {
    digits[--start] = static_cast<char>('0' + whole % 10U);
    whole /= 10U;
  } while (whole != 0);

  const std::size_t places = spec.precision >= 0 ? static_cast<std::size_t>(spec.precision) : used;
  const bool has_point = places != 0 || spec.alt_form;
  const char sign = negative ? '-' : spec.sign;
  const std::size_t size = (sign != '\0' ? 1U : 0U) + (point - start) + (has_point ? 1U : 0U) + places;
  const auto width = static_cast<std::size_t>(spec.width);
  const auto fill = [&out](char c, std::size_t count) noexcept {
    for (; count != 0; --count) {
      out.put(c);
    }
  };
  const std::size_t padding = width > size ? width - size : 0;
  fill(' ', spec.zero_pad ? 0 : padding);
  if (sign != '\0') {
    out.put(sign);
  }
  fill('0', spec.zero_pad ? padding : 0);
  out.write(microfmt::string_view::from_bytes(digits.as_span().subspan(start, point - start)));
  if (has_point) {
    out.put('.');
  }
  out.write(microfmt::string_view::from_bytes(digits.as_span().subspan(point, used)));
  fill('0', places - used);
}

} // namespace detail

/**
 * @brief Formatter for `reloco::fixed_point<Rep, FracBits>` with an integer `Rep` of at most 64 bits.
 *
 * Writes the value as a decimal number, with integer arithmetic only: `{:.3f}` with so many places, correctly
 * rounded, and `{}` with as few as tell it from the values next to it. Sign, `#`, `0` and width are as for `double`.
 */
template <typename Rep, unsigned FracBits>
struct formatter<reloco::fixed_point<Rep, FracBits>, std::enable_if_t<std::is_integral_v<Rep> && sizeof(Rep) <= 8>> {
  detail::parsed_float_spec spec_{};

  constexpr void parse(format_parse_context &ctx) noexcept { spec_ = detail::parse_float_spec(ctx.spec()); }

  void format(const reloco::fixed_point<Rep, FracBits> &value, const sink &out) const noexcept {
    const Rep raw = value.raw();
    const bool negative = raw < Rep{0};
    const auto bits = static_cast<std::uint64_t>(raw);
    const std::uint64_t magnitude = negative ? std::uint64_t{0} - bits : bits;
    if constexpr (FracBits == 0) {
      detail::write_fixed_binary(out, negative, magnitude, 0, 0, spec_);
    } else {
      detail::write_fixed_binary(out, negative, magnitude >> FracBits, magnitude << (64U - FracBits),
                                 std::uint64_t{1} << (63U - FracBits), spec_);
    }
  }
};

/**
 * @brief Formatter for `reloco::detail::wide_int<N, Signed>` (the `reloco::fixed_int<N, Signed>` fallback for
 * widths beyond the native integers).
 *
 * Supports the same specifiers as the built-in integer formatter: width, `0` padding, `x`/`X` hex and `#`.
 */
template <std::size_t N, bool Signed>
struct formatter<reloco::detail::wide_int<N, Signed>> : detail::int_formatter_specs {
  void format(const reloco::detail::wide_int<N, Signed> &val, const sink &out) const noexcept {
    constexpr std::size_t limb_count = N / 32;
    // Enough for N/4 hex digits or ceil(N * log10(2)) decimal digits.
    constexpr std::size_t buf_size = N / 3 + 2;

    microfmt::array<std::uint32_t, limb_count> mag{};
    const bool negative = val.is_negative();
    const reloco::detail::wide_int<N, Signed> abs_val = negative ? -val : val;
    for (std::size_t i = 0; i < limb_count; ++i) {
      mag[i] = abs_val.limb(i);
    }

    // Digits are written backwards from the end: the text is buffer[start, buf_size).
    microfmt::array<char, buf_size> buffer{};
    std::size_t start = buf_size;

    microfmt::string_view prefix{};
    if (flags.is_hex) {
      const microfmt::string_view lut = flags.uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
      for (std::size_t i = 0; i < limb_count; ++i) {
        std::uint32_t limb = mag[i];
        for (int nibble = 0; nibble < 8; ++nibble) {
          buffer[--start] = lut[limb & 0xFU];
          limb >>= 4;
        }
      }
      // Drop leading zeros, keeping at least one digit.
      while (start < buf_size - 1 && buffer[start] == '0') {
        ++start;
      }
      if (flags.alt_form) {
        prefix = flags.uppercase ? microfmt::string_view("0X") : microfmt::string_view("0x");
      }
    } else {
      std::size_t used = limb_count;
      do {
        // Divide the magnitude by 10^9 in place, emitting the 9-digit remainder.
        std::uint64_t rem = 0;
        for (std::size_t i = used; i-- > 0;) {
          const std::uint64_t cur = (rem << 32) | mag[i];
          mag[i] = static_cast<std::uint32_t>(cur / 1000000000U);
          rem = cur % 1000000000U;
        }
        while (used > 0 && mag[used - 1] == 0) {
          --used;
        }
        auto chunk = static_cast<std::uint32_t>(rem);
        for (int digit = 0; digit < 9 && (used > 0 || chunk != 0 || digit == 0); ++digit) {
          buffer[--start] = static_cast<char>('0' + chunk % 10U);
          chunk /= 10U;
        }
      } while (used > 0);
    }

    detail::emit_formatted_int(out, microfmt::string_view(buffer.as_span()).substr(start), negative, prefix, width,
                               flags.zero_pad);
  }
};

// ============================================================================
// Rust-like containers and cells
// ============================================================================

/** @brief Formatter for `reloco::set<T, Compare>`: `[val1, val2, ...]` in sorted order. */
template <typename T, typename Compare> struct formatter<reloco::set<T, Compare>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::set<T, Compare> &set, const sink &out) const noexcept {
    detail::format_reloco_sequence(underlying_formatter, set, out);
  }
};

/** @brief Formatter for `reloco::map<Key, Mapped, Compare>`: `{key1: val1, ...}` in key order. */
template <typename Key, typename Mapped, typename Compare> struct formatter<reloco::map<Key, Mapped, Compare>> {
  detail::element_formatter<std::remove_cv_t<Key>> key_formatter;
  detail::element_formatter<std::remove_cv_t<Mapped>> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    key_formatter.parse(ctx);
    value_formatter.parse(ctx);
  }

  void format(const reloco::map<Key, Mapped, Compare> &map, const sink &out) const noexcept {
    detail::format_reloco_map(key_formatter, value_formatter, map, out);
  }
};

#define MICROFMT_RELOCO_LIST_FORMATTER(LIST)                                                                           \
  /** @brief Formatter for `reloco::LIST<T>`: `[val1, val2, ...]` in list order. */                                    \
  template <typename T> struct formatter<reloco::LIST<T>> {                                                            \
    detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;                                               \
                                                                                                                       \
    constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }                      \
                                                                                                                       \
    void format(const reloco::LIST<T> &list, const sink &out) const noexcept {                                         \
      detail::format_reloco_sequence(underlying_formatter, list, out);                                                 \
    }                                                                                                                  \
  }

MICROFMT_RELOCO_LIST_FORMATTER(list);
MICROFMT_RELOCO_LIST_FORMATTER(slist);
MICROFMT_RELOCO_LIST_FORMATTER(tailq);
MICROFMT_RELOCO_LIST_FORMATTER(stailq);
MICROFMT_RELOCO_LIST_FORMATTER(circular_list);
#undef MICROFMT_RELOCO_LIST_FORMATTER

/** @brief Formatter for the intrusive `reloco::c_list<T, Hook>`: `[val1, ...]` over the linked elements. */
template <typename T, auto Hook> struct formatter<reloco::c_list<T, Hook>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::c_list<T, Hook> &list, const sink &out) const noexcept {
    detail::format_reloco_sequence(underlying_formatter, list, out);
  }
};

/**
 * @brief Formatter for `reloco::digraph`: `digraph{nodes: N, edges: [0->1, 0->2, ...]}`.
 *
 * Edges are found by probing `has_edge()` (the graph exposes no edge iterator), so this is O(N^2): meant for
 * diagnostics, not hot paths.
 */
template <> struct formatter<reloco::digraph> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::digraph &graph, const sink &out) const noexcept {
    const auto count = graph.node_count();
    microfmt::format_to(out, "digraph{{nodes: {}, edges: [", count);
    bool is_first = true;
    for (std::size_t from = 0; from < count; ++from) {
      for (std::size_t to = 0; to < count; ++to) {
        if (!graph.has_edge(from, to)) {
          continue;
        }
        if (!is_first) {
          out.write(", ");
        }
        is_first = false;
        microfmt::format_to(out, "{}->{}", from, to);
      }
    }
    out.write("]}");
  }
};

/** @brief Formatter for `reloco::bytes`: the contents as contiguous lowercase hex (`deadbeef`); empty prints nothing.
 */
template <> struct formatter<reloco::bytes> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::bytes &value, const sink &out) const noexcept { detail::write_reloco_hex(out, value); }
};

/** @brief Formatter for `reloco::bytes_mut`: same hex rendering as `reloco::bytes`. */
template <> struct formatter<reloco::bytes_mut> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::bytes_mut &value, const sink &out) const noexcept {
    detail::write_reloco_hex(out, reloco::span<const std::byte>(value.data(), value.size()));
  }
};

/**
 * @brief Formatter for `reloco::flag_set<E>`: the set flags joined with ` | `, each formatted as `E` (so a
 * reflectable enum prints its enumerator names); an empty set prints `(none)`.
 *
 * The set is split into single bits, so a named combination (`read_write = 3`) prints as its member bits.
 */
template <typename E> struct formatter<reloco::flag_set<E>> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::flag_set<E> &flags, const sink &out) const noexcept {
    using bits_type = typename reloco::flag_set<E>::underlying_type;
    if (flags.is_empty()) {
      out.write("(none)");
      return;
    }
    bool is_first = true;
    for (std::size_t bit = 0; bit < sizeof(bits_type) * 8; ++bit) {
      const auto mask = static_cast<bits_type>(static_cast<bits_type>(1) << bit);
      if ((flags.bits() & mask) == 0) {
        continue;
      }
      if (!is_first) {
        out.write(" | ");
      }
      is_first = false;
      microfmt::format_to(out, "{}", static_cast<E>(mask));
    }
  }
};

/** @brief Formatter for `reloco::once_cell<T>`: the value, or `(uninit)` while the cell is empty. */
template <typename T> struct formatter<reloco::once_cell<T>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::once_cell<T> &cell, const sink &out) const noexcept {
    const auto value = cell.try_get();
    if (!value) {
      out.write("(uninit)");
      return;
    }
    underlying_formatter.format(value.value(), out);
  }
};

/** @brief Formatter for `reloco::lazy_cell<T, F>`: the value if already computed, else `(uninit)`; never forces it. */
template <typename T, typename F> struct formatter<reloco::lazy_cell<T, F>> {
  detail::element_formatter<std::remove_cv_t<T>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::lazy_cell<T, F> &cell, const sink &out) const noexcept {
    const auto value = cell.try_get_if_initialized();
    if (!value) {
      out.write("(uninit)");
      return;
    }
    underlying_formatter.format(value.value(), out);
  }
};

/** @brief Formatter for `reloco::control_flow_none`: `()`, Rust's unit value. */
template <> struct formatter<reloco::control_flow_none> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::control_flow_none &, const sink &out) const noexcept { out.write("()"); }
};

/** @brief Formatter for `reloco::control_flow<B, C>`: `Break(value)` or `Continue(value)`. Needs copyable B and C. */
template <typename B, typename C> struct formatter<reloco::control_flow<B, C>> {
  detail::element_formatter<std::remove_cv_t<B>> break_formatter;
  detail::element_formatter<std::remove_cv_t<C>> continue_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept {
    break_formatter.parse(ctx);
    continue_formatter.parse(ctx);
  }

  void format(const reloco::control_flow<B, C> &flow, const sink &out) const noexcept {
    if (flow.is_break()) {
      out.write("Break(");
      break_formatter.format(*flow.break_value(), out);
    } else {
      out.write("Continue(");
      continue_formatter.format(*flow.continue_value(), out);
    }
    out.put(')');
  }
};

/** @brief Formatter for `reloco::unique_polymorphic_ptr<Base>`: the pointee formatted as `Base`, or `(null)`. */
template <typename Base> struct formatter<reloco::unique_polymorphic_ptr<Base>> {
  detail::element_formatter<std::remove_cv_t<Base>> underlying_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { underlying_formatter.parse(ctx); }

  void format(const reloco::unique_polymorphic_ptr<Base> &ptr, const sink &out) const noexcept {
    if (!ptr) {
      out.write("(null)");
      return;
    }
    underlying_formatter.format(*ptr, out);
  }
};

/**
 * @brief Formatter for `reloco::error_chain<Depth>`: `error <name>: <newest note>: ...: <oldest note>`, with a
 * trailing `: ...` when older notes were dropped. Same text as the chain's own `write_to()`.
 */
template <std::size_t Depth> struct formatter<reloco::error_chain<Depth>> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::error_chain<Depth> &chain, const sink &out) const noexcept {
    out.write("error ");
    formatter<reloco::error>{}.format(chain.code(), out);
    for (std::size_t i = 0; i < chain.size(); ++i) {
      out.write(": ");
      out.write(microfmt::string_view{chain.note(i)});
    }
    if (chain.truncated()) {
      out.write(": ...");
    }
  }
};

#if defined(__SIZEOF_INT128__)
// Feature-tested use of the GCC/Clang __int128 extension: under strict
// -std=c++NN it is not std::is_integral, so this formatter is how it reaches
// the wide_int formatter. -Wpedantic would otherwise reject the type names.
RELOCO_BEGIN_SUPPRESS_PEDANTIC_INT128
/**
 * @brief Formatter for `__int128`/`unsigned __int128` when they are not `std::is_integral` (strict `-std=c++NN`),
 * i.e. `reloco::fixed_int<128, S>` there; forwards to the `wide_int` formatter.
 */
template <typename T>
struct formatter<T, std::enable_if_t<reloco::detail::is_builtin_int128_v<T> && !std::is_integral_v<T>>>
    : formatter<reloco::detail::wide_int<128, std::is_same_v<T, __int128>>> {
  void format(T val, const sink &out) const noexcept {
    constexpr bool is_signed = std::is_same_v<T, __int128>;
    formatter<reloco::detail::wide_int<128, is_signed>>::format(reloco::detail::wide_int<128, is_signed>(val), out);
  }
};
RELOCO_END_SUPPRESS_PEDANTIC_INT128
#endif

} // namespace microfmt
