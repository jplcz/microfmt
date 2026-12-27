// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file table.hpp
 * @brief Tables whose columns are as wide as their longest cell, for terminals, logs and Markdown.
 *
 * @code
 * const reloco::array<microfmt::table_column, 3> columns{{{"task"}, {"prio", text_align::right},
 *                                                         {"cpu %", text_align::right, 0, ".1f"}}};
 * microfmt::format_to(out, "{}", microfmt::table(columns, rows.as_span()));   // rows: tuples, one element per column
 * // +------+------+-------+
 * // | task | prio | cpu % |
 * // +------+------+-------+
 * // | idle |    0 |  97.5 |
 * // +------+------+-------+
 * microfmt::table(columns, tasks.as_span(), [](const task &t, std::size_t column, const sink &out) noexcept { ... });
 * @endcode
 *
 * | Spec | Style |
 * |---|---|
 * | `{}` | ASCII borders, as above |
 * | `{:u}` | the same with Unicode box characters |
 * | `{:m}` | a Markdown table (`\|` in a cell is escaped) |
 * | `{:p}` | plain: columns two spaces apart, no lines |
 * | `n` added | without the titles |
 *
 * Nothing is allocated or stored: every cell is formatted once to find the widths and again to print it, so a cell must
 * give the same text each time. Widths are terminal columns (`text_width.hpp`): wide characters, combining marks and
 * colors come out right. A line break or tab within a cell becomes a space. A table ends with a line break.
 */

#include "../microfmt.hpp"
#include "styled.hpp"
#include "text_width.hpp"

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

namespace microfmt {

/** @brief How to show one column. */
struct MICROFMT_API_CLASS RELOCO_POINTER table_column {
  microfmt::string_view title{};
  text_align align{text_align::left};
  std::uint32_t max_width{0};   ///< Longer cells are cut and end in `…` (ASCII: `~`); 0 for no limit.
  microfmt::string_view spec{}; ///< The format spec for cells that are elements of a tuple.
};

namespace detail::table {

/** @brief Prints the element of a tuple row that belongs to the column, with the column's spec. */
struct tuple_cell {
  template <typename Row, std::size_t... I>
  static void pick(const Row &row, std::size_t column, microfmt::string_view spec, const sink &out,
                   std::index_sequence<I...>) noexcept {
    using std::get;
    (void)((I == column ? (one(get<I>(row), spec, out), true) : false) || ...);
  }
  template <typename T> static void one(const T &value, microfmt::string_view spec, const sink &out) noexcept {
    detail::element_formatter<detail::microfmt_remove_cvref_t<detail::fix_type_t<T>>> f;
    format_parse_context ctx(spec);
    f.parse(ctx);
    f.format(value, out);
  }
};

/** @brief Passes a cell on: control characters as spaces, `|` escaped for Markdown, and no more than a width. */
class RELOCO_POINTER cell_writer {
public:
  cell_writer(const sink &out RELOCO_LIFETIMEBOUND, std::size_t limit, bool markdown) noexcept
      : out_(out), limit_(limit), markdown_(markdown) {}
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&cell_writer::write>(*this); }

  MICROFMT_API void write(microfmt::string_view text) noexcept;
  [[nodiscard]] std::size_t shown() const noexcept { return shown_; }

private:
  const sink &out_;
  terminal_scanner scanner_{};
  std::size_t limit_;
  std::size_t used_{0};
  std::size_t shown_{0};
  bool markdown_;
};

/** @brief Counts what cell_writer would print, without a limit. */
class cell_width {
public:
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&cell_width::write>(*this); }
  MICROFMT_API void write(microfmt::string_view text) noexcept;
  [[nodiscard]] std::size_t width() const noexcept { return width_; }

private:
  terminal_scanner scanner_{};
  std::size_t width_{0};
};

} // namespace detail::table

/** @brief A table to print; made by `table`. */
template <std::size_t Columns, typename Row, typename Cell> struct RELOCO_POINTER table_view {
  const reloco::array<table_column, Columns> &columns;
  span<const Row> rows;
  Cell cell;
};

/** @brief A table of @p rows; `cell(row, column, out)` prints one cell and must be noexcept. */
template <std::size_t Columns, typename Row, typename Cell>
[[nodiscard]] constexpr table_view<Columns, std::remove_const_t<Row>, Cell>
table(const reloco::array<table_column, Columns> &columns RELOCO_LIFETIMEBOUND, span<Row> rows RELOCO_LIFETIMEBOUND,
      Cell cell) noexcept {
  static_assert(std::is_nothrow_invocable_v<const Cell &, const Row &, std::size_t, const sink &>,
                "table: the cell function must be callable noexcept with (const Row &, std::size_t, const sink &)");
  return {columns, rows, cell};
}
/** @brief A table of tuples with an element for each column. */
template <std::size_t Columns, typename Row>
[[nodiscard]] constexpr table_view<Columns, std::remove_const_t<Row>, detail::table::tuple_cell>
table(const reloco::array<table_column, Columns> &columns RELOCO_LIFETIMEBOUND,
      span<Row> rows RELOCO_LIFETIMEBOUND) noexcept {
  static_assert(std::tuple_size<std::remove_const_t<Row>>::value == Columns,
                "table: a row has one element for each column");
  return {columns, rows, {}};
}

