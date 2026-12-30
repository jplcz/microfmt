# Type-safe `printf` (`microfmt/printf.hpp`)

`microfmt::printf_to(sink, "%-8s|%5.2f|%#x", name, ratio, mask)` accepts the C
`printf` format language but receives its arguments through a variadic
template instead of C's `va_list`. Read [usage.md](usage.md) first if you have
not met microfmt's `sink` (the destination every microfmt function writes to).

## Why

`printf` format strings are everywhere: existing C code, configuration files,
log messages, and years of muscle memory. Classic `printf` has two problems:

- With `va_list` the callee cannot know the argument types. `%d` with a
  `long`, or `%s` with an integer, is **undefined behaviour** (UB): wrong
  output at best, a crash or a security hole at worst.
- `sprintf` writes into a buffer of unknown size, and `%n` writes through a
  pointer, which is a classic exploit.

Here every argument keeps its real type, so none of that can happen. A
conversion that cannot print its argument is reported in the return value, and
`%n` is rejected.

## Quick start

```cpp
#include <microfmt/printf.hpp>

microfmt::printf_result r = microfmt::printf_to(out, "%-6s|%04x|%3d%%", "id", 0xbeef, 42);
if (!r) { /* r.error says what went wrong, r.offset where */ }
```

`printf_to` is the only primitive. Everything else is layered on top of it:

| Function | What it does |
| --- | --- |
| `printf_to(sink, fmt, args...)` | Write into any sink. |
| `snprintf(buf, fmt, args...)` | Bounded buffer (`reloco::span<char>`, or `char*` + size). Always NUL-terminates; `result.written` is the length the full output needs, like C's return value. |
| `printf_as<Container>(fmt, args...)` | Build and return a container such as `std::string`. A format error ends the output at that point. |
| `printf(fmt, args...)`, `fprintf(c_file, fmt, args...)` | Standard output / a `reloco::c_file` stream. Opt-in header `microfmt/printf_stdio.hpp`, because it needs `<cstdio>` (not available on bare metal). |

Passing `MICROFMT_STRING("...")` as the format string to `printf_to` turns a
bad format string, a missing or extra argument, or a conversion that does not
fit its argument into a **compile-time error**.

## The format language

`%[position$][flags][width][.precision][length]conversion`

| Part | Meaning |
| --- | --- |
| `position$` | `%2$s` uses the 2nd argument (POSIX positional form). Do not mix positional and sequential conversions; `*` is not available in positional mode. |
| flags | `-` left-justify, `+` always show a sign, space = a space for positive numbers, `#` alternate form (`0x`, `0b`, leading `0` for octal), `0` pad with zeros. |
| width | Minimum field width: digits, or `*` (taken from an integer argument; negative means `-`). Saturates at 65535. |
| `.precision` | Integers: minimum digits. Strings: maximum characters. Floats: digits after the point. `.*` takes it from an argument. |
| length | `hh h l ll z j t L q` are **accepted and ignored**: the argument's real type decides, so `%d` works for `long` too. |

Conversions:

| Conversion | Accepts | Notes |
| --- | --- | --- |
| `d i` | any integer, `bool`, character, enum | Signed decimal. |
| `u x X o b B` | same | Unsigned, using the argument's **own width**: `%x` of `int8_t{-1}` prints `ff`. `b`/`B` (binary) is an extension. |
| `c` | same | One character. |
| `s` | `const char*`, `char` arrays, `std::string`, `reloco::string`, `string_view`, anything convertible to `string_view` | A null `const char*` prints `(null)`. |
| `p` | any pointer, `nullptr` | `0x...` hex address, `(nil)` for null. |
| `f F e E g G a A` | `float`, `double`, `long double` | Needs `formatters/floating.hpp` (see below). |
| `%%` | – | A literal percent sign. |
| `n` | – | Rejected with `unsupported`. |

## Floating point is opt-in

Like the rest of microfmt, floating-point support is not pulled in by default
(it brings in `<cstdio>`-based conversion code). Include
`microfmt/formatters/floating.hpp`, with `RELOCO_ENABLE_FLOAT` defined, to print `float`/`double`; without it, a
floating-point argument fails to compile, exactly as it does with `format_to`.

## Errors

`printf_result` has `written` (bytes produced for the sink, even when a bounded
buffer truncated them), `error`, and `offset` (position of the offending `%`).
Output produced before a problem stays in the sink.

| `printf_errc` | When |
| --- | --- |
| `ok` | Everything was formatted. |
| `bad_spec` | Unknown conversion, a truncated specification (`"100%"`), or positional mixed with sequential. |
| `too_few_args` | A conversion (or `*`) had no argument. |
| `too_many_args` | Sequential mode: arguments left over. The output is complete. |
| `type_mismatch` | The argument cannot be printed by that conversion (`%d` with a string, `%s` or `%f` with an integer, ...). |
| `unsupported` | `%n`. |

`printf_result` converts to `true` only for `ok`.

## How it works (for contributors)

Each argument type is mapped to a small canonical type (all integers of the
same size and signedness share one, all object pointers share `const void*`,
all `char` arrays share one) and described by a constant table of accessors,
so many argument types share one set of functions. The non-template engine
`vprintf_to` lives in `printf.ipp`; as with `vformat_to` it is compiled once in
`MICROFMT_SHARED` builds. The same specification parser drives both the runtime
engine and the compile-time checker.
