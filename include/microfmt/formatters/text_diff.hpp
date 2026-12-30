// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file text_diff.hpp
 * @brief What changed between two texts, line by line as `diff -u` prints it or side by side, and within one line.
 *
 * @code
 * reloco::array<std::uint32_t, 2048> work{};                     // memory for the comparison
 * auto d = microfmt::text_diff::compute(expected, actual, work.as_span());
 * if (d && !d->same()) {
 *   microfmt::format_to(out, "--- expected\n+++ actual\n{}", *d);
 * }
 * microfmt::format_to(out, "{}", microfmt::inline_diff("retry=3 ms", "retry=5 ms"));   // retry=[-3-]{+5+} ms
 * microfmt::format_to(out, "{}", microfmt::value_diff(want, got, work));                // any values; work: a
 * span<char>
 * @endcode
 *
 * | Spec for a `text_diff` | Output |
 * |---|---|
 * | `{}` | unified, with 3 unchanged lines around each change |
 * | `{:N}` | the same with N of them |
 * | `{:c}` | with ANSI colors; can be combined |
 * | `{:sN}` | side by side, each side N columns wide (40 without a number), with every line |
 *
 * The shortest list of changes is found (Myers' algorithm). The memory it needs grows with the square of the number of
 * changes, not with the texts: `lines + changes^2 / 2` words, roughly. If @p work holds the lines but not the search,
 * everything between the first and the last change is shown as replaced, and `minimal()` is false.
 */

#include "../microfmt.hpp"
#include "text_width.hpp"

#include <reloco/error.hpp>
#include <reloco/expected.hpp>
#include <reloco/int_ops.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace microfmt {

/** @brief The changed lines between two texts; see the file comment. Uses the texts and the working memory it was
 * given. */
class RELOCO_POINTER text_diff {
public:
  /** @brief What happened to a line. */
  enum class change : unsigned char { none, removed, added };

  /** @brief `capacity_exceeded` if @p work does not even hold the position of every line; `file_too_large` for texts
   * of 4 GiB or more. */
  [[nodiscard]] MICROFMT_API static reloco::result<text_diff>
  compute(microfmt::string_view before RELOCO_LIFETIMEBOUND, microfmt::string_view after RELOCO_LIFETIMEBOUND,
          span<std::uint32_t> work RELOCO_LIFETIMEBOUND) noexcept;

  [[nodiscard]] bool same() const noexcept { return added() == 0 && removed() == 0; }
  /** @brief Whether this is the shortest list of changes, or a coarser one for want of memory. */
  [[nodiscard]] bool minimal() const noexcept { return minimal_; }
  [[nodiscard]] std::size_t old_lines() const noexcept { return old_starts_.size() - 1; }
  [[nodiscard]] std::size_t new_lines() const noexcept { return new_starts_.size() - 1; }
  [[nodiscard]] std::size_t removed() const noexcept { return count(0, old_lines()); }
  [[nodiscard]] std::size_t added() const noexcept { return count(old_lines(), old_lines() + new_lines()); }

  /** @brief Line @p i of the old text, its line break included. */
  [[nodiscard]] microfmt::string_view old_line(std::size_t i) const noexcept { return line(before_, old_starts_, i); }
  [[nodiscard]] microfmt::string_view new_line(std::size_t i) const noexcept { return line(after_, new_starts_, i); }
  [[nodiscard]] bool is_removed(std::size_t old_line) const noexcept { return marked(changed_, old_line); }
  [[nodiscard]] bool is_added(std::size_t new_line) const noexcept { return marked(changed_, old_lines() + new_line); }

  /** @brief Where both texts are read, and what the line there is. */
  struct position {
    std::size_t before{0};
    std::size_t after{0};
  };
  [[nodiscard]] bool at_end(position p) const noexcept { return p.before == old_lines() && p.after == new_lines(); }
  /** @brief Removed lines come before the added ones that replace them. */
  [[nodiscard]] MICROFMT_API change at(position p) const noexcept;
  [[nodiscard]] MICROFMT_API position next(position p) const noexcept;

private:
  text_diff(microfmt::string_view before RELOCO_LIFETIMEBOUND, microfmt::string_view after RELOCO_LIFETIMEBOUND,
            span<const std::uint32_t> old_starts RELOCO_LIFETIMEBOUND,
            span<const std::uint32_t> new_starts RELOCO_LIFETIMEBOUND,
            span<const std::uint32_t> changed RELOCO_LIFETIMEBOUND) noexcept
      : before_(before), after_(after), old_starts_(old_starts), new_starts_(new_starts), changed_(changed) {}

  [[nodiscard]] MICROFMT_API static std::size_t count_lines(microfmt::string_view text) noexcept;
  MICROFMT_API static void find_lines(microfmt::string_view text, span<std::uint32_t> starts) noexcept;
  [[nodiscard]] static microfmt::string_view line(microfmt::string_view text RELOCO_LIFETIMEBOUND,
                                                  span<const std::uint32_t> starts, std::size_t i) noexcept {
    return text.substr(starts[i], starts[i + 1] - starts[i]);
  }
  [[nodiscard]] static bool marked(span<const std::uint32_t> marks, std::size_t i) noexcept {
    return ((marks[i / 32] >> (i % 32)) & 1U) != 0;
  }
  static void mark(span<std::uint32_t> marks, std::size_t i) noexcept { marks[i / 32] |= std::uint32_t{1} << (i % 32); }
  [[nodiscard]] MICROFMT_API std::size_t count(std::size_t from, std::size_t to) const noexcept;

  // Myers' greedy search. Round d finds, on each diagonal k = x - y from -d to d in steps of two, the furthest x that d
  // changes reach. Every round's row is kept, for the way back; row d starts at d * (d + 1) / 2 and holds d + 1 words.
  [[nodiscard]] MICROFMT_API static bool search(microfmt::string_view before, microfmt::string_view after,
                                                span<const std::uint32_t> old_starts,
                                                span<const std::uint32_t> new_starts, span<std::uint32_t> changed,
                                                span<std::uint32_t> rows) noexcept;
  /** @brief Whether round @p d reaches its diagonal @p i by adding a line (down) rather than removing one. */
  [[nodiscard]] MICROFMT_API static bool by_adding(span<const std::uint32_t> rows, std::size_t d,
                                                   std::size_t i) noexcept;
  [[nodiscard]] MICROFMT_API static std::size_t start_of(span<const std::uint32_t> rows, std::size_t d,
                                                         std::size_t i) noexcept;
  MICROFMT_API static void walk_back(span<const std::uint32_t> rows, std::size_t d, std::size_t i, std::size_t head,
                                     std::size_t old_count, span<std::uint32_t> changed) noexcept;

  microfmt::string_view before_;
  microfmt::string_view after_;
  span<const std::uint32_t> old_starts_;
  span<const std::uint32_t> new_starts_;
  span<const std::uint32_t> changed_; // a bit for each old line, then one for each new line
  bool minimal_{true};
};

template <> struct formatter<text_diff> {
  std::uint32_t number{0};
  bool has_number{false};
  bool color{false};
  bool side_by_side{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    for (char c = ctx.front(); c != '\0' && c != '}'; c = ctx.front()) {
      if (c >= '0' && c <= '9') {
        number = number * 10U + static_cast<std::uint32_t>(c - '0');
        number = number > 1000U ? 1000U : number;
        has_number = true;
      } else if (c == 'c') {
        color = true;
      } else if (c == 's') {
        side_by_side = true;
      } else {
        return;
      }
      ctx.consume();
    }
  }

  MICROFMT_API void format(const text_diff &d, const sink &out) const noexcept;
};

// ---- Within a line ----------------------------------------------------------------------------------------------

/** @brief Two texts to show as one, with what differs between them marked. */
struct RELOCO_POINTER inline_diff_view {
  microfmt::string_view before;
  microfmt::string_view after;
};

/** @brief `retry=[-3-]{+5+} ms`, as `wdiff` marks it: from the first difference to the last. */
[[nodiscard]] constexpr inline_diff_view inline_diff(microfmt::string_view before RELOCO_LIFETIMEBOUND,
                                                     microfmt::string_view after RELOCO_LIFETIMEBOUND) noexcept {
  return {before, after};
}

/** @brief `{:c}`: with ANSI colors in place of the marks. */
template <> struct formatter<inline_diff_view> {
  bool color{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('c')) {
      ctx.consume();
      color = true;
    }
  }

  MICROFMT_API void format(const inline_diff_view &v, const sink &out) const noexcept;

private:
  /** @brief Whether @p i is in the middle of a UTF-8 character. */
  [[nodiscard]] static bool inside(microfmt::string_view text, std::size_t i) noexcept {
    return i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0U) == 0x80U;
  }
  MICROFMT_API void part(const sink &out, microfmt::string_view text, microfmt::string_view open,
                         microfmt::string_view close, microfmt::string_view code) const noexcept;
};

