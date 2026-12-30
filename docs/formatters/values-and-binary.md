<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Values, binary, and diagnostics

These formatters adapt scalar values, byte sequences, addresses, and
diagnostic metadata into bounded textual views.

## `base_views.hpp`

`base64(span<const uint8_t>)` and the fixed-array overload return a
`base64_view`. The formatter emits RFC-style base64 text directly to the sink
and accepts no custom specifier.

```cpp
const uint8_t payload[]{'M', 'a', 'n'};
microfmt::format_to(out, "{}", microfmt::base64(payload));
// TWFu
```

The view borrows the byte sequence. See `examples/base_views_demo.cpp`.

`base32(bytes)` and `base32hex(bytes)` write RFC 4648 base32 (TOTP secrets) and
its sort-preserving "extended hex" alphabet (DNSSEC NSEC3); pass `false` as the
second argument to drop the `=` padding.

```cpp
microfmt::format_to(out, "{}", microfmt::base32(bytes)); // "foobar" -> MZXW6YTBOI======
```

## `binary.hpp`

`bin(value)`, `bin<Bits>(value)`, `bin_prefixed(value)`, and
`bin_grouped(value)` construct `binary_view` values for integral types other
than `bool`.

| Flag | Effect |
|---|---|
| `#` | Prefix output with `0b` |
| `_` | Group digits into four-bit nibbles |

```cpp
microfmt::format_to(out, "{:#_}", microfmt::bin<16>(uint16_t{0xa53c}));
```

See `examples/binary_demo.cpp`.

## `bitfield.hpp`

`bitfield_view` renders a `uint32_t` using a table of `bit_field`
descriptors. Build views with `bits(value, fields)`. Use
`MICROFMT_BIT_FLAG`, `MICROFMT_BIT_VALUE_DEC`, and
`MICROFMT_BIT_VALUE_HEX` to define descriptors, or
`MICROFMT_DEFINE_REGISTER_TYPE` to define a reusable register wrapper.

Fields with a zero mask are skipped. The formatter has no custom specifier.

```cpp
constexpr microfmt::bit_field fields[]{
    // MICROFMT_BIT_FLAG(bit_position, name)
    MICROFMT_BIT_FLAG(0, "enabled"),
    // MICROFMT_BIT_VALUE_HEX(mask, shift, name)
    MICROFMT_BIT_VALUE_HEX(0x0e, 1, "mode"),
};
microfmt::format_to(out, "{}", microfmt::bits(status, fields));
```

See `examples/bitfield_demo.cpp`.

## `checksum.hpp`

`crc32_of(bytes)`, `crc32c_of(bytes)`, `xxh64_of(bytes, seed)` and
`checksum_of<Crc>(bytes)` (any `reloco::crc<...>`) compute a checksum of a byte
span or string and return a `digest_view`, written as hex zero-padded to the
algorithm's width. `{:X}` writes upper case, `{:#}` adds `0x`, and
`as_digest(value, bits)` formats a value computed elsewhere the same way.

```cpp
microfmt::format_to(out, "{} {:#X}", microfmt::crc32_of("123456789"), microfmt::crc32c_of("123456789"));
// cbf43926 0XE3069283
```

The CRCs use reloco's smallest (bitwise) implementation; for long buffers pass a
table-driven type: `checksum_of<reloco::crc<reloco::crc32_params, reloco::crc_mode::table>>(bytes)`.

## `escaped.hpp`

`escaped(...)` creates an `escaped_view` over a string, character buffer,
byte span, or fixed array. It emits C-style escapes for control and
non-printable bytes. View construction controls quoting and whether quote
characters are escaped; there are no format-string flags.

```cpp
microfmt::format_to(out, "{}", microfmt::escaped("line 1\nline 2"));
```

See `examples/escaped_demo.cpp`.

## `fixed_point.hpp`

`fixed<Scale, Decimals>(value)` formats an integer as a fixed-point number.
Convenience aliases and factories are provided for milli-, centi-, and
micro-scaled values: `milli`, `centi`, and `micro`.

`Scale` must be positive, `Decimals` must not exceed 18, and the stored value
must be integral. The formatter has no custom specifier.

```cpp
microfmt::format_to(out, "{} V", microfmt::milli(3300));
// 3.300 V
```

See `examples/fixedpoint_demo.cpp`.

## `floating.hpp`

Floating point is opt-in in this library: whatever uses it is there only when
`RELOCO_ENABLE_FLOAT` is defined (this header, `debug_float.hpp`, `engineering.hpp`,
`std_complex.hpp`, `parsing/number_parse_float.hpp`, and such arguments of `printf`,
deferred logs and CTF events). `reloco::fixed_point` is printed without it.

