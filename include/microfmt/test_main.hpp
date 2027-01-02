// SPDX-FileCopyrightText: 2027 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file test_main.hpp
 * @brief A program of tests, as `reloco/test_main.hpp` makes one, that prints in colours on a terminal.
 *
 * @code
 * #include <microfmt/test_main.hpp>
 *
 * MICROFMT_TEST_MAIN();
 * @endcode
 *
 * The options are those of reloco (`--help`). There are no colours if the output goes to a file or another program, if
 * the environment has a `NO_COLOR`, and on Windows.
 *
 * `line_painter` does the same for other outputs, such as a serial port.
 */

#include "microfmt.hpp"

#include <reloco/array.hpp>
#include <reloco/fmt.hpp>
#include <reloco/string_view.hpp>
#include <reloco/test_main.hpp>

#include <cstddef>

namespace microfmt::test {

/**
 * @brief Gives the lines of a run of tests colours, by how they begin: failures red, what was skipped yellow, the lines
 * of a patch red and green, and the last line by how it went.
 *
 * The begin of a line is kept until it is clear what it is, at most `held` characters, so text without an end of a line
 * appears late. `finish` writes what is left.
 */
class line_painter {
public:
  /** @brief Takes text in pieces of any size, and writes it to @p out. */
  MICROFMT_API void write(reloco::string_view text, const sink &out) noexcept;
  /** @brief Writes the begin of a line that has no end yet. */
  MICROFMT_API void finish(const sink &out) noexcept;

  /** @brief The characters that are kept. The last line, whose colour its end decides, fits. */
  static constexpr std::size_t held = 80;

private:
  MICROFMT_API void begin_line(const sink &out) noexcept;
  [[nodiscard]] MICROFMT_API static reloco::string_view color_of(reloco::string_view begin) noexcept;

  reloco::array<char, held> begin_{}; ///< Of the line that is written, until its colour is known.
  std::size_t size_{0};
  bool is_open_{false};    ///< The begin of the line is written, and its end is not.
  bool is_colored_{false}; ///< And it has a colour, which has to end with it.
};

#if RELOCO_HAS_STDIO
/** @brief `reloco::test::run_program`, in colours if the standard output is a terminal. */
[[nodiscard]] MICROFMT_API int run_program(const reloco::command_line &line, reloco::allocator_ref memory) noexcept;
#endif

} // namespace microfmt::test

#if RELOCO_HAS_STDIO
/** @brief The `main` of a program of tests. Its memory is that of `reloco::default_allocator()`. */
#define MICROFMT_TEST_MAIN()                                                                                           \
  int main(int argc, char **argv) {                                                                                    \
    RELOCO_UNSAFE("the arguments of main") {                                                                           \
      return ::microfmt::test::run_program(::reloco::command_line(argc, argv), ::reloco::default_allocator());         \
    }                                                                                                                  \
  }                                                                                                                    \
  static_assert(true, "a semicolon follows")
#endif

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "test_main.ipp"
#endif
