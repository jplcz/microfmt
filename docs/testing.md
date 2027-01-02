<!--
SPDX-FileCopyrightText: 2027 Jarosław Pelczar

SPDX-License-Identifier: BSD-2-Clause
-->

# Unit tests

`microfmt/test.hpp` is the test framework of reloco, with the values of a failure printed by microfmt. All macros, the
command line and the tests with faults, damaged inputs and random inputs are described in
[reloco's guide](https://github.com/jplcz/reloco/blob/master/docs/testing.md). This page has what microfmt adds.

## A first test

```cpp
#include <microfmt/test.hpp>

struct point {
  int x;
  int y;
  friend bool operator==(const point &a, const point &b) noexcept { return a.x == b.x && a.y == b.y; }
};

template <> struct microfmt::formatter<point> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const point &p, const sink &out) const noexcept { microfmt::format_to(out, "<{} {}>", p.x, p.y); }
};

point middle(point a, point b) noexcept { return {(a.x + b.x) / 2, (a.y + b.y) / 3}; }

RELOCO_TEST(points, middle) { RELOCO_CHECK_EQ(middle({0, 0}, {2, 4}), (point{1, 2})); }
```

```cpp
#include <microfmt/test_main.hpp>

MICROFMT_TEST_MAIN();
```

```
FAILED points.middle
  points.cpp:16: middle({0, 0}, {2, 4}) == (point{1, 2})
    left:  <1 1>
    right: <1 2>
reloco-test: 0 passed, 1 failed, 0 skipped
```

With CMake, `reloco_discover_tests(my_tests)` makes a CTest of each test.

## How values are printed

| Value | Printed |
|---|---|
| numbers, `bool`, texts, `reloco::error`, pointers | as in reloco: `42`, `"a\n"`, `error::timed_out` |
| bytes (`std::byte`, `std::uint8_t`) in an array, a span or a vector | `[de ad 01]`, and a hexdump if there are more than 16 |
| ranges, optionals, results, pairs and tuples | what is inside, as it would be alone: `[<1 2>, nothing]` |
| smart pointers | their address |
| anything else | by its `reloco::Debug`, `microfmt::formatter` or `reloco::Display`, the first that there is |
| what has none of them | its size, `(4 bytes)`; never its bytes |

For a type that a test should print in another way, specialise `reloco::test::show`. It goes before all others.

**Include the same formatters everywhere.** A file prints a type with a formatter only if it includes that. Two files of
a program that print one type in two ways break a rule of C++, and the linker takes one of them. So put a formatter next
to its type. For types of reloco, such as `reloco::duration`, include `microfmt/formatters/reloco.hpp` in all files that
compare them.

Files that include only `reloco/test.hpp` can be in the same program: their checks are other functions.

## Formatted texts

```cpp
RELOCO_TEST(registers, as_text) {
  MICROFMT_CHECK_FMT("0x0000002a", "{:#010x}", 42);
  MICROFMT_REQUIRE_FMT("<1 2>", "{}", point{1, 2});  // ends the test if it fails
}
```

The expected text comes first, then what `format_to` takes. The text may have any length: its memory is that of the
runner, so it is never a step of a test with every fault. Texts of several lines that differ are printed as a patch:

```
  registers.cpp:9: "a\nb\n" == format("a\n{}\n", 'c')
    - left, + right:
    @@ -1,2 +1,2 @@
     a
    -b
    +c
```

## Colours

`MICROFMT_TEST_MAIN()` prints failures in red, skipped tests in yellow, and patches in red and green. It does so only on a
terminal, not into a file or for CTest. If `NO_COLOR` is set there are none. On Windows there are none yet.

For another output, such as a serial port, put a `line_painter` in front of it:

```cpp
#include <microfmt/test_main.hpp>

void put_character(char c) noexcept;  // writes to the serial port

struct uart {
  void write(reloco::string_view text) const noexcept {
    for (const char c : text) { put_character(c); }
  }
};

int run_tests(reloco::allocator_ref heap) noexcept {
  static constexpr uart port{};
  microfmt::test::line_painter painter;
  int code = 0;
  {
    auto put = [&painter](reloco::string_view text) noexcept {
      painter.write(text, microfmt::sink::to<&uart::write>(port));
    };
    const reloco::test::run_options options(put, heap);
    code = reloco::test::run(options).exit_code();
  }
  painter.finish(microfmt::sink::to<&uart::write>(port));
  return code;
}
```

Without colours, `port.write(text)` in the lambda is all it needs.

## A printer of your own

`microfmt::test::printer` is what the checks of a file with this header use. `RELOCO_TEST_PRINTER` names it, so a file can
define another one, derived from `reloco::test::basic_printer`, behind its includes.