This header adds direct formatters for `float`, `double`, and `long double`.
Its syntax follows the supported `printf` floating-point subset:

| Syntax | Effect |
|---|---|
| `+` or space | Select sign handling |
| `#` | Request the alternate form |
| `.N` | Set decimal precision |
| `f`, `F` | Fixed notation |
| `e`, `E` | Scientific notation |
| `g`, `G` | Shortest fixed/scientific form |
| `a`, `A` | Hexadecimal floating-point form |

```cpp
microfmt::format_to(out, "{:+.3f}", voltage);
```

Formatting uses `snprintf`. It starts with bounded local storage but may use a
heap fallback when the generated representation exceeds that capacity, so do
not use this formatter where allocation is forbidden.

## `debug_float.hpp`

Opt-in `reloco::Debug<T>` (`{:?}`/`as_debug()`) specializations for `float`,
`double`, and `long double` -- deliberately **not** pulled in by
`std_debug.hpp` or any other default-included header, matching
`floating.hpp`'s own opt-in status (reloco/microfmt avoid floating point by
default). Include this header explicitly alongside `floating.hpp` to also
get debug-priority formatting for those types.

Renders via `snprintf("%g"/"%Lg")` with no heap allocation, then appends a
bare `.0` whenever the result has neither a decimal point nor an exponent
(and isn't `inf`/`nan`) so whole-number values always show a decimal point,
matching Rust's `f32`/`f64` `Debug` convention (`1.0`, not `1`):

```cpp
#include <microfmt/formatters/floating.hpp>
#include <microfmt/formatters/debug_float.hpp>

// as_debug() borrows its argument, so pass an lvalue (rvalues are rejected).
const double whole = 1.0;
const double half = 3.5;
microfmt::format_to(out, "{}", microfmt::as_debug(whole)); // "1.0"
microfmt::format_to(out, "{}", microfmt::as_debug(half));  // "3.5"
```

## `format_helpers.hpp`

This header collects compact diagnostic adapters:

| Factory | Output |
|---|---|
| `hex(value)` | Hexadecimal integer |
| `bin(value)` | Binary integer |
| `bytes(value)` | Human-readable byte count |
| `addr_offset(address, base)` | Address plus relative offset |
| `mem_range(begin, end)` | Memory interval |
| `align(text, width, mode, fill)` | Left, right, or centered text |
| `join(span, delimiter)` | Delimited span elements |

These helper formatters accept no additional format-string flags; configure
them through their factory arguments.

## `hash.hpp`

`as_hash(value)` returns a `hash_view` that computes and formats
`std::hash<T>{}(value)`. It participates only when `std::hash<T>` is callable.
The full format specifier is forwarded to the resulting `size_t` value.

```cpp
microfmt::format_to(out, "{:016X}", microfmt::as_hash(key));
```

See `examples/hash_demo.cpp`.

## `hexdump.hpp`

`hexdump(data, base_address)` creates a direct byte-span dump.
`hexdump_checked(...)` reads through a `hexdump_reader`, a borrowed callable
(`reloco::function_ref`) that fills a span and returns how many bytes it read,
for fault-aware target memory. Both produce `hexdump_view`.

```cpp
microfmt::array<uint8_t, 16> line_storage{};
const auto read = [&space](uintptr_t address, microfmt::span<uint8_t> destination) noexcept -> size_t {
  return space.read_bytes(address, destination.as_writable_bytes()) ? destination.size() : 0;
};
microfmt::format_hexdump(microfmt::hexdump_checked(address, length, read), line_storage.as_span(), out);
```

`format_hexdump` accepts caller-owned line storage and caps the effective line
width at 32 bytes. The ordinary `formatter<hexdump_view>` and `hexdump_to`
convenience function use a bounded 32-byte local line buffer. Use
`format_hexdump` when the buffer must live outside the stack.

Hex dumps can include addresses and an ASCII pane. A zero line width defaults
to 16 bytes. See `examples/hexdump_demo.cpp`.

## `net.hpp`

`mac(...)` creates a `mac_view` for six-byte MAC/EUI-48 or eight-byte EUI-64
addresses. Inputs with another size render as a zero MAC address.

| Flag | Effect |
|---|---|
| `x` | Lowercase hexadecimal |
| `X` | Uppercase hexadecimal |
| `:`, `-`, `.`, `_` | Select byte separator |

```cpp
microfmt::format_to(out, "{:X-}", microfmt::mac(address_bytes));
```

## `pointer.hpp`

`raw_ptr(pointer)` and `raw_ptr32(pointer)` provide deterministic address
formatting. `raw_range(first, last)` formats a contiguous pointer range; it is
unsafe (the pointers must lie in one live array), so prefer `join(span)`.

Pointer flags select prefix, letter case, width, and null handling:

| Flag | Effect |
|---|---|
| `p`, `P` | Include the `0x` prefix |
| `x`, `X` | Hexadecimal without a prefix |
| `32`, `64` | Force compatibility-width output |
| `0N` | Set zero-padded width |
| `z` | Render null as `0x0` instead of `(nil)` |

For ranges, `b`, `c`, and `n` select square, curly, or no delimiters; the
remaining specifier is forwarded to each element. See
`examples/pointer_demo.cpp`.

## `register.hpp`

`reg_descriptor<N>` stores a register name and fixed array of `reg_field`
descriptors. `format_reg(value, descriptor)` creates a `reg_view` that prints
the raw register value and decoded fields.

| Flag | Effect |
|---|---|
| `s`, `S` | Short output |
| `n`, `N` | Omit outer brackets |

The descriptor is normally `constexpr` so field names and masks remain in
read-only storage. See `examples/register_demo.cpp`.

## `semver.hpp`

`semver` stores major, minor, and patch values plus optional prerelease and
build metadata. Construct it with `version(...)`, `from_packed32(...)`, or
`from_packed24(...)`.

| Flag | Effect |
|---|---|
| `#`, `v`, `V` | Add a leading `v` |
| `c`, `C` | Compact output without prerelease/build metadata |

The metadata fields are borrowed `microfmt::string_view` values. See
`examples/semver_demo.cpp`.

## `std_debug.hpp`

`reloco::Debug<T>` specializations for standard library types that have no
`microfmt::formatter<T>`/`reloco::Display<T>` at all today (so
`as_debug()`/`{:?}` would otherwise fail to compile for them), all with no
heap allocation:

* `std::array<T, N>` formats as `[val1, val2, ...]`, recursing into each
  element via `microfmt::as_debug` (`[]` for `N == 0`). Excluded from
  `tuple.hpp`'s generic tuple-like formatter because it has `.data()`
  (reserved there for string/span-like types), and not covered by any
  range/container formatter either.
* `std::bitset<N>` formats its bits directly, MSB (index `N - 1`) first --
  the same order `std::bitset::operator<<` uses -- computed via `test(i)`,
  never `to_string()` (which would allocate).
* `std::reference_wrapper<T>` forwards directly to the referenced value's
  own `as_debug()` output, with no wrapper decoration of its own.
* `std::byte` formats as a zero-padded lowercase hex byte (e.g. `0x2a`),
  since it has no `operator<<`/formatter of its own in the standard library
  either.

Most builtins (`int`/`char`/`bool`/pointers/`std::nullptr_t`) and other
heap-free standard types (`std::optional`, `std::variant`,
`std::monostate`, `std::pair`/`std::tuple` via `tuple.hpp`'s generic
tuple-like formatter) are deliberately **not** covered here: they already
get correct `{:?}`/`as_debug()` behavior for free through their existing
`formatter<T>`, which already honors the `?` debug flag itself.

```cpp
#include <microfmt/formatters/std_debug.hpp>

const std::array<int, 3> values{1, 2, 3};
microfmt::format_to(out, "{}", microfmt::as_debug(values)); // "[1, 2, 3]"
```

## `std_types.hpp` and `std_complex.hpp`

Opt-in display formatters for standard types that otherwise cannot be passed
to `format_to` (microfmt never uses `operator<<`). They are separate headers
so you only pay for what you include; `std_complex.hpp` is split out because
it pulls in the floating-point formatters.

* `std::filesystem::path` prints the native path text and accepts the same
  specifiers as `std::string` (it may allocate via `path::string()`).
* `std::bitset<N>` prints bits MSB first without allocating; `{:#}` adds `0b`.
* `std::byte` prints as an unsigned integer and forwards the spec
  (`{:02x}`, `{:08b}`).
* `std::ratio<N, D>` prints the reduced fraction (`1/1000`; `2` when the
  denominator is 1).
* `std::complex<T>` (floating `T`, in `std_complex.hpp`) prints `(re+imi)`,
  forwarding the spec to both parts.

```cpp
#include <microfmt/formatters/std_types.hpp>
#include <microfmt/formatters/std_complex.hpp>

// "{:#}" -> 0b0101; "{:02x}" -> 0a; "{:.2f}" -> (1.50+2.25i)
microfmt::format_to(out, "{:#} {:02x} {}", std::bitset<4>(5), std::byte{10},
                    std::filesystem::path("/etc/hosts"));
microfmt::format_to(out, "{:.2f}", std::complex<double>(1.5, 2.25));
```

## `numeric_views.hpp`

`thousands(value, separator = ',', group_size = 3)` renders an integer in
decimal with digit grouping, which makes large counters and byte sizes
readable in logs. It never allocates and handles `INT64_MIN`.

```cpp
#include <microfmt/formatters/numeric_views.hpp>

microfmt::format_to(out, "{}", microfmt::thousands(1234567));       // 1,234,567
microfmt::format_to(out, "{}", microfmt::thousands(1234567, '_'));  // 1_234_567
microfmt::format_to(out, "{}", microfmt::thousands(12345678, ' ', 4)); // 1234 5678
```

## `string.hpp`

This header formats `std::basic_string` directly and provides `as_string(...)`
for advanced formatting of string views, character arrays, and pointers.

The advanced syntax is `[[fill]align][width][.precision][?]`:

| Syntax | Effect |
|---|---|
| `<`, `>`, `^` | Left, right, or center alignment |
| `width` | Minimum field width |
| `.precision` | Maximum source length |
| `?` | Debug quoting and escaping |

```cpp
microfmt::format_to(out, "{:*>12.8?}", microfmt::as_string(name));
```

A null C string renders as `(null)`.

## `text_encoding.hpp`

Views that escape text for another language, writing unchanged runs in one sink
call:

- `percent_encoded(text, mode)`: URL percent-encoding (RFC 3986). `percent_mode::component`
  (default) keeps only unreserved characters, `path` also keeps `/`, `form` is
  `application/x-www-form-urlencoded` with spaces as `+`.
- `csv_field(text, separator = ',', always_quote = false)`: one RFC 4180 field,
  quoted when it holds the separator, `"`, a line break, or leading or trailing
  spaces, with `"` doubled.
- `shell_quoted(text)`: one POSIX shell word, as Python's `shlex.quote`: bare when
  it only holds `A-Z a-z 0-9 _ @ % + = : , . / -`, otherwise single-quoted.

```cpp
microfmt::format_to(out, "{}", microfmt::percent_encoded("a b&c"));       // a%20b%26c
microfmt::format_to(out, "{},{}", microfmt::csv_field("a,b"), microfmt::csv_field("x")); // "a,b",x
microfmt::format_to(out, "{}", microfmt::shell_quoted("my file's.txt"));  // 'my file'"'"'s.txt'
```

## `uuid.hpp`

`uuid(...)` creates a `uuid_view` from a 16-byte span, fixed array, or
compatible contiguous container.

| Flag | Effect |
|---|---|
| `X` | Uppercase hexadecimal |
| `#` | Surround the UUID with braces |

When `MICROFMT_ENABLE_BOOST_UUID` is enabled and Boost.UUID is available, the
header also formats `boost::uuids::uuid` directly. Short input spans render as
the canonical zero UUID. See `examples/uuid_demo.cpp`.

## `wide_string.hpp`

UTF-16 and UTF-32 text (`char16_t`, `char32_t`, `wchar_t`) written as UTF-8:
`reloco::basic_string_view<C>` (and the owning reloco strings, with
`formatters/reloco.hpp`), `std::u16string_view`, `std::u32string_view`, and
literals or null-terminated pointers (unsafe) wrapped in `as_wide_string(...)`. Arguments
are decayed before lookup, so a bare `u"text"` is a `const char16_t *` and still
prints as a pointer; single wide characters still print as numbers.

```cpp
microfmt::format_to(out, "{}", microfmt::as_wide_string(u"h\u00e9llo"));   // héllo
microfmt::format_to(out, "{:?}", microfmt::as_wide_string(bad_utf16));     // "a\u{d800}b"
```

Malformed input (unpaired surrogates, values past U+10FFFF) becomes U+FFFD;
`{:?}` quotes and escapes instead, writing non-ASCII as `\u{hex}`. Nothing needs
the runtime's wide-character support (`wcslen`, `char_traits<wchar_t>`), which
small embedded C++ runtimes often lack: `std::wstring_view` is formatted only
when `MICROFMT_HAS_STD_WSTRING_VIEW` is 1, detected from the standard library
and overridable.

## `variant.hpp`

`std::variant` and `std::monostate` receive direct formatters.
`as_variant(value)` creates a configurable non-owning `variant_view`;
`as_debug_variant(value)` enables the descriptive wrapper.

| Leading flag | Effect |
|---|---|
| `?`, `i`, `#` | Include variant/index diagnostic information |

The remaining specifier is forwarded to the active alternative. A
`valueless_by_exception()` variant renders as `valueless`. See
`examples/variant_demo.cpp`.
