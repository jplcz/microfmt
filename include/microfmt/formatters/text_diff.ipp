// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file text_diff.ipp @brief Out-of-line bodies for text_diff.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt {

MICROFMT_API reloco::result<text_diff> text_diff::compute(microfmt::string_view before RELOCO_LIFETIMEBOUND,
                                                          microfmt::string_view after RELOCO_LIFETIMEBOUND,
                                                          span<std::uint32_t> work RELOCO_LIFETIMEBOUND) noexcept {
  constexpr std::size_t most = (std::numeric_limits<std::int32_t>::max)();
  if (before.size() >= most || after.size() >= most) {
    return reloco::unexpected(reloco::error::file_too_large);
  }
  const std::size_t n = count_lines(before);
  const std::size_t m = count_lines(after);
  const std::size_t index = reloco::saturating_sum(n, m, 2U);
  const std::size_t marks = (n + m + 31) / 32;
  if (work.size() < reloco::saturating_sum(index, marks)) {
    return reloco::unexpected(reloco::error::capacity_exceeded);
  }
  span<std::uint32_t> old_starts = work.first(n + 1);
  span<std::uint32_t> new_starts = work.subspan(n + 1, m + 1);
  find_lines(before, old_starts);
  find_lines(after, new_starts);
  span<std::uint32_t> changed = work.subspan(index, marks);
  for (std::uint32_t &word : changed) {
    word = 0;
  }
  const bool minimal = search(before, after, old_starts, new_starts, changed, work.subspan(index).subspan(marks));
  text_diff d(before, after, old_starts, new_starts, changed);
  d.minimal_ = minimal;
  return d;
}

MICROFMT_API text_diff::change text_diff::at(position p) const noexcept {
  if (p.before < old_lines() && is_removed(p.before)) {
    return change::removed;
  }
  return p.after < new_lines() && is_added(p.after) ? change::added : change::none;
}

MICROFMT_API text_diff::position text_diff::next(position p) const noexcept {
  switch (at(p)) {
  case change::removed:
    return {p.before + 1, p.after};
  case change::added:
    return {p.before, p.after + 1};
  default:
    return {p.before + 1, p.after + 1};
  }
}

MICROFMT_API std::size_t text_diff::count_lines(microfmt::string_view text) noexcept {
  std::size_t n = 0;
  for (const char c : text) {
    n += c == '\n' ? 1U : 0U;
  }
  return n + (text.empty() || text.back() == '\n' ? 0U : 1U);
}

MICROFMT_API void text_diff::find_lines(microfmt::string_view text, span<std::uint32_t> starts) noexcept {
  std::size_t line = 0;
  starts[0] = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\n' || i + 1 == text.size()) {
      starts[++line] = static_cast<std::uint32_t>(i + 1);
    }
  }
}

MICROFMT_API std::size_t text_diff::count(std::size_t from, std::size_t to) const noexcept {
  std::size_t n = 0;
  for (; from < to; ++from) {
    n += marked(changed_, from) ? 1U : 0U;
  }
  return n;
}

MICROFMT_API bool text_diff::search(microfmt::string_view before, microfmt::string_view after,
                                    span<const std::uint32_t> old_starts, span<const std::uint32_t> new_starts,
                                    span<std::uint32_t> changed, span<std::uint32_t> rows) noexcept {
  const std::size_t old_count = old_starts.size() - 1;
  std::size_t n = old_count;
  std::size_t m = new_starts.size() - 1;
  const auto equal = [&](std::size_t x, std::size_t y) noexcept {
    return line(before, old_starts, x) == line(after, new_starts, y);
  };
  std::size_t head = 0;
  while (head < n && head < m && equal(head, head)) {
    ++head;
  }
  while (n > head && m > head && equal(n - 1, m - 1)) {
    --n;
    --m;
  }
  n -= head;
  m -= head;
  for (std::size_t d = 0; d <= n + m; ++d) {
    const std::size_t row = d * (d + 1) / 2;
    if (row + d + 1 > rows.size()) {
      break;
    }
    for (std::size_t i = 0; i <= d; ++i) { // diagonal k = 2 * i - d
      std::size_t x = d == 0 ? 0 : start_of(rows, d, i);
      std::size_t y = x + d - 2 * i; // wraps for a point outside, which the bounds below refuse
      while (x < n && y < m && equal(head + x, head + y)) {
        ++x;
        ++y;
      }
      rows[row + i] = static_cast<std::uint32_t>(x);
      if (x >= n && y >= m && x == n && y == m) {
        walk_back(rows, d, i, head, old_count, changed);
        return true;
      }
    }
  }
  for (std::size_t x = 0; x < n; ++x) {
    mark(changed, head + x);
  }
  for (std::size_t y = 0; y < m; ++y) {
    mark(changed, old_count + head + y);
  }
  return false;
}

