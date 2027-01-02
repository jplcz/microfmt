// SPDX-FileCopyrightText: 2027 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file test_printer.cpp
 * @brief Tests of microfmt/test.hpp: how a failed check prints values, and the checks of formatted texts.
 */

#include <microfmt/test.hpp>

#include <microfmt/formatters/reloco.hpp>
#include <microfmt/formatters/reloco_net.hpp>

#include <reloco/array.hpp>
#include <reloco/duration.hpp>
#include <reloco/expected.hpp>
#include <reloco/optional.hpp>
#include <reloco/rc.hpp>
#include <reloco/span.hpp>
#include <reloco/string.hpp>
#include <reloco/test_cases.hpp>
#include <reloco/test_faults.hpp>
#include <reloco/test_negative.hpp>
#include <reloco/unique_ptr.hpp>
#include <reloco/vector.hpp>

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>

namespace {

using reloco::string_view;
using reloco::test::context;
using reloco::test::output;

/** A type with a formatter. */
struct point {
  int x;
  int y;
  friend bool operator==(const point &a, const point &b) noexcept { return a.x == b.x && a.y == b.y; }
};
/** And one without. */
struct secret {
  int key;
};
enum class color : std::uint8_t { red, green };
enum class level : std::uint8_t { low = 7 };
/** With a `Debug` and a `Display`, of which a test prints the first. */
struct both_ways {};
/** With a formatter and a `show`. */
struct shown {};

} // namespace

template <> struct microfmt::formatter<point> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const point &p, const sink &out) const noexcept { microfmt::format_to(out, "<{} {}>", p.x, p.y); }
};
template <> struct microfmt::formatter<color> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const color &c, const sink &out) const noexcept { out.write(c == color::red ? "red" : "green"); }
};
template <> struct microfmt::formatter<shown> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const shown &, const sink &out) const noexcept { out.write("by the formatter"); }
};
template <> struct reloco::test::show<shown> {
  static void write(const output &out, const shown &) noexcept { out.text("by show"); }
};
template <> struct reloco::Debug<both_ways> {
  static void format(const both_ways &, const reloco::sink &out) noexcept { out.write("debug"); }
};
template <> struct reloco::Display<both_ways> {
  static void format(const both_ways &, const reloco::sink &out) noexcept { out.write("display"); }
};