template <std::size_t Columns, typename Row, typename Cell> struct formatter<table_view<Columns, Row, Cell>> {
  enum class style : std::uint8_t { ascii, unicode, markdown, plain };
  style look{style::ascii};
  bool titles{true};

  constexpr void parse(format_parse_context &ctx) noexcept {
    for (char c = ctx.front(); c != '\0' && c != '}'; c = ctx.front()) {
      if (c == 'u') {
        look = style::unicode;
      } else if (c == 'm') {
        look = style::markdown;
      } else if (c == 'p') {
        look = style::plain;
      } else if (c == 'n') {
        titles = false;
      } else {
        return;
      }
      ctx.consume();
    }
  }

  void format(const table_view<Columns, Row, Cell> &view, const sink &out) const noexcept {
    const bool with_titles = titles || look == style::markdown; // Markdown has no table without them
    reloco::array<std::size_t, Columns> widths{};
    for (std::size_t c = 0; c < Columns; ++c) {
      widths[c] = look == style::markdown ? 3 : 0; // room for `---`
      if (with_titles) {
        widen(widths[c], view.columns[c], text_width(view.columns[c].title));
      }
      for (const Row &row : view.rows) {
        widen(widths[c], view.columns[c], measure(view, row, c));
      }
    }
    const bool lines = look == style::ascii || look == style::unicode;
    if (lines) {
      rule(widths, out, 0);
    }
    if (with_titles) {
      print_row(out, widths, view,
                [&view](std::size_t c, const sink &to) noexcept { to.write(view.columns[c].title); });
      if (lines) {
        rule(widths, out, 1);
      } else if (look == style::markdown) {
        markdown_rule(widths, view.columns, out);
      }
    }
    for (const Row &row : view.rows) {
      print_row(out, widths, view,
                [&view, &row](std::size_t c, const sink &to) noexcept { print_cell(view, row, c, to); });
    }
    if (lines) {
      rule(widths, out, 2);
    }
  }

private:
  using view_type = table_view<Columns, Row, Cell>;

  static void print_cell(const view_type &view, const Row &row, std::size_t c, const sink &to) noexcept {
    if constexpr (std::is_same_v<Cell, detail::table::tuple_cell>) {
      Cell::pick(row, c, view.columns[c].spec, to, std::make_index_sequence<Columns>{});
    } else {
      view.cell(row, c, to);
    }
  }
  [[nodiscard]] MICROFMT_NOINLINE static std::size_t measure(const view_type &view, const Row &row,
                                                             std::size_t c) noexcept {
    detail::table::cell_width w;
    print_cell(view, row, c, w.as_sink());
    return w.width();
  }
  static void widen(std::size_t &width, const table_column &column, std::size_t to) noexcept {
    if (column.max_width != 0 && to > column.max_width) {
      to = column.max_width;
    }
    width = to > width ? to : width;
  }
  static void repeat(const sink &out, microfmt::string_view what, std::size_t times) noexcept {
    for (std::size_t i = 0; i < times; ++i) {
      out.write(what);
    }
  }

  template <typename Print>
  [[nodiscard]] MICROFMT_NOINLINE static std::size_t printed_width(const Print &print) noexcept {
    detail::table::cell_width w;
    print(w.as_sink());
    return w.width();
  }
  template <typename Print>
  MICROFMT_NOINLINE void cell(const sink &out, std::size_t room, text_align align, bool last,
                              const Print &print) const noexcept {
    const std::size_t width = printed_width(print);
    const bool fits = width <= room;
    const std::size_t pad = fits ? room - width : 0;
    const std::size_t before = align == text_align::left ? 0 : align == text_align::right ? pad : pad / 2;
    repeat(out, " ", before);
    // Cut: one column for the mark, and a space if a wide character left one over.
    detail::table::cell_writer w(out, fits ? room : room - 1, look == style::markdown);
    print(w.as_sink());
    if (!fits) {
      out.write(look == style::unicode ? microfmt::string_view("…") : microfmt::string_view("~"));
      repeat(out, " ", room - 1 - w.shown());
    }
    if (look != style::plain || !last) {
      repeat(out, " ", pad - before);
      out.write(look == style::plain ? "  " : " ");
    }
  }

  template <typename Print>
  MICROFMT_NOINLINE void print_row(const sink &out, const reloco::array<std::size_t, Columns> &widths,
                                   const view_type &view, const Print &print) const noexcept {
    const microfmt::string_view bar = look == style::unicode ? "│" : "|";
    for (std::size_t c = 0; c < Columns; ++c) {
      const bool last = c + 1 == Columns;
      if (look != style::plain) {
        out.write(bar);
        out.put(' ');
      }
      cell(out, widths[c], view.columns[c].align, last, [&print, c](const sink &to) noexcept { print(c, to); });
    }
    if (look != style::plain) {
      out.write(bar);
    }
    out.put('\n');
  }

  /** @brief The line above (0), below the titles (1) or below the table (2). */
  MICROFMT_NOINLINE void rule(const reloco::array<std::size_t, Columns> &widths, const sink &out,
                              std::size_t where) const noexcept {
    static constexpr reloco::array<reloco::array<microfmt::string_view, 3>, 3> corners{
        {{{"┌", "┬", "┐"}}, {{"├", "┼", "┤"}}, {{"└", "┴", "┘"}}}};
    const bool ascii = look == style::ascii;
    for (std::size_t c = 0; c < Columns; ++c) {
      out.write(ascii ? microfmt::string_view("+") : corners[where][c == 0 ? 0 : 1]);
      repeat(out, ascii ? "-" : "─", widths[c] + 2);
    }
    out.write(ascii ? microfmt::string_view("+") : corners[where][2]);
    out.put('\n');
  }

  static void markdown_rule(const reloco::array<std::size_t, Columns> &widths,
                            const reloco::array<table_column, Columns> &columns, const sink &out) noexcept {
    for (std::size_t c = 0; c < Columns; ++c) {
      const text_align align = columns[c].align;
      out.write(align == text_align::center ? "|:" : "|-");
      repeat(out, "-", widths[c]);
      out.put(align == text_align::left ? '-' : ':');
    }
    out.write("|\n");
  }
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "table.ipp"
#endif
