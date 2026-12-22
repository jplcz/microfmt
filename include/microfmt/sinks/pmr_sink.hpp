// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file pmr_sink.hpp @brief Polymorphic-memory-resource-backed sink adapters. */

#include "../microfmt.hpp"
#include <cstddef>
#include <memory_resource>
#include <string>
#include <string_view>

namespace microfmt::pmr {

// ============================================================================
// PMR Typedef Aliases
// ============================================================================

using string = std::pmr::string;
using vector = std::pmr::vector<char>;

namespace detail {
// How the factories and the arena append text. A std container may throw on allocation; under noexcept that ends
// the program, as an allocation failure in Rust's infallible collections does.
inline void pmr_append(std::pmr::string &out, microfmt::string_view sv) noexcept { out.append(sv.to_std()); }
inline void pmr_append(std::pmr::vector<char> &out, microfmt::string_view sv) noexcept {
  RELOCO_UNSAFE("begin and end of one live view: the range insert reads exactly its characters") {
    out.insert(out.end(), sv.begin(), sv.end());
  }
}
} // namespace detail

// ============================================================================
// PMR String Factory
// ============================================================================

template <typename... Args>
[[nodiscard]] std::pmr::string format(std::pmr::memory_resource *mr RELOCO_LIFETIMEBOUND, microfmt::string_view fmt_str,
                                      const Args &...args) {
  std::pmr::string result(mr);
  format_to(
      sink::to<static_cast<void (*)(std::pmr::string &, microfmt::string_view) noexcept>(&detail::pmr_append)>(result),
      fmt_str, args...);
  return result;
}

// ============================================================================
// PMR Vector Factory
// ============================================================================

template <typename... Args>
[[nodiscard]] std::pmr::vector<char> format_vector(std::pmr::memory_resource *mr RELOCO_LIFETIMEBOUND,
                                                   microfmt::string_view fmt_str, const Args &...args) {
  std::pmr::vector<char> result(mr);
  format_to(
      sink::to<static_cast<void (*)(std::pmr::vector<char> &, microfmt::string_view) noexcept>(&detail::pmr_append)>(
          result),
      fmt_str, args...);
  return result;
}

// ============================================================================
// PMR Monotonic Arena Sink (Direct Stream Allocator)
// ============================================================================

/**
 * @brief A sink that keeps its text in memory from a `std::pmr::memory_resource`, growing as it is written.
 *
 * Pair it with `std::pmr::monotonic_buffer_resource` for bump allocation: a grow takes a larger block and leaves the
 * old one to the resource.
 */
class MICROFMT_API_CLASS RELOCO_OWNER arena_sink {
public:
  explicit arena_sink(std::pmr::memory_resource *mr RELOCO_LIFETIMEBOUND, std::size_t initial_chunk_size = 128) noexcept
      : text_(mr) {
    RELOCO_ASSERT(initial_chunk_size != 0, "arena_sink: the first chunk must hold something");
    text_.reserve(initial_chunk_size);
  }

  [[nodiscard]] sink as_sink() noexcept RELOCO_LIFETIMEBOUND { return sink::to<&arena_sink::write>(*this); }

  void put(char c) noexcept { text_.push_back(c); }

  void write(microfmt::string_view sv) noexcept { detail::pmr_append(text_, sv); }

  [[nodiscard]] microfmt::string_view view() const noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view(span<const char>(text_));
  }

private:
  std::pmr::vector<char> text_;
};

} // namespace microfmt::pmr
