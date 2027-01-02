// SPDX-FileCopyrightText: 2027 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file test_main.ipp
 * @brief The bodies of test_main.hpp. Included by test_main.hpp only, see MICROFMT_SHARED_PROVIDE_DEFINITIONS in
 * detail/compat.hpp.
 */

#include <algorithm>

#if RELOCO_HAS_STDIO
#include <cstdio>
#include <cstdlib>
#if RELOCO_HAS_POSIX_OS
#include <reloco/posix/terminal.hpp>
#endif
#endif

namespace microfmt::test {

/** @brief The colour of a line that begins like this, as the sequence that begins it, or nothing. */
MICROFMT_API reloco::string_view line_painter::color_of(reloco::string_view begin) noexcept {
  constexpr reloco::string_view red("\x1b[31m");
  constexpr reloco::string_view bold_red("\x1b[1;31m");
  constexpr reloco::string_view green("\x1b[32m");
  constexpr reloco::string_view yellow("\x1b[33m");
  constexpr reloco::string_view cyan("\x1b[36m");
  if (begin.starts_with("reloco-test: ")) {
    return begin.contains(" 0 failed") && !begin.contains(": 0 passed") ? green : bold_red;
  }
  if (begin.starts_with("FAILED ")) {
    return bold_red;
  }
  if (begin.starts_with("skipped ") || begin.starts_with("not checked in ")) {
    return yellow;
  }
  if (begin.starts_with("    - left, + right:")) {
    return {};
  }
  if (begin.starts_with("    -")) {
    return red;
  }
  if (begin.starts_with("    +")) {
    return green;
  }
  return begin.starts_with("    @@") ? cyan : reloco::string_view();
}

/** @brief Writes the begin of a line that is kept, in its colour. */
MICROFMT_API void line_painter::begin_line(const sink &out) noexcept {
  const reloco::string_view begin = reloco::string_view::from_bytes(begin_.as_span().first(size_).as_bytes());
  const reloco::string_view color = color_of(begin);
  out.write(color);
  out.write(begin);
  size_ = 0;
  is_open_ = true;
  is_colored_ = !color.empty();
}

/** @brief Takes the text line by line. What belongs to the begin of a line is collected; once it is full, or the line
 * ends, the line is written with its colour, and the rest of it goes straight through. The colour ends before the end
 * of the line, or a terminal that scrolls would fill the next one with it. */
MICROFMT_API void line_painter::write(reloco::string_view text, const sink &out) noexcept {
  while (!text.empty()) {
    const std::size_t end = std::min(text.find('\n'), text.size());
    const bool has_end = end != text.size();
    reloco::string_view part = text.substr(0, end);
    text = text.substr(has_end ? end + 1 : end);
    if (!is_open_) {
      const std::size_t taken = std::min(part.size(), held - size_);
      std::size_t i = 0;
      for (char &c : begin_.as_span().subspan(size_, taken)) {
        c = part[i++];
      }
      size_ += taken;
      part = part.substr(taken);
      if (size_ == held || has_end) {
        begin_line(out);
      }
    }
    out.write(part);
    if (has_end) {
      out.write(is_colored_ ? reloco::string_view("\x1b[0m\n") : reloco::string_view("\n"));
      is_open_ = false;
    }
  }
}

MICROFMT_API void line_painter::finish(const sink &out) noexcept {
  if (size_ != 0) {
    begin_line(out);
  }
  if (is_open_ && is_colored_) {
    out.write("\x1b[0m");
    is_colored_ = false;
  }
}

#if RELOCO_HAS_STDIO
namespace detail {
/** @brief Whether who reads the standard output wants colours. */
inline bool wants_colors() noexcept {
#if RELOCO_HAS_POSIX_OS
  RELOCO_UNSAFE("main has just begun, so no thread changes the environment, and the standard output is there") {
    const char *const no_color = std::getenv("NO_COLOR");
    return (no_color == nullptr || *no_color == '\0') && reloco::posix::is_terminal(reloco::c_fd::out());
  }
#else
  return false;
#endif
}

/** @brief The standard output. Each line leaves at once, as a test may end the program. */
struct standard_output {
  void write(reloco::string_view text) const noexcept {
    RELOCO_UNSAFE("fwrite reads the characters of the text, and the standard output is always there") {
      (void)std::fwrite(text.data(), 1, text.size(), stdout);
      if (text.ends_with("\n")) {
        (void)std::fflush(stdout);
      }
    }
  }
};
} // namespace detail

MICROFMT_API int run_program(const reloco::command_line &line, reloco::allocator_ref memory) noexcept {
  if (!detail::wants_colors()) {
    return reloco::test::run_program(line, memory);
  }
  static constexpr detail::standard_output out{};
  line_painter painter;
  int code = 0;
  {
    auto put = [&painter](reloco::string_view text) noexcept {
      painter.write(text, sink::to<&detail::standard_output::write>(out));
    };
    code = reloco::test::run_program(line, reloco::test::run_options(put, memory));
  }
  painter.finish(sink::to<&detail::standard_output::write>(out));
  return code;
}
#endif

} // namespace microfmt::test
