// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file log_batches.hpp
 * @brief Two buffers for encoded log records: any thread fills one while the other is being sent.
 */

#include "../../microfmt.hpp"

#include <cstddef>
#include <reloco/array.hpp>
#include <reloco/guarded_mutex.hpp>

namespace microfmt::log::detail {

/** @brief Each buffer keeps @p Front bytes free before the records and @p Back after them, for an envelope. */
template <std::size_t Capacity, typename Mutex, std::size_t Front = 0, std::size_t Back = 0> class log_batches {
  static_assert(Front + Back < Capacity, "log_batches: no room for records");

public:
  enum class outcome : unsigned char { first, added, full };

  /** @brief Adds the record that `encode(span<char>)` writes into @p Room bytes (it returns the part it used, nothing
   * if there is no record), after @p separator unless it is the first of its batch. It is written in place, under the
   * lock, so that it needs no stack. `first`: there was nothing before, so whoever sends has to be woken. */
  template <std::size_t Room, typename Encode>
  [[nodiscard]] outcome add(const Encode &encode, microfmt::string_view separator = {}) const noexcept {
    static_assert(Front + Back + Room <= Capacity, "log_batches: no room for a record of that size");
    auto held = state_.lock();
    state &s = held.get_mut();
    const std::size_t at = s.used[s.filling];
    const std::size_t gap = at == 0 ? 0 : separator.size();
    if (gap + Room > Capacity - Front - Back - at) {
      return outcome::full;
    }
    const span<char> to = buffers_[s.filling].as_span().subspan(Front).subspan(at, gap + Room);
    const span<char> room = to.subspan(gap);
    const microfmt::string_view record = encode(room);
    if (record.empty()) {
      return outcome::full;
    }
    bool in_place = false;
    RELOCO_UNSAFE("only compares the addresses") { in_place = record.unsafe_data() == room.data(); }
    if (!in_place) { // room for a length was left before it: down to the start
      for (std::size_t i = 0; i < record.size(); ++i) {
        room[i] = record[i];
      }
    }
    if (gap != 0) {
      to.first(gap).copy_from(separator.as_span());
    }
    s.used[s.filling] = at + gap + record.size();
    return at == 0 ? outcome::first : outcome::added;
  }

  /** @brief Bytes that wait to be taken. */
  [[nodiscard]] std::size_t waiting() const noexcept {
    const auto held = state_.lock();
    return held->used[held->filling];
  }

  /**
   * @brief The records so far, envelope room included; from now on the other buffer is filled. Empty if there are none.
   * Only for the one who sends, and only when done with what the previous call returned.
   */
  [[nodiscard]] span<char> take() const noexcept RELOCO_LIFETIMEBOUND {
    auto held = state_.lock();
    state &s = held.get_mut();
    const std::size_t taken = s.filling;
    const std::size_t size = s.used[taken];
    if (size == 0) {
      return {};
    }
    s.filling = 1 - taken;
    s.used[s.filling] = 0;
    RELOCO_ASSERT(size <= buffers_[taken].size(), "log_batches: more is used than there is");
    return buffers_[taken].as_span().first(Front + size + Back);
  }

private:
  struct state {
    reloco::array<std::size_t, 2> used{};
    std::size_t filling{0};
  };

  reloco::guarded_mutex<state, Mutex> state_{};
  RELOCO_UNSAFE("add writes under the lock, and only to the buffer that is being filled; the other one belongs to the "
                "one who sends, until the next take")
  mutable reloco::array<reloco::array<char, Capacity>, 2> buffers_{};
};

} // namespace microfmt::log::detail
