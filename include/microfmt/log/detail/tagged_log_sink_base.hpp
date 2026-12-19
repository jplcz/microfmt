// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file tagged_log_sink_base.hpp
 * @brief Shared base for log sink backends that tag each record with a
 * fixed-capacity, null-terminated string (e.g. Android logcat's tag,
 * Tizen DLOG's tag).
 *
 * Every such backend needs the exact same two things: a truncating
 * `set_tag()` that copies a caller-supplied default tag into fixed
 * storage, and a per-record `resolve_tag()` that prefers the originating
 * logger's own name (also truncated into a caller-supplied scratch
 * buffer) so records from different loggers stay distinguishable in
 * platform log filters, falling back to the sink's configured default tag
 * when the record carries none. Factoring both into `tagged_log_sink_base`
 * keeps that logic written and reviewed exactly once.
 */

#include "../../microfmt.hpp"
#include <cstddef>
#include <string_view>

namespace microfmt::log::detail {

/**
 * @brief CRTP-free base providing fixed-capacity tag storage and
 * truncating tag resolution, shared by tag-per-record log sink backends.
 *
 * @tparam TagCapacity Bytes of storage for the default tag, including the
 * trailing null terminator.
 */
template <std::size_t TagCapacity> class tagged_log_sink_base {
  static_assert(TagCapacity > 0, "Tag capacity must be at least 1 byte");

public:
  /** @brief Storage `resolve_tag` truncates a logger's name into. */
  using tag_scratch = reloco::array<char, TagCapacity>;

  /**
   * @brief Replaces the default tag used for records whose logger has no
   * name, truncating to fit if necessary.
   */
  void set_tag(microfmt::string_view tag) noexcept { tag_size_ = copy_terminated(tag_, tag); }

protected:
  constexpr tagged_log_sink_base() noexcept = default;
  explicit tagged_log_sink_base(microfmt::string_view tag) noexcept { set_tag(tag); }

  /**
   * @brief Resolves the tag to use for a record whose originating logger is
   * named @p logger_name: that name (truncated into @p scratch) if
   * non-empty, otherwise this sink's configured default tag. Either way a NUL
   * follows the result in its storage, so `data()` may go to a C API.
   */
  [[nodiscard]] microfmt::string_view
  resolve_tag(microfmt::string_view logger_name,
              tag_scratch &scratch RELOCO_LIFETIMEBOUND) const & noexcept RELOCO_LIFETIMEBOUND {
    if (logger_name.empty()) {
      return microfmt::string_view(tag_.as_span().first(tag_size_));
    }
    const std::size_t n = copy_terminated(scratch, logger_name);
    return microfmt::string_view(span<const char>(scratch.as_span().first(n)));
  }

  [[nodiscard]] microfmt::string_view resolve_tag(microfmt::string_view logger_name,
                                                  tag_scratch &scratch) const && = delete;

private:
  /** @brief Copies as much of @p text as fits before a NUL into @p out; returns the bytes copied. */
  static std::size_t copy_terminated(tag_scratch &out, microfmt::string_view text) noexcept {
    const std::size_t n = text.size() < TagCapacity - 1 ? text.size() : TagCapacity - 1;
    out.as_span().first(n).copy_from(text.as_span().first(n));
    out[n] = '\0';
    return n;
  }

  tag_scratch tag_{};
  std::size_t tag_size_{0};
};

} // namespace microfmt::log::detail
