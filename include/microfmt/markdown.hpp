// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file markdown.hpp @brief Markdown document-writing helpers. */

#include "formatters/hexdump.hpp"
#include "microfmt.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <reloco/optional_ref.hpp>
#include <reloco/type_id.hpp>
#include <string_view>
#include <utility>

namespace microfmt::md {

// ============================================================================
// Table Column Specifications
// ============================================================================

enum class align : uint8_t { left, center, right };

struct MICROFMT_API_CLASS RELOCO_POINTER column {
  microfmt::string_view title{};
  size_t min_width{0};
  align alignment{align::left};
};

enum class admonition : uint8_t { note, tip, important, warning, caution };

class writer;

template <typename Callable>
writer &details(writer &w RELOCO_LIFETIMEBOUND, microfmt::string_view summary, Callable &&body,
                bool open = false) noexcept;

// ============================================================================
// Markdown Document Writer (Zero Allocation)
// ============================================================================

class MICROFMT_API_CLASS writer {
public:
  explicit constexpr writer(const sink &out) noexcept : m_sink(out) {}

  // ------------------------------------------------------------------------
  // Raw Output & Formatting Primitives
  // ------------------------------------------------------------------------

  writer &write(microfmt::string_view sv) & noexcept RELOCO_LIFETIMEBOUND {
    m_sink.write(sv);
    return *this;
  }

  writer &put(char c) & noexcept RELOCO_LIFETIMEBOUND {
    m_sink.put(c);
    return *this;
  }

  writer &newline() & noexcept RELOCO_LIFETIMEBOUND {
    m_sink.put('\n');
    return *this;
  }

  writer &pad(char c, size_t count) & noexcept RELOCO_LIFETIMEBOUND {
    for (size_t i = 0; i < count; ++i) {
      m_sink.put(c);
    }
    return *this;
  }

  template <typename... Args> writer &print(microfmt::string_view fmt, const Args &...args) & noexcept {
    format_to(m_sink, fmt, args...);
    return *this;
  }

  template <typename... Args>
  writer &println(microfmt::string_view fmt, const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    format_to(m_sink, fmt, args...);
    m_sink.put('\n');
    return *this;
  }

  // ------------------------------------------------------------------------
  // Headings & Dividers
  // ------------------------------------------------------------------------

  template <typename... Args>
  writer &heading(uint8_t level, microfmt::string_view fmt, const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    const uint8_t clamped = std::clamp<uint8_t>(level, 1, 6);
    pad('#', clamped);
    put(' ');
    format_to(m_sink, fmt, args...);
    return newline();
  }

  writer &h1(microfmt::string_view title) & noexcept RELOCO_LIFETIMEBOUND { return heading(1, "{}", title); }
  writer &h2(microfmt::string_view title) & noexcept RELOCO_LIFETIMEBOUND { return heading(2, "{}", title); }
  writer &h3(microfmt::string_view title) & noexcept RELOCO_LIFETIMEBOUND { return heading(3, "{}", title); }
  writer &h4(microfmt::string_view title) & noexcept RELOCO_LIFETIMEBOUND { return heading(4, "{}", title); }

  writer &horizontal_rule() & noexcept RELOCO_LIFETIMEBOUND { return write("---\n"); }

  // ------------------------------------------------------------------------
  // Code Blocks
  // ------------------------------------------------------------------------

  writer &code_block_begin(microfmt::string_view lang = "") & noexcept RELOCO_LIFETIMEBOUND {
    write("```");
    if (!lang.empty()) {
      write(lang);
    }
    return newline();
  }

  writer &code_block_end() & noexcept RELOCO_LIFETIMEBOUND { return write("```\n"); }

  template <typename Callable>
  writer &code_block(microfmt::string_view lang, Callable &&body) & noexcept RELOCO_LIFETIMEBOUND {
    code_block_begin(lang);
    body(*this);
    return code_block_end();
  }

  // ------------------------------------------------------------------------
  // Blockquotes & Lists
  // ------------------------------------------------------------------------

  template <typename... Args>
  writer &blockquote(microfmt::string_view fmt, const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    write("> ");
    format_to(m_sink, fmt, args...);
    return newline();
  }

  template <typename... Args>
  writer &list_item(microfmt::string_view fmt, const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    write("- ");
    format_to(m_sink, fmt, args...);
    return newline();
  }

  template <typename... Args>
  writer &numbered_item(size_t index, microfmt::string_view fmt, const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    format_to(m_sink, "{}. ", index);
    format_to(m_sink, fmt, args...);
    return newline();
  }

  // ------------------------------------------------------------------------
  // Tables
  // ------------------------------------------------------------------------

