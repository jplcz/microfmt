<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Time, units, and source locations

These formatters handle standard clocks, operating-system time structures,
scaled engineering values, and source-code locations.

## `chrono.hpp`

`std::chrono::duration` values format with a suffix selected from their
period: `ns`, `us`, `ms`, `s`, `min`, `h`, or `d`. Unknown periods use a
custom-period marker. Use `c` or `C` to omit the suffix.

```cpp
microfmt::format_to(out, "{}", std::chrono::milliseconds{42});
// 42ms
```

`system_clock::time_point` supports:

| Flag | Output |
|---|---|
| `t`, `T` | Time only |
| `d`, `D` | Date only |
| none | Date and time |

`steady_clock::time_point` renders as an uptime-like duration. See
`examples/chrono_demo.cpp`.

## `rfc3339.hpp`

`rfc3339(seconds, nanoseconds, digits, utc_offset_minutes)` writes Unix time as
an RFC 3339 timestamp without `<chrono>` or the C library; overloads take a
`timespec`-like value and (in `chrono.hpp`) a `system_clock` time point.
`digits` (0-9, `{:.N}` overrides it) sets the truncated sub-second digits; a
non-zero offset writes local time with `+hh:mm`/`-hh:mm` instead of `Z`.

```cpp
microfmt::format_to(out, "{}", microfmt::rfc3339(1700000000, 123456789, 3, 60));
// 2023-11-14T23:13:20.123+01:00
```

Years outside 0000-9999 are written ISO 8601-expanded (`+10000-01-01T...`,
`-0001-12-31T...`); the plain `system_clock` formatter now does the same instead
of wrapping negative years.

## `chrono_calendar.hpp`

C++20 calendar types have no formatter in `chrono.hpp` (which only covers
durations and clock time points). Include this header when you log dates
and times of day, for example from `std::chrono::year_month_day` parsed from
a config file. It compiles to nothing on standard libraries without the C++20
calendar (`MICROFMT_HAS_CHRONO_CALENDAR` is 0 there).

| Type | Output |
|---|---|
| `year`, `day` | zero-padded number (`2026`, `07`) |
| `month` | `03`, or `Mar` with `{:s}` |
| `weekday` | `Mon` (`?` when invalid) |
| `year_month_day` | `2026-03-07`; invalid dates append ` (invalid)` |
| `hh_mm_ss<D>` | `[-]HH:MM:SS[.fraction]`, fraction width follows `D` |

```cpp
#include <microfmt/formatters/chrono_calendar.hpp>
using namespace std::chrono;

// date -> "2026-03-07"; weekday -> "Mon"; month with {:s} -> "Mar"
microfmt::format_to(out, "{} {} {:s}", year_month_day{year{2026}/March/7},
                    weekday{1}, month{3});
// 1 h 2 s 250 ms before midnight offset -> "-01:00:02.250"
microfmt::format_to(out, "{}", hh_mm_ss{-(1h + 2s + 250ms)});
```

## `bintime.hpp`

This header detects FreeBSD-style `bintime` structures with `sec` and `frac`
members and provides `as_sbintime(raw)` for integral `sbintime_t`-style
values.

| Flag | Fractional precision |
|---|---|
| `m`, `3` | Milliseconds |
| `u`, `6` | Microseconds |
| `n`, `9` | Nanoseconds |
| `p`, `1` | Picosecond mode |
| `r`, `R` | Omit the trailing `s` |

Specialize `is_bintime<T>` when a compatible platform type is not detected
automatically. See `examples/bintime_demo.cpp`.

## `posix_time.hpp`

Types exposing `tv_sec` and `tv_nsec` are treated as `timespec`-like values.
Types exposing `tv_sec` and `tv_usec` are treated as `timeval`-like values.

| Flag | Fractional precision |
|---|---|
| `m`, `3` | Three digits |
| `u`, `6` | Six digits |
| `n`, `9` | Nine digits; `timespec` only |
| `r`, `R` | Omit the trailing `s` |

The detection is structural and does not require a particular POSIX header.
See `examples/posix_time_demo.cpp`.

## `units.hpp`

`with_unit(value, suffix)` appends a fixed unit. `auto_si(value, suffix)` and
`auto_bytes(value)` select an SI or IEC prefix automatically. `hertz(value)`
is the integral frequency convenience wrapper.

```cpp
microfmt::format_to(out, "{:.2}", microfmt::hertz(50'000'000));
```

An optional single precision digit after `.` controls fractional output for
auto-scaled values. `auto_si`, `auto_bytes`, and `hertz` require integral
inputs. See `examples/units_demo.cpp`.

For floating-point values, `engineering.hpp` adds `si(value, unit, precision)`,
which also uses the small prefixes (`m`, `µ`, `n`, `p` down to `q`) and rounds
into the next prefix (`999.996` -> `1.00 k`), and `eng(value, precision)` for
engineering notation. `{:.N}` sets the precision, `{:a}` writes micro as `u`.

```cpp
microfmt::format_to(out, "{} {} {}", microfmt::si(4700.0, "Ω"), microfmt::si(0.0000033, "F"),
                    microfmt::eng(-0.000047));
// 4.70 kΩ 3.30 µF -47.00e-6
```

## `source_location.hpp`

`source_loc(...)` wraps a supported source-location object. With no argument,
it captures the current location when the platform API supports that form.

| Flag | Effect |
|---|---|
| `s`, `S` | Short `file:line` output |
| `f`, `F` | Include the function name (already the default; only `s` hides it) |

Direct formatters are enabled for `std::source_location` in C++20 when
available. Defining `MICROFMT_ENABLE_BOOST_SOURCE_LOCATION` enables
`boost::source_location` support when its header is present. See
`examples/source_location_demo.cpp`.

## Human-friendly values (`human.hpp`)

`<microfmt/formatters/human.hpp>` prints values for people to read. It uses
integer arithmetic only, so it needs no floating point.

| Expression | Output |
|---|---|
| `human_duration(duration::from_secs(3723))` | `1h 02m 03s` |
| `human_duration(duration::from_secs(183845))` | `2d 03h 04m`; `{:.2}` gives `2d 03h` |
| `human_duration(duration::from_micros(1500))` | `1.5 ms` |
| `time_ago(duration::from_secs(190))` | `3 min ago` |
| `time_until(duration::from_secs(7200))` | `in 2 h` |
| `relative_time(then, reloco::instant::now())` | `5 s ago`, or `in 5 s` when `then` is later |
| `ordinal(22)` | `22nd` |
| `plural(3, "file", "files")` | `3 files`; `{:w}` gives just `files` |
| `compact(1234567)` | `1.2M`; `{:.2}` gives `1.23M` |

- **Durations:** from one minute up, `human_duration` shows at most three
  units (`{:.N}` for 1 to 4), starting from the largest non-zero one. Units
  after the first are zero-padded. Below a minute it uses the largest unit
  that fits (`s`, `ms`, `us`, `ns`) with one decimal. Digits are truncated,
  never rounded up.
- **Relative times:** one unit, truncated: `s`, `min`, `h` or `d`. Under a
  second prints `just now`, or `now` for a future time.
- **Compact counts:** rounded half up, so `999950` gives `1.0M`, not
  `1000.0k`. Every integer type works, including the most negative value.
