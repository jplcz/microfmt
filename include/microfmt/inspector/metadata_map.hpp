// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file metadata_map.hpp
 * @brief Type-erased, zero-allocation metadata map generator view. */

#include "../markdown.hpp"
#include "../microfmt.hpp"
#include "../reloco.hpp"
#include <reloco/type_id.hpp>

#include <memory>
#include <type_traits>

namespace microfmt {

/**
 * @brief A property synthesized during generation: a key and a borrowed value with the way to print it, as
 * Rust's `(&'a str, &'a dyn Display)`.
 *
 * Built with `of(key, value)` (printed by `formatter<T>`) or `with<Print>(key, value)` (printed by
 * `Print(const T &, const sink &)`); a default-constructed entry has no value and prints `null`.
 */
struct MICROFMT_API_CLASS RELOCO_POINTER property_entry {
  microfmt::string_view key{};

  constexpr property_entry() noexcept = default;

  /** @brief An entry for @p value, printed by `formatter<T>`. */
  template <typename T>
  [[nodiscard]] static property_entry of(microfmt::string_view key RELOCO_LIFETIMEBOUND,
                                         const T &value RELOCO_LIFETIMEBOUND) noexcept {
    return with<&format_with_formatter<T>>(key, value);
  }
  template <typename T> static property_entry of(microfmt::string_view, const T &&) = delete;

  /** @brief An entry for @p value, printed by `Print(value, out)`. */
  template <auto Print, typename T>
  [[nodiscard]] static property_entry with(microfmt::string_view key RELOCO_LIFETIMEBOUND,
                                           const T &value RELOCO_LIFETIMEBOUND) noexcept {
    static_assert(std::is_nothrow_invocable_v<decltype(Print), const T &, const sink &>,
                  "Print must be callable as Print(const T &, const sink &) noexcept");
    property_entry entry;
    entry.key = key;
    entry.value_ = static_cast<const void *>(std::addressof(value));
    entry.print_ = &print_thunk<T, Print>;
    return entry;
  }
  template <auto Print, typename T> static property_entry with(microfmt::string_view, const T &&) = delete;

  /** @brief Whether the entry has a value (a default-constructed one has none). */
  [[nodiscard]] constexpr bool has_value() const noexcept { return print_ != nullptr && static_cast<bool>(value_); }

  /**
   * @brief Formats the value, or `null` when there is none.
   */
  void format_value(const sink &out) const noexcept {
    if (has_value()) {
      print_(value_.get(), out);
    } else {
      out.write("null");
    }
  }

private:
  using print_fn = void (*)(const void *value, const sink &out) noexcept;

  // The one place the erased value is read back: print_thunk<T, Print> is installed only by with<Print>(key,
  // value), next to a pointer to that T.
  template <typename T, auto Print> static void print_thunk(const void *value, const sink &out) noexcept {
    RELOCO_UNSAFE("with<Print> installs print_thunk<T, Print> only next to a pointer to a T it borrowed") {
      Print(*static_cast<const T *>(value), out);
    }
  }

  template <typename T> static void format_with_formatter(const T &value, const sink &out) noexcept {
    formatter<std::remove_cv_t<T>> fmt{};
    fmt.format(value, out);
  }