MICROFMT_API bool text_diff::by_adding(span<const std::uint32_t> rows, std::size_t d, std::size_t i) noexcept {
  const std::size_t previous = (d - 1) * d / 2;
  return i == 0 || (i != d && rows[previous + i - 1] < rows[previous + i]);
}

MICROFMT_API std::size_t text_diff::start_of(span<const std::uint32_t> rows, std::size_t d, std::size_t i) noexcept {
  const std::size_t previous = (d - 1) * d / 2;
  return by_adding(rows, d, i) ? rows[previous + i] : std::size_t{rows[previous + i - 1]} + 1;
}

MICROFMT_API void text_diff::walk_back(span<const std::uint32_t> rows, std::size_t d, std::size_t i, std::size_t head,
                                       std::size_t old_count, span<std::uint32_t> changed) noexcept {
  for (; d != 0; --d) {
    const std::size_t x = start_of(rows, d, i);
    const std::size_t y = x + d - 2 * i;
    if (by_adding(rows, d, i)) {
      mark(changed, old_count + head + y - 1);
    } else {
      mark(changed, head + x - 1);
      --i;
    }
  }
}

namespace detail {

struct text_diff_printer {
  using change = text_diff::change;
  using position = text_diff::position;

  std::uint32_t number;
  bool has_number;
  bool color;

  MICROFMT_NOINLINE void unified(const text_diff &d, const sink &out) const noexcept {
    const std::size_t context = has_number ? number : 3;
    position p{};
    while (!d.at_end(p)) {
      // To the next change, and back by the context: unchanged lines are as many in both texts.
      std::size_t skipped = 0;
      while (!d.at_end(p) && d.at(p) == change::none) {
        p = d.next(p);
        ++skipped;
      }
      if (d.at_end(p)) {
        return;
      }
      const std::size_t lead = skipped < context ? skipped : context;
      const position begin{p.before - lead, p.after - lead};
      const position end = end_of_hunk(d, p, context);
      set_color(out, "\x1b[36m");
      out.write("@@ -");
      range(out, begin.before, end.before - begin.before);
      out.write(" +");
      range(out, begin.after, end.after - begin.after);
      out.write(" @@");
      set_color(out, "\x1b[0m");
      out.put('\n');
      for (p = begin; p.before != end.before || p.after != end.after; p = d.next(p)) {
        switch (d.at(p)) {
        case change::removed:
          print(out, '-', "\x1b[31m", d.old_line(p.before));
          break;
        case change::added:
          print(out, '+', "\x1b[32m", d.new_line(p.after));
          break;
        default:
          print(out, ' ', {}, d.old_line(p.before));
          break;
        }
      }
    }
  }

  /** @brief After the last change that is at most twice the context from the one before it, plus the context. */
  [[nodiscard]] MICROFMT_NOINLINE static position end_of_hunk(const text_diff &d, position p,
                                                              std::size_t context) noexcept {
    position end = p;
    std::size_t unchanged = 0;
    while (!d.at_end(p) && unchanged <= reloco::saturating_product(2U, context)) {
      unchanged = d.at(p) == change::none ? unchanged + 1 : 0;
      p = d.next(p);
      if (unchanged <= context) {
        end = p;
      }
    }
    return end;
  }

  /** @brief As in `diff -u`: 1-based, the count left out when it is 1, and the line before when it is 0. */
  MICROFMT_NOINLINE static void range(const sink &out, std::size_t first, std::size_t lines) noexcept {
    if (lines == 1) {
      microfmt::format_to(out, "{}", first + 1);
    } else {
      microfmt::format_to(out, "{},{}", lines == 0 ? first : first + 1, lines);
    }
  }

  void set_color(const sink &out, microfmt::string_view code) const noexcept {
    if (color) {
      out.write(code);
    }
  }

