// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

#include "../formatters/json.hpp"
#include "../markdown.hpp"
#include "address_space.hpp"
#include "elf_enumerator.hpp"
#include "metadata_map.hpp"
#include "thread.hpp"
#include <reloco/optional_ref.hpp>

#include <functional>

namespace microfmt {

enum class task_state : uint8_t { ready, running, suspended, waiting, terminated };

} // namespace microfmt

namespace microfmt {
template <> struct formatter<task_state> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(task_state state, const sink &out) const noexcept {
    switch (state) {
    case task_state::ready:
      out.write("READY");
      break;
    case task_state::running:
      out.write("RUNNING");
      break;
    case task_state::suspended:
      out.write("SUSPENDED");
      break;
    case task_state::waiting:
      out.write("WAITING");
      break;
    case task_state::terminated:
      out.write("TERMINATED");
      break;
    }
  }
};
} // namespace microfmt

namespace microfmt {

/**
 * @brief A borrowed generator of the threads belonging to a task: `thread_source::of<Next>(state)` over
 * caller-owned iteration state and `bool Next(State &, thread_info &) noexcept`.
 */
using thread_source = generator_ref<thread_info>;

/**
 * @brief Comprehensive system task (Team) descriptor.
 */
struct MICROFMT_API_CLASS RELOCO_POINTER task_info {
  // Classic Task Data
  uint64_t team_id{0}; // PID (Team ID)
  string_view name{};
  task_state state{task_state::ready};
  uint8_t priority{0};
  uint32_t cpu_ticks{0};
  uint32_t memory_usage{0};

  // Memory Context Handle
  address_space_ref space{};

  // ELF Image Enumerator Handle (Modules, EXIDX, and debug frames)
  elf_image_enumerator_ref elf_enumerator{};

  // Extended metadata: more properties, listed after the classic ones (empty by default).
  metadata_map extended_metadata{};

  // The task's threads (empty by default).
  thread_source threads{};

  /**
   * @brief Stack iteration state supporting phase transition from classic fields to extended task metadata.
   */
  struct RELOCO_POINTER metadata_state {
    reloco::optional_ref<const task_info> task{};
    int step{0};
    bool in_extended{false};
  };

  /**
   * @brief Exposes a unified metadata_map view for classic task data and extended metadata.
   */
  [[nodiscard]] metadata_map
  make_metadata_view(metadata_state &the_state RELOCO_LIFETIMEBOUND) const & noexcept RELOCO_LIFETIMEBOUND
      RELOCO_LIFETIME_CAPTURE_BY(the_state) {
    the_state.task = *this;
    the_state.step = 0;
    the_state.in_extended = false;
    return metadata_map::of<&next_property>(the_state);
  }

  metadata_map make_metadata_view(metadata_state &) const && = delete;

  /**
   * @brief Fetches the next thread belonging to this task from its thread source.
   */
  [[nodiscard]] bool get_next_thread(thread_info &out_thread) const noexcept { return threads.get_next(out_thread); }

private:
  static bool next_property(metadata_state &s, property_entry &out) noexcept {
    if (!s.task)
      return false;
    const task_info &task = *s.task;

    // Phase 1: Stream classic task properties
    if (!s.in_extended) {
      switch (s.step++) {
      case 0:
        out = property_entry::with<&detail::print_decimal_property<uint64_t>>("team_id", task.team_id);
        return true;
      case 1:
        out = property_entry::with<&detail::print_name_property>("name", task.name);
        return true;
      case 2:
        out = property_entry::of("state", task.state);
        return true;
      case 3:
        out = property_entry::with<&detail::print_decimal_property<uint8_t>>("priority", task.priority);
        return true;
      case 4:
        out = property_entry::with<&detail::print_decimal_property<uint32_t>>("cpu_ticks", task.cpu_ticks);
        return true;
      case 5:
        out = property_entry::with<&detail::print_decimal_property<uint32_t>>("memory_usage", task.memory_usage);
        return true;
      default:
        s.in_extended = true;
        break; // Transition to extended metadata
      }
    }

    // Phase 2: Forward to the task's extended metadata, if any
    return task.extended_metadata.get_next(out);
  }
};

} // namespace microfmt