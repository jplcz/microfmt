<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Presentation and compatibility

These headers change presentation without changing source ownership, or expose
microfmt through a compatibility API.

## `ansi.hpp`

`microfmt::ansi` defines foreground/background colors, attributes, combined
`style` values, semantic presets, and `styled(value, style)` wrappers.

```cpp
microfmt::format_to(out, "{}", microfmt::ansi::red("failure"));
```

Styles and styled views accept no custom format specifier. Set
`ansi::style::colors_enabled` at runtime to suppress ANSI escape sequences
while preserving the text. See `examples/ansi_demo.cpp`.

## `styled.hpp`

`styled_str_view` performs zero-allocation text alignment, casing, truncation,
and quoting. Factory functions include `pad`, `pad_center`, `pad_right`,
`to_upper`, `to_lower`, `truncate`, and `quoted`.

The formatter syntax is `[fill][align][width][flags]`:

| Syntax | Effect |
|---|---|
| `<`, `>`, `^` | Left, right, or center alignment |
| `u`, `l` | Uppercase or lowercase |
| `t` | Title case |
| `q` | Double quotes |
| `b` | Bracket quoting |
| `.N` | Set maximum rendered length (truncates) |

```cpp
microfmt::format_to(out, "{:*^12q}", microfmt::pad("ready", 12));
```

Factory settings provide the defaults; replacement-field flags can override
them. See `examples/styled_demo.cpp`.

## `fmt.hpp`

This header provides a lightweight `{fmt}`-style namespace backed by
microfmt:

* `fmt::format` and `fmt::format_to`;
* `fmt::format_to_n`;
* `fmt::print` and `fmt::println`;
* `fmt::join`;
* a bridge from compatible `fmt::formatter<T>` specializations into
  `microfmt::formatter<T>`.

```cpp
auto text = fmt::format<64>("value={:04X}", value);
fmt::println("{}", text.view());
```

The bridge forwards parsing and formatting to the user-provided
`fmt::formatter<T>` and does not add specifiers of its own. It is a
compatibility surface, not the upstream `{fmt}` library. See
`examples/fmt_bridge_demo.cpp`.

## Redaction (`redact.hpp`)

`redact(v)` prints a sensitive value according to the redaction policy:

```cpp
MICROFMT_LOG_INFO("login {} from {}", microfmt::redact(user.email), addr);
// mask (the default):  login *** from 10.0.0.7
// last, keep 4:        login ***.com from 10.0.0.7
// hash:                login #3f9a0c12 from 10.0.0.7
// show:                login jane@example.com from 10.0.0.7

microfmt::set_redaction_policy({microfmt::redaction::hash, 0, secret_key});  // at startup
microfmt::redact(token, {microfmt::redaction::last, 4});                    // this value only
```

- **One policy per process.** A logger formats a message once and hands the
  same text to every sink, so the policy applies to the whole process, not
  to individual sinks.
  - `set_redaction_policy` is atomic and can be called at any time.
  - `MICROFMT_REDACTION_DEFAULT` sets the starting mode.
  - In a shared-library build, the policy lives in the library, so there is
    only one copy.
- **Any formattable value.** The spec goes to the value's own formatter, so
  `{:#x}` on a redacted integer prints hex under `show`.
- **`last`:** prints `***` followed by the last `keep` characters (at most
  16).
  - The formatted text goes into a 16-byte window, never into a full buffer.
  - A text no longer than `keep` prints `***` alone, since its tail would be
    all of it.
  - It never splits a UTF-8 character.
- **`hash`:** prints `#` and 8 hex digits of SipHash-2-4 over the formatted
  text, under the policy's key.
  - The same value gives the same hash, so log lines still correlate.
  - Set a secret key. Otherwise anyone can hash guesses, such as email
    addresses or short numbers, and match them.

## Text graphics (`text_graphics.hpp`)

Small charts as text, in ASCII (any terminal or UART) or Unicode block
characters (finer steps):

```cpp
format("{}", progress_bar(52, 100));          // [##########----------]
format("{:30p}", progress_bar(52, 100));      // [###############---------------] 52%
format("{:10u}", progress_bar(55, 100));      // █████▌░░░░  (eighths of a cell)
format("{}", sparkline(samples.as_span()));   // ▁▂▅█▃▁   ({:a}: ASCII, " .:-=+*#%@")
format("{:12}", bar_chart(labels.as_span(), counts.as_span()));
// rx     ############ 120
// tx     ###          35
// errors              0
```

- **Specs:** a number sets the width in cells, `a` selects ASCII and `u`
  Unicode, and `p` adds the percentage to a progress bar. Progress bars and
  bar charts default to ASCII; sparklines default to Unicode.
- **Arithmetic:** scaling uses integers, rounds down and never overflows,
  even with totals near the top of `uint64_t`. Sparklines also accept
  floating-point samples.
- **Bar charts:** labels are padded by characters, not bytes. Negative values
  draw no bar, and the shorter of the two spans sets the number of lines.
- **Memory:** nothing is buffered; each chart is written as it is computed.
