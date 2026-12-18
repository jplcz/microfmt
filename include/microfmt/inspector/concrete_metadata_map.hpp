// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file concrete_metadata_map.hpp
 * @brief Concrete mutable metadata map with explicit view state. */

#include "../reloco.hpp"
#include "metadata_map.hpp"
#include <type_traits>

namespace microfmt {

/**
 * @brief Concrete mutable metadata map backed by an external span storage.
 *
 * Borrows each property it is given (a temporary is rejected) and requires an explicit
 * stack state struct to generate a read-only metadata_map view.
 */
class MICROFMT_API_CLASS RELOCO_POINTER concrete_metadata_map {
public:
  /**
   * @brief Constructs a concrete metadata map over an external span buffer.
   * @param storage Caller-owned span of property_entry structures for backing memory.
   */
  explicit constexpr concrete_metadata_map(span<property_entry> storage RELOCO_LIFETIMEBOUND) noexcept
      : m_storage(storage), m_count(0) {}

  /**
   * @brief Stores or updates a property safely with type erasure.
   *
   * @tparam T Inferred type of the referenced property.
   * @param key Property key string view.
   * @param ref The property, borrowed for as long as the map lives (a temporary is rejected).
   * @return `true` if stored successfully, `false` if the backing span is full.
   */
  template <typename T>
  constexpr bool set(microfmt::string_view key RELOCO_LIFETIME_CAPTURE_BY_THIS,
                     T &ref RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept {
    // Update existing key if found
    for (std::size_t i = 0; i < m_count; ++i) {
      if (m_storage[i].key == key) {
        m_storage[i] = property_entry::of(key, ref);
        return true;
      }
    }

    // Insert new entry if storage span capacity permits
    if (m_count < m_storage.size()) {
      m_storage[m_count] = property_entry::of(key, ref);
      ++m_count;
      return true;
    }

    return false; // Backing span capacity exceeded
  }

  [[nodiscard]] constexpr std::size_t size() const noexcept { return m_count; }
  [[nodiscard]] constexpr std::size_t capacity() const noexcept { return m_storage.size(); }
  [[nodiscard]] constexpr bool empty() const noexcept { return m_count == 0; }

  /**
   * @brief Required stack state structure to drive iteration safely: the entries not visited yet.
   */
  struct RELOCO_POINTER span_iteration_state {
    span<const property_entry> remaining{};
  };

  /**
   * @brief Exclusively creates a type-erased metadata_map view using caller-provided stack state.
   *
   * @param state Reference to a stack-allocated span_iteration_state object.
   * @return A lightweight, zero-allocation metadata_map view.
   */
  [[nodiscard]] metadata_map make_view(span_iteration_state &state RELOCO_LIFETIMEBOUND) const & noexcept
      RELOCO_LIFETIMEBOUND {
    state.remaining = m_storage.first(m_count);
    return metadata_map::of<&next_entry>(state);
  }

  metadata_map make_view(span_iteration_state &) const && = delete;

private:
  static bool next_entry(span_iteration_state &state, property_entry &out) noexcept {
    if (state.remaining.empty()) {
      return false;
    }
    out = state.remaining[0];
    state.remaining = state.remaining.subspan(1);
    return true;
  }

  span<property_entry> m_storage;
  std::size_t m_count{0};
};

} // namespace microfmt
