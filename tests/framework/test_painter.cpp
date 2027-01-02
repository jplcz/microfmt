// SPDX-FileCopyrightText: 2027 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file test_painter.cpp
 * @brief Tests of `line_painter` in microfmt/test_main.hpp: the colours of a run of tests.
 */

#include <microfmt/test.hpp>
#include <microfmt/test_main.hpp>

#include <reloco/array.hpp>
#include <reloco/string.hpp>
#include <reloco/test_cases.hpp>
#include <reloco/test_random.hpp>

#include <cstddef>

namespace {

using microfmt::test::line_painter;
using microfmt::test::detail::text_collector;
using reloco::string_view;

struct row {
  string_view text;
  string_view painted;
};
constexpr reloco::array<row, 11> rows{{
    {"FAILED a.b\n", "\x1b[1;31mFAILED a.b\x1b[0m\n"},
    {"skipped a.b: why\n", "\x1b[33mskipped a.b: why\x1b[0m\n"},
    {"not checked in a.b: why\n", "\x1b[33mnot checked in a.b: why\x1b[0m\n"},
    {"reloco-test: 9 passed, 0 failed, 1 skipped\n", "\x1b[32mreloco-test: 9 passed, 0 failed, 1 skipped\x1b[0m\n"},
    {"reloco-test: 9 passed, 10 failed, 0 skipped\n", "\x1b[1;31mreloco-test: 9 passed, 10 failed, 0 skipped\x1b[0m\n"},
    {"reloco-test: 0 passed, 0 failed, 0 skipped\n", "\x1b[1;31mreloco-test: 0 passed, 0 failed, 0 skipped\x1b[0m\n"},
    {"    - left, + right:\n    @@ -1 +1 @@\n    -a\n    +b\n     c\n",
     "    - left, + right:\n\x1b[36m    @@ -1 +1 @@\x1b[0m\n\x1b[31m    -a\x1b[0m\n\x1b[32m    +b\x1b[0m\n     c\n"},
    {"  a.cpp:3: x == y\n\n", "  a.cpp:3: x == y\n\n"},
    {"runs a.b", "runs a.b"},
    {"FAILED a.b", "\x1b[1;31mFAILED a.b\x1b[0m"},
    {"", ""},
}};

RELOCO_TEST_EACH(painter, colors, rows) {
  text_collector got(t.allocator());
  {
    line_painter painter;
    painter.write(row.text, got.as_sink());
    painter.finish(got.as_sink());
  }
  RELOCO_CHECK_EQ(got.view(), row.painted);
}

/** Lines that are longer than what it keeps, in pieces of any size: nothing is lost, and the colours do not depend on
 * the pieces. */
RELOCO_TEST_RANDOM(painter, does_not_see_the_pieces, 300) {
  reloco::string text(t.allocator());
  const auto lines = static_cast<std::size_t>(any.up_to(4));
  for (std::size_t i = 0; i < lines; ++i) {
    RELOCO_REQUIRE_OK(text.try_append(any.boolean() ? string_view("FAILED ") : string_view("    +")));
    const auto more = static_cast<std::size_t>(any.up_to(2 * line_painter::held));
    for (std::size_t k = 0; k < more; ++k) {
      RELOCO_REQUIRE_OK(text.try_append("x"));
    }
    RELOCO_REQUIRE_OK(text.try_append("\n"));
  }
  RELOCO_SHOW(text);
  text_collector whole(t.allocator());
  {
    line_painter painter;
    painter.write(text, whole.as_sink());
  }
  text_collector pieces(t.allocator());
  {
    line_painter painter;
    string_view rest = text.view();
    while (!rest.empty()) {
      const auto size = any.in<std::size_t>(1, rest.size());
      painter.write(rest.substr(0, size), pieces.as_sink());
      rest = rest.substr(size);
    }
  }
  RELOCO_CHECK_EQ(pieces.view(), whole.view());
  std::size_t colors = 0;
  for (const char c : whole.view()) {
    colors += c == '\x1b' ? 1 : 0;
  }
  RELOCO_CHECK_EQ(colors, 2 * lines);
}

} // namespace