  writer &table_header(span<const column> cols) & noexcept RELOCO_LIFETIMEBOUND {
    if (cols.empty())
      return *this;

    // Row 1: Header names
    put('|');
    for (const auto &col : cols) {
      put(' ');
      const size_t width = std::max(col.min_width, col.title.size());
      write(col.title);
      pad(' ', width - col.title.size());
      write(" |");
    }
    newline();

    // Row 2: Alignment delimiters
    put('|');
    for (const auto &col : cols) {
      put(' ');
      const size_t width = std::max(col.min_width, col.title.size());
      switch (col.alignment) {
      case align::center:
        put(':');
        pad('-', width >= 2 ? width - 2 : 1);
        put(':');
        break;
      case align::right:
        pad('-', width >= 1 ? width - 1 : 1);
        put(':');
        break;
      case align::left:
      default:
        put(':');
        pad('-', width >= 1 ? width - 1 : 1);
        break;
      }
      write(" |");
    }
    return newline();
  }

  writer &table_row_begin() & noexcept RELOCO_LIFETIMEBOUND {
    put('|');
    return *this;
  }

  writer &table_cell(microfmt::string_view content, const column &col) & noexcept RELOCO_LIFETIMEBOUND {
    put(' ');
    const size_t width = std::max(col.min_width, col.title.size());
    const size_t len = content.size();

    if (len >= width) {
      write(content);
    } else {
      const size_t pad_total = width - len;
      switch (col.alignment) {
      case align::right:
        pad(' ', pad_total);
        write(content);
        break;
      case align::center: {
        const size_t left = pad_total / 2;
        const size_t right = pad_total - left;
        pad(' ', left);
        write(content);
        pad(' ', right);
        break;
      }
      case align::left:
      default:
        write(content);
        pad(' ', pad_total);
        break;
      }
    }
    write(" |");
    return *this;
  }

  template <size_t ScratchSize = 128, typename... Args>
  writer &table_cell_fmt(const column &col, microfmt::string_view fmt,
                         const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    buffer_sink<ScratchSize> scratch;
    format_to(scratch.as_sink(), fmt, args...);
    return table_cell(scratch.view(), col);
  }

  writer &table_row_end() & noexcept RELOCO_LIFETIMEBOUND { return newline(); }

  [[nodiscard]] constexpr sink get_sink() const & noexcept RELOCO_LIFETIMEBOUND { return m_sink; }

  [[nodiscard]] constexpr sink get_sink() const && = delete;

  template <typename... Args>
  writer &task_item(bool checked, microfmt::string_view fmt, const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    write(checked ? "- [x] " : "- [ ] ");
    format_to(m_sink, fmt, args...);
    return newline();
  }

  template <typename... Args>
  writer &nested_list_item(uint8_t indent_level, microfmt::string_view fmt,
                           const Args &...args) & noexcept RELOCO_LIFETIMEBOUND {
    pad(' ', static_cast<size_t>(indent_level) * 2);
    write("- ");
    format_to(m_sink, fmt, args...);
    return newline();
  }

  template <typename Callable> writer &alert(admonition type, Callable &&body) & noexcept RELOCO_LIFETIMEBOUND {
    switch (type) {
    case admonition::note:
      write("> [!NOTE]\n");
      break;
    case admonition::tip:
      write("> [!TIP]\n");
      break;
    case admonition::important:
      write("> [!IMPORTANT]\n");
      break;
    case admonition::warning:
      write("> [!WARNING]\n");
      break;
    case admonition::caution:
      write("> [!CAUTION]\n");
      break;
    }
    // Custom indented blockquote writer proxy
    body(*this);
    return newline();
  }

  template <typename... Args>
  writer &hexdump_block(microfmt::string_view summary, span<const uint8_t> data) & noexcept RELOCO_LIFETIMEBOUND {
    return details(*this, summary, [&data](writer &w) {
      w.code_block("text", [&data](writer &cw) { format_to(cw.get_sink(), "{}", microfmt::hexdump(data)); });
    });
  }

private:
  sink m_sink;
};

// Bold, Italic, Strikethrough, Inline Code, Hyperlink, and Badges
struct MICROFMT_API_CLASS RELOCO_POINTER bold_view {
  microfmt::string_view text;
};
struct MICROFMT_API_CLASS RELOCO_POINTER italic_view {
  microfmt::string_view text;
};
struct MICROFMT_API_CLASS RELOCO_POINTER strike_view {
  microfmt::string_view text;
};
struct MICROFMT_API_CLASS RELOCO_POINTER code_view {
  microfmt::string_view text;
};
struct MICROFMT_API_CLASS RELOCO_POINTER link_view {
  microfmt::string_view label;
  microfmt::string_view url;
};
struct MICROFMT_API_CLASS RELOCO_POINTER image_view {
  microfmt::string_view alt;
  microfmt::string_view url;
};

[[nodiscard]] constexpr bold_view bold(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept { return {s}; }
[[nodiscard]] constexpr italic_view italic(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept { return {s}; }
[[nodiscard]] constexpr strike_view strike(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept { return {s}; }
[[nodiscard]] constexpr code_view code(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept { return {s}; }
[[nodiscard]] constexpr link_view link(microfmt::string_view label RELOCO_LIFETIMEBOUND,
                                       microfmt::string_view url RELOCO_LIFETIMEBOUND) noexcept {
  return {label, url};
}
[[nodiscard]] constexpr image_view image(microfmt::string_view alt RELOCO_LIFETIMEBOUND,
                                         microfmt::string_view url RELOCO_LIFETIMEBOUND) noexcept {
  return {alt, url};
}

} // namespace microfmt::md

template <> struct microfmt::formatter<microfmt::md::bold_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const microfmt::md::bold_view &v, const sink &out) const noexcept {
    out.write("**");
    out.write(v.text);
    out.write("**");
  }
};

template <> struct microfmt::formatter<microfmt::md::code_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const microfmt::md::code_view &v, const sink &out) const noexcept {
    out.put('`');
    out.write(v.text);
    out.put('`');
  }
};

