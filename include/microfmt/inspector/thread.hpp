// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file thread.hpp
 * @brief Thread descriptor with telemetry and register context integration. */

#include "../formatters/json.hpp"
#include "../microfmt.hpp"
#include "../reloco.hpp"
#include <reloco/optional_ref.hpp>
#include "metadata_map.hpp"
#include "register_context.hpp"

#include <functional>

namespace microfmt {

/**
 * @brief Detailed execution state of an individual thread.
 */
enum class thread_state : uint8_t { ready, running, suspended, waiting, sleeping, terminated };

} // namespace microfmt

namespace microfmt {
template <> struct formatter<thread_state> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(thread_state state, const sink &out) const noexcept {
    switch (state) {
    case thread_state::ready:
      out.write("READY");
      break;
    case thread_state::running:
      out.write("RUNNING");
      break;
    case thread_state::suspended:
      out.write("SUSPENDED");
      break;
    case thread_state::waiting:
      out.write("WAITING");
      break;
    case thread_state::sleeping:
      out.write("SLEEPING");
      break;
    case thread_state::terminated:
      out.write("TERMINATED");
      break;
    }
  }
};
} // namespace microfmt

namespace microfmt {

namespace detail {
// How the task and thread descriptors print their properties: numbers in decimal, names as JSON strings.
template <typename T> void print_decimal_property(const T &value, const sink &out) noexcept {
  detail::format_unsigned<detail::radix::decimal>(out, value, false);
}
inline void print_name_property(const string_view &value, const sink &out) noexcept {
  json::write_escaped_string(out, value);
}
} // namespace detail

/**
 * @brief Thread descriptor containing thread-specific attributes and CPU register context access.
 */
struct MICROFMT_API_CLASS RELOCO_POINTER thread_info {
  // Thread-Specific Data
  uint64_t thread_id{0};
  string_view name{};
  uint8_t priority{0};
  thread_state state{thread_state::ready};
  uint32_t cpu_ticks{0};
  uint32_t stack_size{0};
  uint32_t stack_usage{0}; // High-water mark in bytes

  // Zero-Allocation Architecture Register Context View
  register_context_ref regs{};

  // Extended metadata: more properties, listed after the core ones (empty by default).
  metadata_map extended_metadata{};

  /**
   * @brief Stack iteration state supporting phase transition from core to extended properties.
   */
  struct RELOCO_POINTER metadata_state {
    reloco::optional_ref<const thread_info> thread{};
    int step{0};
    bool in_extended{false};
  };

  /**
   * @brief Exposes a unified metadata_map view that automatically forwards
   * from core thread properties to any attached extended metadata source.
   */
  [[nodiscard]] metadata_map
  make_metadata_view(metadata_state &the_state RELOCO_LIFETIMEBOUND) const & noexcept RELOCO_LIFETIMEBOUND
      RELOCO_LIFETIME_CAPTURE_BY(the_state) {
    the_state.thread = *this;
    the_state.step = 0;
    the_state.in_extended = false;
    return metadata_map::of<&next_property>(the_state);
  }

  metadata_map make_metadata_view(metadata_state &) const && = delete;

private:
  static bool next_property(metadata_state &s, property_entry &out) noexcept {
    if (!s.thread)
      return false;
    const thread_info &thread = *s.thread;

    // Phase 1: Stream core thread properties
    if (!s.in_extended) {
      switch (s.step++) {
      case 0:
        out = property_entry::with<&detail::print_decimal_property<uint64_t>>("thread_id", thread.thread_id);
        return true;
      case 1:
        out = property_entry::with<&detail::print_name_property>("name", thread.name);
        return true;
      case 2:
        out = property_entry::with<&detail::print_decimal_property<uint8_t>>("priority", thread.priority);
        return true;
      case 3:
        out = property_entry::of("state", thread.state);
        return true;
      case 4:
        out = property_entry::with<&detail::print_decimal_property<uint32_t>>("cpu_ticks", thread.cpu_ticks);
        return true;
      case 5:
        out = property_entry::with<&detail::print_decimal_property<uint32_t>>("stack_size_bytes", thread.stack_size);
        return true;
      case 6:
        out =
            property_entry::with<&detail::print_decimal_property<uint32_t>>("stack_usage_bytes", thread.stack_usage);
        return true;
      default:
        s.in_extended = true;
        break; // Transition to phase 2
      }
    }

    // Phase 2: Forward to the extended metadata, if any
    return thread.extended_metadata.get_next(out);
  }
};

} // namespace microfmt