  value_ptr<const void> value_{};
  print_fn print_{nullptr};
};

/**
 * @brief A borrowed generator of `Item`s, as Rust's `&'a mut dyn FnMut(&mut Item) -> bool`: each `get_next(out)`
 * fills @p out and returns `true`, or returns `false` once the sequence ends. A default-constructed one is empty.
 *
 * Built with `of<Next>(state)` over caller-owned state and a function `bool Next(State &, Item &) noexcept`; the
 * state is the generator's only storage, so the caller decides where it lives (no allocation, a small stack).
 */
template <typename Item> class RELOCO_POINTER generator_ref {
public:
  constexpr generator_ref() noexcept = default;

  /** @brief A generator stepping @p state with `Next(state, out)`. */
  template <auto Next, typename State>
  [[nodiscard]] static generator_ref of(State &state RELOCO_LIFETIMEBOUND) noexcept {
    static_assert(std::is_nothrow_invocable_r_v<bool, decltype(Next), State &, Item &>,
                  "Next must be callable as bool Next(State &, Item &) noexcept");
    generator_ref g;
    g.state_ = static_cast<void *>(std::addressof(state));
    g.next_ = &next_thunk<State, Next>;
    return g;
  }
  template <auto Next, typename State> static generator_ref of(const State &&) = delete;

  /**
   * @brief Fetches the next item, advancing the generator's state.
   * @return `true` if @p out was filled, `false` when the sequence ends (or the generator is empty).
   */
  [[nodiscard]] bool get_next(Item &out) const noexcept {
    if (next_ != nullptr && state_) {
      return next_(state_.get(), out);
    }
    return false;
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return next_ != nullptr; }

private:
  using next_fn = bool (*)(void *state, Item &out) noexcept;

  // The one place the erased state is read back: next_thunk<State, Next> is installed only by of<Next>(state),
  // next to a pointer to that State.
  template <typename State, auto Next> static bool next_thunk(void *state, Item &out) noexcept {
    RELOCO_UNSAFE("of<Next> installs next_thunk<State, Next> only next to a pointer to a State it borrowed") {
      return Next(*static_cast<State *>(state), out);
    }
  }

  value_ptr<void> state_{};
  next_fn next_{nullptr};
};

/**
 * @brief A borrowed generator of properties (see `generator_ref`): `metadata_map::of<Next>(state)`.
 *
 * Designed for extreme low-stack environments by avoiding heavy C++ iterator state machines
 * in favor of a direct generator pattern (`get_next`).
 */
using metadata_map = generator_ref<property_entry>;

} // namespace microfmt

// ============================================================================
// Formatter Specialization for metadata_map (Zero-Overhead while Loop)
// ============================================================================

namespace microfmt {

template <> struct formatter<microfmt::metadata_map> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const microfmt::metadata_map &map, const sink &out) const noexcept {
    out.put('{');
    property_entry entry;
    std::size_t idx = 0;

    // Direct generator loop minimizing local stack variables and branch overhead
    while (map.get_next(entry)) {
      if (idx > 0) {
        out.write(", ");
      }
      microfmt::format_to(out, "\"{}\": ", entry.key);
      entry.format_value(out);
      ++idx;
    }
    out.put('}');
  }
};

} // namespace microfmt

namespace microfmt::md {

/**
 * @brief Streams any type-erased metadata_map view into a Markdown table.
 *
 * @param w Markdown writer instance.
 * @param map Type-erased metadata_map view.
 * @param scratch_buf Caller-provided character span used as scratch memory for formatting values.
 * @param title Optional table header title.
 */
inline void write_metadata_table(writer &w, metadata_map map, span<char> scratch_buf,
                                 string_view title = "Metadata Properties") noexcept {
  // NOLINTNEXTLINE(reloco-no-c-array): fixed-size buffer/table for span APIs
  static constexpr column cols[2] = {{"Property", 12, align::left}, {"Value", 16, align::left}};

  w.h3(title);

  table_writer<2> tw(w, cols);

  // Initialize the caller-provided span_sink scratchpad
  span_sink scratch(scratch_buf);

  property_entry entry;
  while (map.get_next(entry)) {
    scratch.reset();                       // Clear workspace for the next row
    entry.format_value(scratch.as_sink()); // Format into scratch buffer

    tw.row(entry.key, scratch.view());
  }
}

} // namespace microfmt::md

// See <reloco/type_id.hpp> for the full RELOCO_TYPE_ID_NAME rationale;
// defined here, alongside property_entry's own definition.
RELOCO_TYPE_ID_NAME(microfmt::property_entry, "microfmt::property_entry");