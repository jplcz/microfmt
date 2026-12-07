# Scanning text (`scan`)

`microfmt/scan.hpp` reads values **out of** text using the same `{}` language
that `format` uses to write them. It is the multi-value counterpart of the
single-number functions in [number-parsing.md](number-parsing.md).

## Why

Programs that read config lines, protocol messages or command-line arguments
end up writing the same glue by hand: split the text, trim it, call a number
parser, check the offset, repeat. `scanf` does this but is unsafe (no bounds on
`%s`, locale-dependent, no useful errors). `scan` gives you:

* **One spelling both ways** – `format_to(out, "{}:{}", host, port)` writes
  `example.org:8080`; `scan(text, "{}:{}", host, port)` reads it back.
* **No allocation, no exceptions, no locale.**
* **Errors that say what and where** – a code plus the byte offset and which
  `{}` field failed, so you can print a precise message.

## Basic use

```cpp
#include <microfmt/scan.hpp>

std::uint16_t port;
microfmt::string_view host;                      // borrows from the input text
auto r = microfmt::scan("example.org:8080", "{}:{}", host, port);
if (!r) {
  // r.error().code    what went wrong (scan_errc)
  // r.error().offset  byte index in the input
  // r.error().arg     0-based {} field involved
}
```

Targets must be **non-const lvalues** (the library writes into them).

| Function | Behaviour |
|---|---|
| `scan(text, fmt, args...)` | The whole text must match; leftover input is `trailing` |
| `scan_prefix(text, fmt, args...)` | Matches a prefix; `r->consumed` says how many bytes were used, so you can continue after it |

## The format string

* Literal characters must match exactly.
* `{{` and `}}` match one `{` / `}`.
* A run of whitespace in the format matches any run of whitespace (including
  none) in the input. Whitespace is **not** skipped anywhere else, so
  `"{}{}"` does not tolerate spaces between numbers.
* `{}` is the next argument, `{N}` an explicit zero-based one, `{:spec}` hands
  `spec` to that argument's scanner.

## Built-in targets

| Target | Spec | Meaning |
|---|---|---|
| integers (all widths, `__int128`, `reloco::fixed_int`) | `d` (default) `x` `X` `b` `o` | decimal / hex / binary / octal |
| | `i` | detect the radix from a `0x` / `0b` / `0o` prefix |
| | `#` before the letter | also accept that prefix (`{:#x}` reads `0x1f`) |
| `bool` | – | one word, case-insensitive: `1 true yes on y t` → true, `0 false no off n f` → false |
| `char` | – | one byte, whitespace included |
| `microfmt::string_view` | – | a non-empty word, ending at whitespace or at the next literal of the format |
| | `q` | a `"quoted"` token; yields the text between the quotes |

`string_view` results **borrow** the input text, so they are valid only while
the text is. A quoted token containing a backslash escape cannot be unescaped
in place and is rejected (`invalid_value`); use `reloco::string` below.

Integer errors keep the reason in `error().detail` (`number_errc::overflow`,
`invalid_digit`, ...), the same codes as `parse<T>`.

## Errors

| `scan_errc` | Meaning |
|---|---|
| `mismatch` | A literal of the format did not match the input |
| `eof` | The input ended before the format was satisfied |
| `invalid_value` | A field's scanner rejected the text |
| `bad_format` | Malformed format, unknown spec, or an index out of range |
| `out_of_memory` | An owning target (e.g. `reloco::string`) could not allocate |
| `trailing` | `scan` only: input left over |

## Opt-in headers

Anything that needs more than the core is a separate header, so the default
include stays small and freestanding-friendly.

* **Floats** (`float` / `double` / `long double`) become scannable as soon as
  you also include `<microfmt/parsing/number_parse_float.hpp>`, in either
  order. `scan.hpp` alone never pulls them in, because floating-point parsing
  needs the hosted C library (`strto*`) that embedded builds may not have.
* **`<microfmt/scan_reloco.hpp>`** adds:
  * `reloco::string` – an **owning** target that copies the text, so it outlives
    the input. `{:q}` decodes `\"`, `\\`, `\n`, `\t`, `\r`.
  * `via_from_str(value)` – lets any type with a `reloco::from_str_traits<T>`
    be a target. `from_str` cannot say where a value ends, so the bridge reads
    one word (up to whitespace or the next literal) and passes it on. It is
    explicit per field rather than automatic, so you always know where the
    word boundary is.

```cpp
reloco::string name;
color c;                                          // has from_str_traits<color>
microfmt::scan("\"a b\" red", "{:q} {}", name, microfmt::via_from_str(c));
```

## Scanning your own type

Specialize `microfmt::scanner<T>`, just like `formatter<T>`:

```cpp
template <> struct microfmt::scanner<point> {
  constexpr void parse(microfmt::format_parse_context &) noexcept {}   // read the spec after ':'

  // `in` starts at your field; return how many bytes you used, or an error
  // whose offset is relative to `in` (scan makes it absolute).
  reloco::expected<std::size_t, microfmt::scan_error>
  scan(microfmt::string_view in, point &out, const microfmt::scan_context &ctx) const noexcept;
};
```

`ctx` tells a text-like field where it may stop: `ctx.has_stop` / `ctx.stop`
is the next literal character in the format string (e.g. the `=` in
`"{}={}"`).

## Not supported (yet)

Dynamic width (`{:{}}`, also unsupported by `format`), named arguments, and
regex-style matching.