namespace {

/** What a failed check prints for a value. */
template <typename T> reloco::string printed(const context &t, const T &value) noexcept {
  reloco::string text(t.calm_allocator());
  auto keep = [&](string_view s) noexcept { RELOCO_CHECK_OK(text.try_append(s)); };
  microfmt::test::printer::print(output(keep), value);
  return text;
}

RELOCO_TEST(printer, what_reloco_prints) {
  RELOCO_CHECK_EQ(printed(t, 42), "42");
  RELOCO_CHECK_EQ(printed(t, true), "true");
  RELOCO_CHECK_EQ(printed(t, 'x'), "'x'");
  RELOCO_CHECK_EQ(printed(t, "a\n"), "\"a\\n\"");
  RELOCO_CHECK_EQ(printed(t, nullptr), "nullptr");
  RELOCO_CHECK_EQ(printed(t, reloco::error::timed_out), "error::timed_out");
  RELOCO_CHECK_EQ(printed(t, level::low), "7");
  RELOCO_CHECK_EQ(printed(t, std::byte{0x0f}), "0x0f");
  RELOCO_CHECK_EQ(printed(t, secret{5}), "(4 bytes)");
}

RELOCO_TEST(printer, what_has_a_formatter) {
  RELOCO_CHECK_EQ(printed(t, point{1, -2}), "<1 -2>");
  RELOCO_CHECK_EQ(printed(t, color::green), "green");
  RELOCO_CHECK_EQ(printed(t, both_ways{}), "debug");
  RELOCO_CHECK_EQ(printed(t, shown{}), "by show");
  RELOCO_CHECK_EQ(printed(t, reloco::duration::from_millis(20)), "0.020000000s");
  RELOCO_CHECK_EQ(printed(t, reloco::net::ipv4_address(10, 0, 0, 1)), "10.0.0.1");
}

RELOCO_TEST(printer, what_is_inside) {
  RELOCO_CHECK_EQ(printed(t, reloco::array<point, 2>{{{1, 2}, {3, 4}}}), "[<1 2>, <3 4>]");
  RELOCO_CHECK_EQ(printed(t, reloco::optional<point>(point{1, 2})), "<1 2>");
  RELOCO_CHECK_EQ(printed(t, reloco::optional<point>()), "nothing");
  RELOCO_CHECK_EQ(printed(t, reloco::result<point>(point{1, 2})), "<1 2>");
  RELOCO_CHECK_EQ(printed(t, std::pair<color, secret>(color::red, secret{1})), "(red, (4 bytes))");
  RELOCO_CHECK_EQ(printed(t, std::tuple<point, color, string_view>(point{1, 2}, color::red, "a")),
                  "(<1 2>, red, \"a\")");
  RELOCO_CHECK_EQ(printed(t, std::tuple<>()), "()");
  reloco::vector<reloco::optional<color>> v(t.allocator());
  RELOCO_REQUIRE_OK(v.try_push_back(color::red));
  RELOCO_REQUIRE_OK(v.try_push_back(reloco::nullopt));
  RELOCO_CHECK_EQ(printed(t, v), "[red, nothing]");
}

/** What they point to has no formatter, so those of the smart pointers would not compile. */
RELOCO_TEST(printer, smart_pointers) {
  const auto p = reloco::unique_ptr<secret>::try_allocate(t.allocator(), secret{1});
  RELOCO_REQUIRE_OK(p);
  RELOCO_CHECK(printed(t, *p).view().starts_with("0x"));
  const auto q = reloco::try_allocate_rc<secret>(t.allocator(), secret{1});
  RELOCO_REQUIRE_OK(q);
  RELOCO_CHECK(printed(t, *q).view().starts_with("0x"));
}

RELOCO_TEST(printer, bytes) {
  const reloco::array<std::uint8_t, 3> few{{0xde, 0xad, 0x01}};
  RELOCO_CHECK_EQ(printed(t, few), "[de ad 01]");
  RELOCO_CHECK_EQ(printed(t, reloco::span<const std::uint8_t>()), "[]");
  reloco::array<std::byte, 18> more{};
  more[0] = std::byte{'A'};
  more[17] = std::byte{0xff};
  RELOCO_CHECK_EQ(printed(t, more), "18 bytes\n"
                                    "        0000: 41 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 |A...............|\n"
                                    "        0010: 00 ff                                           |..|");
  const reloco::array<std::byte, 16> line{};
  RELOCO_CHECK_EQ(printed(t, line), "[00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00]");
  const reloco::array<std::byte, 256> all{};
  RELOCO_CHECK(!printed(t, all).view().ends_with("..."));
  const reloco::array<std::byte, 257> too_many{};
  RELOCO_CHECK(printed(t, too_many).view().ends_with("|................|\n        ..."));
}

/** The checks use it, and say what was compared. */
RELOCO_TEST_MUST_FAIL(checks, compare, "    left:  <1 2>\n    right: <1 3>\n") {
  RELOCO_CHECK_EQ((point{1, 2}), (point{1, 3}));
}
RELOCO_TEST_MUST_FAIL(checks, notes, "note: at <5 6>\n") { RELOCO_CHECK(false, "at", point{5, 6}); }

struct row {
  string_view expected;
  int value;
};
constexpr reloco::array<row, 2> rows{{{"0x2a", 42}, {"0x0", 0}}};
RELOCO_TEST_EACH(formats, each_row, rows) { MICROFMT_CHECK_FMT(row.expected, "{:#x}", row.value); }

RELOCO_TEST(formats, holds) {
  RELOCO_CHECK(MICROFMT_CHECK_FMT("<1 2> and 3", "{} and {}", point{1, 2}, 3));
  MICROFMT_CHECK_FMT("nothing to fill in", "nothing to fill in");
  MICROFMT_REQUIRE_FMT("", "{}", "");
}
RELOCO_TEST_MUST_FAIL(formats, says_both,
                      "\"0x2b\" == format(\"{:#x}\", 42)\n    left:  \"0x2b\"\n    right: \"0x2a\"\n") {
  RELOCO_CHECK(!MICROFMT_CHECK_FMT("0x2b", "{:#x}", 42));
}
RELOCO_TEST_MUST_FAIL(formats, gives_a_patch, "     a\n    -b\n    +c\n") {
  MICROFMT_CHECK_FMT("a\nb\n", "a\n{}\n", 'c');
}
RELOCO_TEST_MUST_FAIL(formats, ends_the_test, "\"a\" == format(\"b\")") {
  MICROFMT_REQUIRE_FMT("a", "b");
  RELOCO_FAIL("it goes on");
}

/** Memory that fails in the test is none of the check's business. */
RELOCO_TEST_EVERY_FAULT(formats, without_memory) {
  MICROFMT_CHECK_FMT("a text that does not fit into the string itself: 1", "a text that does not fit into {}: {}",
                     "the string itself", 1);
  reloco::string text(t.allocator());
  RELOCO_FAULT_EXPECT(text.try_append("a text that does not fit into the string itself"));
}

/** A text that lost a piece is not complete, also if there is memory again for the next one. */
RELOCO_TEST_EVERY_FAULT(formats, without_a_piece) {
  constexpr string_view piece("a piece that does not fit into the string itself");
  microfmt::test::detail::text_collector text(t.allocator());
  text.append(piece);
  text.append(piece);
  RELOCO_CHECK_EQ(text.complete(), !t.faults().happened());
  if (text.complete()) {
    RELOCO_CHECK_EQ(text.view().size(), 2 * piece.size());
  }
}

} // namespace