/** @brief Two values, compared as they print. */
template <typename A, typename B> struct RELOCO_POINTER value_diff_view {
  const A &before;
  const B &after;
  span<char> work;
};

/** @brief The `inline_diff` of two values as `{}` prints them. The texts are put into @p work, each cut to half of it.
 */
template <typename A, typename B>
[[nodiscard]] constexpr value_diff_view<A, B> value_diff(const A &before RELOCO_LIFETIMEBOUND,
                                                         const B &after RELOCO_LIFETIMEBOUND,
                                                         span<char> work RELOCO_LIFETIMEBOUND) noexcept {
  return {before, after, work};
}

template <typename A, typename B> struct formatter<value_diff_view<A, B>> : formatter<inline_diff_view> {
  void format(const value_diff_view<A, B> &v, const sink &out) const noexcept {
    const span<char> first = v.work.first(v.work.size() / 2);
    const span<char> second = v.work.subspan(first.size());
    const std::size_t before = print(v.before, first);
    const std::size_t after = print(v.after, second);
    formatter<inline_diff_view>::format(inline_diff(microfmt::string_view(span<const char>(first.first(before))),
                                                    microfmt::string_view(span<const char>(second.first(after)))),
                                        out);
  }

private:
  template <typename T> [[nodiscard]] static std::size_t print(const T &value, span<char> to) noexcept {
    span_sink text(to);
    microfmt::format_to(text.as_sink(), "{}", value);
    return text.size();
  }
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "text_diff.ipp"
#endif