template <> struct microfmt::formatter<microfmt::md::italic_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const microfmt::md::italic_view &v, const sink &out) const noexcept {
    out.put('_');
    out.write(v.text);
    out.put('_');
  }
};

template <> struct microfmt::formatter<microfmt::md::strike_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const microfmt::md::strike_view &v, const sink &out) const noexcept {
    out.write("~~");
    out.write(v.text);
    out.write("~~");
  }
};

template <> struct microfmt::formatter<microfmt::md::link_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const microfmt::md::link_view &v, const sink &out) const noexcept {
    out.put('[');
    out.write(v.label);
    out.write("](");
    out.write(v.url);
    out.put(')');
  }
};

template <> struct microfmt::formatter<microfmt::md::image_view> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const microfmt::md::image_view &v, const sink &out) const noexcept {
    out.write("![");
    out.write(v.alt);
    out.write("](");
    out.write(v.url);
    out.put(')');
  }
};

namespace microfmt::md {

// ============================================================================
// Collapsible Details Guard (RAII)
// ============================================================================

class MICROFMT_API_CLASS RELOCO_POINTER details_guard {
public:
  explicit details_guard(writer &w RELOCO_LIFETIMEBOUND, microfmt::string_view summary, bool open = false) noexcept;
  ~details_guard() noexcept;

  details_guard(const details_guard &) = delete;
  details_guard &operator=(const details_guard &) = delete;
  details_guard(details_guard &&o) noexcept : m_writer(o.m_writer.take()) {}

  /** @brief The writer, lent through the guard while it holds it (Rust: writing through the guard). */
  [[nodiscard]] writer &out() & noexcept RELOCO_LIFETIMEBOUND { return m_writer.value(); }

private:
  reloco::optional_ref<writer> m_writer; // empty once moved from
};

// ============================================================================
// details_guard Implementation
// ============================================================================

inline details_guard::details_guard(writer &w, microfmt::string_view summary, bool open) noexcept : m_writer(w) {
  w.write(open ? microfmt::string_view("<details open>\n<summary>") : microfmt::string_view("<details>\n<summary>"));
  w.write(summary);
  w.write("</summary>\n\n");
}

inline details_guard::~details_guard() noexcept {
  if (m_writer.has_value()) {
    m_writer.value().write("\n</details>\n\n");
  }
}

template <typename Callable>
inline writer &details(writer &w, microfmt::string_view summary, Callable &&body, bool open) noexcept {
  {
    details_guard guard(w, summary, open);
    body(guard.out()); // the guard holds w: the body writes through it
  }
  return w;
}

template <size_t NumCols> class RELOCO_POINTER table_writer {
public:
  table_writer(writer &w RELOCO_LIFETIMEBOUND, span<const column> cols RELOCO_LIFETIMEBOUND) noexcept
      : m_writer(w), m_cols(cols) {
    m_writer.table_header(m_cols);
  }

  template <typename... Cells> table_writer &row(const Cells &...cells) & noexcept RELOCO_LIFETIMEBOUND {
    m_writer.table_row_begin();
    size_t col_idx = 0;
    auto format_cell = [this, &col_idx](const auto &cell) {
      if constexpr (std::is_convertible_v<decltype(cell), microfmt::string_view>) {
        m_writer.table_cell(static_cast<microfmt::string_view>(cell), m_cols[col_idx++]);
      } else {
        m_writer.table_cell_fmt(m_cols[col_idx++], "{}", cell);
      }
    };
    (format_cell(cells), ...);
    m_writer.table_row_end();
    return *this;
  }

private:
  writer &m_writer;
  span<const column> m_cols;
};

} // namespace microfmt::md

// See <reloco/type_id.hpp> for the full RELOCO_TYPE_ID_NAME rationale;
// defined here, alongside column's/align's/admonition's own definitions.
RELOCO_TYPE_ID_NAME(microfmt::md::column, "microfmt::md::column");
RELOCO_TYPE_ID_NAME(microfmt::md::align, "microfmt::md::align");
RELOCO_TYPE_ID_NAME(microfmt::md::admonition, "microfmt::md::admonition");