  MICROFMT_NOINLINE void print(const sink &out, char mark, microfmt::string_view code,
                               microfmt::string_view text) const noexcept {
    const bool ended = !text.empty() && text.back() == '\n';
    set_color(out, code);
    out.put(mark);
    out.write(ended ? text.substr(0, text.size() - 1) : text);
    if (!code.empty()) {
      set_color(out, "\x1b[0m");
    }
    out.put('\n');
    if (!ended) {
      out.write("\\ No newline at end of file\n");
    }
  }

  MICROFMT_NOINLINE void columns(const text_diff &d, const sink &out) const noexcept {
    const std::size_t width = has_number && number != 0 ? number : 40;
    position p{};
    while (!d.at_end(p)) {
      if (d.at(p) == change::none) {
        side(out, d.old_line(p.before), width, {}, true);
        out.write("   ");
        side(out, d.new_line(p.after), width, {}, false);
        out.put('\n');
        p = d.next(p);
        continue;
      }
      // A run of removed lines beside the run of added ones that follows it.
      position added = p;
      while (added.before < d.old_lines() && d.is_removed(added.before)) {
        ++added.before;
      }
      const std::size_t removed_end = added.before;
      while (p.before < removed_end || (added.after < d.new_lines() && d.is_added(added.after))) {
        const bool left = p.before < removed_end;
        const bool right = added.after < d.new_lines() && d.is_added(added.after);
        side(out, left ? d.old_line(p.before) : microfmt::string_view(), width, "\x1b[31m", true);
        out.write(left && right ? " | " : left ? " < " : " > ");
        side(out, right ? d.new_line(added.after) : microfmt::string_view(), width, "\x1b[32m", false);
        out.put('\n');
        p.before += left ? 1U : 0U;
        added.after += right ? 1U : 0U;
      }
      p = {removed_end, added.after};
    }
  }

  MICROFMT_NOINLINE void side(const sink &out, microfmt::string_view text, std::size_t width,
                              microfmt::string_view code, bool pad) const noexcept {
    if (!code.empty()) {
      set_color(out, code);
    }
    std::size_t used = 0;
    for (std::size_t i = 0; i < text.size();) {
      const reloco::utf_decoded c = reloco::decode_utf8(text, i);
      const std::size_t units = c.length;
      const bool tab = text[i] == '\t';
      const std::size_t w = tab || !c.valid ? 1U : static_cast<std::size_t>(char_width(c.code_point));
      if (used + w > width) {
        break;
      }
      if (tab) {
        out.put(' ');
      } else if (w != 0 || static_cast<unsigned char>(text[i]) >= 0x80U) {
        out.write(text.substr(i, units));
      }
      used += w;
      i += units;
    }
    if (!code.empty()) {
      set_color(out, "\x1b[0m");
    }
    for (; pad && used < width; ++used) {
      out.put(' ');
    }
  }
};

} // namespace detail

MICROFMT_API void formatter<text_diff>::format(const text_diff &d, const sink &out) const noexcept {
  const detail::text_diff_printer printer{number, has_number, color};
  if (side_by_side) {
    printer.columns(d, out);
  } else {
    printer.unified(d, out);
  }
}

MICROFMT_API void formatter<inline_diff_view>::format(const inline_diff_view &v, const sink &out) const noexcept {
  const std::size_t shorter = v.before.size() < v.after.size() ? v.before.size() : v.after.size();
  std::size_t head = 0;
  while (head < shorter && v.before[head] == v.after[head]) {
    ++head;
  }
  while (head > 0 && (inside(v.before, head) || inside(v.after, head))) {
    --head;
  }
  std::size_t tail = 0;
  while (tail < shorter - head && v.before[v.before.size() - 1 - tail] == v.after[v.after.size() - 1 - tail]) {
    ++tail;
  }
  while (tail > 0 && (inside(v.before, v.before.size() - tail) || inside(v.after, v.after.size() - tail))) {
    --tail;
  }
  out.write(v.before.substr(0, head));
  part(out, v.before.substr(head, v.before.size() - head - tail), "[-", "-]", "\x1b[31m");
  part(out, v.after.substr(head, v.after.size() - head - tail), "{+", "+}", "\x1b[32m");
  out.write(v.before.substr(v.before.size() - tail));
}

MICROFMT_API void formatter<inline_diff_view>::part(const sink &out, microfmt::string_view text,
                                                    microfmt::string_view open, microfmt::string_view close,
                                                    microfmt::string_view code) const noexcept {
  if (!text.empty()) {
    out.write(color ? code : open);
    out.write(text);
    out.write(color ? microfmt::string_view("\x1b[0m") : close);
  }
}

} // namespace microfmt
