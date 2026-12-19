<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Ranges and structured values

These formatters traverse existing values without collecting their output in
an intermediate container. Their views borrow the underlying range,
descriptor, predicate, or reflected object.

For fixed storage in firmware and kernel-oriented code, prefer
`microfmt::array` and expose it as a `microfmt::span` when an API needs a
contiguous view. Standard ranges remain supported for interoperability and
application code where their allocation and access behavior is intentional.

## Shared delimiter convention

Several range-like formatters consume a leading delimiter flag and forward
the remaining specifier to their elements:

| Flag | Delimiters |
|---|---|
| `b` | `[` and `]` |
| `c` | `{` and `}` |
| `n` | No outer delimiters |
| `p` | `(` and `)`; tuple formatter only |

## `ranges.hpp`

`join(range, delimiter)` and `join(first, last, delimiter)` create a
`join_view`. The complete replacement-field specifier is forwarded to every
element.

```cpp
microfmt::format_to(out, "{:04X}", microfmt::join(values, ", "));
```

In C++20 and later, `join_as<Delimiter, ElementSpec>(range)` stores delimiter
and element formatting in the type. A runtime specifier is used only when the
compile-time `ElementSpec` is empty. See `examples/ranges_demo.cpp`.

## `sequence_views.hpp`

`enumerate()` and `zip()` complement `join()` when you want to see *which*
element is which, e.g. when logging a list of sensor readings. Both borrow
their ranges (rvalue ranges are rejected at compile time) and forward the
format spec to every element.

```cpp
#include <microfmt/formatters/sequence_views.hpp>

const std::vector<int> ids{10, 255};
const std::vector<int> temps{7, 8, 9};
// enumerate: index then value; {:x} is applied to each value -> "0: a, 1: ff"
microfmt::format_to(out, "{:x}", microfmt::enumerate(ids));
// zip: pairs, stopping at the shorter range -> "(10, 7), (255, 8)"
microfmt::format_to(out, "{}", microfmt::zip(ids, temps));
// the second argument of both factories changes the delimiter between items
```

## `filter_view.hpp`

`filter(range, predicate)` and `filter(span, predicate)` create a view that
visits only matching elements. `filter(pointer, count, predicate)` is the
unsafe raw-pointer form.

```cpp
auto even = microfmt::filter(values, [](int value) {
  return value % 2 == 0;
});
microfmt::format_to(out, "{:n}", even);
```

Use `b`, `c`, or `n` for outer delimiters. The remainder of the specifier is
forwarded to each selected element. See `examples/filter_view_demo.cpp`.

## `repeated_view.hpp`

`repeat(value, count)` and `repeat(value, count, separator)` create a view
that formats the same value `count` times, optionally joined by `separator`.

```cpp
microfmt::format_to(out, "{}", microfmt::repeat('*', 5));
microfmt::format_to(out, "{:04x}", microfmt::repeat(0x2A, 3, "|"));
```

The complete replacement-field specifier is forwarded to the wrapped value's
formatter and re-applied on every repetition.

## `map_view.hpp`

`map_view(container)` formats standard map-like entries as
`key: value`. Overloads accept custom key/value extractors, and spans (held
by value, so `map_view(entries.subspan(1))` works). The iterator/sentinel
overload is unsafe, as for `join`: nothing proves the pair is a valid range.

```cpp
microfmt::format_to(out, "{}", microfmt::map_view(settings));
```

Use `b`, `c`, or `n` for delimiters. The remaining specifier is forwarded to
both keys and values. See `examples/map_view_demo.cpp`.

## `tuple.hpp`

Tuple-like types detected through `std::tuple_size`, including
`std::tuple` and `std::pair`, are formatted directly. Types exposing
`.data()` are excluded to avoid treating array-like containers as tuples.

Use `b`, `c`, `n`, or `p` for delimiters. The remaining specifier is forwarded
to every tuple element.

```cpp
microfmt::format_to(out, "{:p04X}", std::tuple{1, 2, 3});
```

See `examples/tuple_demo.cpp`.

## `reloco.hpp`

Formats concrete `jplcz_reloco` container/value types **directly** -- no
adapter call needed:

* `formatter<reloco::vector<T>>` and `formatter<reloco::inline_vector<T,
  Capacity>>` format as `[val1, val2, ...]`.
* `formatter<reloco::flat_set<T, Compare>>` and
  `formatter<reloco::inline_flat_set<T, Capacity, Compare>>` format their
  (sorted, unique) elements as `[val1, val2, ...]`.
* `formatter<reloco::flat_map<Key, Mapped, Compare>>` and
  `formatter<reloco::inline_flat_map<Key, Mapped, Capacity, Compare>>` format
  as `{key1: val1, key2: val2, ...}`.
* `formatter<reloco::basic_string<CharT, TraitsT>>`,
  `formatter<reloco::basic_inline_string<Capacity, CharT, TraitsT>>`, and
  `formatter<reloco::basic_sso_string<CharT, TraitsT>>` write the string's
  characters directly (delegating to `.view()`), the same as
  `microfmt::string_view`.
* `formatter<microfmt::value_ptr<T>>`, `formatter<reloco::unique_ptr<T>>`,
  and `formatter<reloco::shared_ptr<T>>` format the pointee's value directly,
  or the literal text `(null)` when empty.
* `formatter<microfmt::value_ref<T>>` always formats the referenced value
  directly (never null).
* `formatter<reloco::weak_ptr<T>>` attempts to `lock()` the pointee: formats
  its value if still alive, or the literal text `(expired)` otherwise.
* `formatter<reloco::duration>` formats as `sec.frac` with a trailing `s`
  unit, mirroring `formatters/posix_time.hpp`'s `timespec`/`timeval`
  formatters (which `reloco::duration` shares its `(seconds,
  subsec_nanoseconds)` representation with). Accepts the same `m`/`3`,
  `u`/`6`, `n`/`9` fractional-precision suffixes (default `9`, nanoseconds)
  and the `r`/`R` flag to suppress the trailing `s` unit.
* `formatter<reloco::instant>` formats as `HH:MM:SS.mmm`: the value's own
  elapsed time since the default-constructed ("zero") `instant`, the
  closest analog to `std::chrono::steady_clock`'s own opaque epoch --
  `instant` itself carries no defined epoch (see `<reloco/instant.hpp>`),
  so it cannot be rendered as a calendar timestamp.

The replacement-field specifier (e.g. `{:04X}`) cascades down to each
element/value (for maps, both keys and values receive it).

```cpp
#include <microfmt/formatters/reloco.hpp>

reloco::vector<int> values = ...;
microfmt::format_to(out, "{}", values);
```

`reloco::function_ref<Sig>` intentionally has **no** formatter: there is no
safe way to introspect or print a bound callable's identity without invoking
it (which would have side effects).

### Type-erased container adapters (fallback)

The formatters above cover concrete types directly. For containers that only
satisfy `reloco::collection_view_traits`/`container_ref_traits` (or custom
container types), a type-erased fallback remains available -- at the cost of
an explicit adapter call at each use site:

* `formatter<reloco::collection_view<T>>` formats a type-erased,
  vtable-backed view over any contiguous container (`reloco::vector<T>`,
  `reloco::span<T>`, `reloco::array<T, N>`, ...) as `[val1, val2, ...]`.
  `as_collection_view(container)` builds one from a container that satisfies
  `reloco::collection_view_traits`.
* `formatter<reloco::detail::mutable_sequence_container_ref<T>>` formats
  sequence container adapters the same way.
* `formatter<reloco::detail::mutable_associative_container_ref<T, Key>>`
  formats associative container adapters (e.g. `flat_set`/map adapters) as
  `{key1: val1, key2: val2, ...}`; the specifier applies to the values, not
  the keys.

```cpp
reloco::vector<int> values = ...;
microfmt::format_to(out, "{}", microfmt::as_collection_view(values));
```

See `examples/reloco_demo.cpp`.

## `reloco_debug.hpp`

Kept deliberately separate from `reloco.hpp`: that header owns every
`microfmt::formatter<T>` (`{}`/Display-style) specialization for
`jplcz_reloco` types and stays that way; this header only ever adds
`reloco::Debug<T>` (`{:?}`/`as_debug()`-priority) specializations, so
each customization point's specializations live in their own respective
place.

Most `jplcz_reloco` container/pointer types deliberately do **not** get a
`Debug<T>` specialization here, because they do not need one:
`reloco.hpp`'s existing `formatter<T>` specializations for them are built
on `microfmt::detail::element_formatter<T>`, which already tries
`formatter<T>`, then `Display<T>`, then `Debug<T>` for whatever
element/pointee type it is given. A `rc<T>`/`unique_ptr<T>`/
`shared_ptr<T>`/`cow<T>` wrapping a `T` that only has `Debug<T>` (e.g. a
`MICROFMT_REFLECT_FORMAT`-annotated struct, see `docs/reflection.md`)
already renders that inner `Debug<T>` correctly with no changes needed.

`reloco::any` is the one common `jplcz_reloco` type this covers, because
it is the one case `reloco.hpp` structurally cannot: being type-erased,
no `formatter<reloco::any>` can exist that knows how to format whatever
value is actually held -- only *what type* is held can be reported, and
that comes from `reloco::type_id` (reloco's own non-RTTI type identity,
see `<reloco/type_id.hpp>`), never from `typeid(T)`/compiler RTTI
(`reloco::type_id_tag<T>::name()` only falls back to `typeid(T).name()`
as an opt-in, secondary source when the consumer both enables RTTI and
defines `RELOCO_IMPLICIT_TYPEID`; an explicit `RELOCO_TYPE_ID_NAME`
registration always wins regardless):

```cpp
#include <microfmt/formatters/reloco_debug.hpp>

reloco::any value = ...;
microfmt::format_to(out, "{}", microfmt::as_debug(value)); // "any(int)", "any(<unnamed type>)", or "any(<no type>)"
```

## `grid_view.hpp`

`reg_grid_desc<WordType, N>` describes a titled, named grid of words.
`make_reg_grid(data, descriptor)` returns a `reg_grid_view` that displays the
words as aligned hexadecimal register values.

Descriptors should normally be `constexpr`:

```cpp
inline constexpr auto registers =
    microfmt::reg_grid_desc<uint32_t, 4>{
        "DMA state", 2, {"CCR", "COUNT", "PERIPH", "MEMORY"}};

microfmt::format_to(out, "{}", microfmt::make_reg_grid(dma, registers));
```

The source object must contain at least `N * sizeof(WordType)` bytes. The
formatter has no custom specifier. See `examples/grid_view_demo.cpp`.

## `math.hpp`

`vec(array)`, `vec3(x, y, z)`, and `mat<T, Rows, Cols>(flat_array)` create
vector and row-major matrix views. The complete specifier is forwarded to
every element.

```cpp
const float matrix_data[]{1, 2, 3, 4};
microfmt::format_to(out, "{:.2f}", microfmt::mat<float, 2, 2>(matrix_data));
```

The matrix factory requires a compile-time-sized array with exactly
`Rows * Cols` elements. See `examples/math_demo.cpp`.

## `monad.hpp`

`std::optional<T>` and `reloco::optional<T>` format as `Some(value)` or
`None`. `microfmt::expected<T, E>` (a `reloco::expected` alias) formats as
`Ok(value)`/`Ok()` or `Err(error)`. In C++23 builds with library support for
`<expected>`, `std::expected<T, E>` also receives a direct formatter.
`microfmt::checked_value<T>` (a `reloco::checked_value` alias) formats the
held value directly -- no wrapper, since it always holds a `T` once
constructed -- or the literal text `<moved-from>` once the value has been
moved out of.

The full specifier is forwarded to the contained value or error:

```cpp
microfmt::format_to(out, "{:04X}", std::optional<uint16_t>{0x2a});
microfmt::format_to(out, "{:04X}", microfmt::expected<uint16_t, int>{0x2a});
```

See `examples/monad_demo.cpp`.

## `reflection.hpp`

Experimental header providing the live formatters for a P2996-capable
compiler built with `-std=c++26 -freflection` (GCC 16+ trunk as of this
writing); its content simply does not exist under any other build
(including it is a silent no-op, not an error), so it never needs its own
`#if RELOCO_HAS_REFLECTION` guard around the `#include`. It provides the
same reflected enum/struct formatting `boost_describe.hpp` does, without a
Boost dependency or a per-field description macro:

* every enum type formats automatically -- declared enumerator name, or
  the underlying numeric value as a fallback for an unmapped value -- with
  no opt-in needed;
* a struct/class type formats its public non-static data members as
  `{name: value, ...}`, but only once opted in with
  `MICROFMT_REFLECT_FORMAT(Type)` (mirroring Rust's `#[derive(Debug)]`,
  which is likewise per-type opt-in, not a blanket default).

The formatters accept no custom specifier.

```cpp
struct point { int x; int y; };
MICROFMT_REFLECT_FORMAT(point);

microfmt::format_to(out, "{}", point{3, 4}); // {x: 3, y: 4}
```

Unlike `BOOST_DESCRIBE_STRUCT`, no field list is required -- reflection
enumerates the type's members itself, so there is nothing to keep in sync
as fields are added or removed. See [Reflection support](../reflection.md)
for how `microfmt` uses reflection and
[reloco's own reflection writeup](https://github.com/jplcz/reloco/blob/main/docs/reflection.md)
for the underlying P2996 mechanics both libraries share (`RELOCO_HAS_REFLECTION`,
`access_context`, splicing, ...). See `examples/reflection_demo.cpp` for a
runnable comparison against the `boost_describe.hpp` example above.

## `boost_describe.hpp`

When Boost.Describe and Boost.MP11 are available, described enums and
structures receive automatic formatters:

* described enum values render using their declared names;
* unknown enum values fall back to their underlying numeric value;
* described public members render as `{name: value, ...}`.

The formatters accept no custom specifier.

```cpp
BOOST_DESCRIBE_STRUCT(status, (), (code, message))
microfmt::format_to(out, "{}", current_status);
```

See `examples/describe_demo.cpp`.

## Boost formatters

Boost integrations are opt-in headers: the caller must provide Boost and
include only the required formatter family.

| Header | Supported types |
|---|---|
| `boost_monad.hpp` | `boost::optional`, Boost.Variant2, Boost.Outcome results |
| `boost_containers.hpp` | `boost::container::static_vector` and `small_vector` |
| `boost_system.hpp` | Boost.System error codes and conditions |
| `boost_net.hpp` | Boost.Asio IPv4/IPv6 addresses and IP endpoints |
| `boost_values.hpp` | Dynamic bitsets, rationals, and tribools |
| `boost_time.hpp` | Boost.Chrono durations/time points and Boost.DateTime values |

Optional and result values use `Some`/`None` and `Ok`/`Err`, matching the
standard-library formatters. Container and monad element specifiers are
forwarded to contained values.

Boost.Asio addresses are rendered directly from their byte representation.
`boost::dynamic_bitset` defaults to binary and supports `x`, `X`, `b`, and
`#` (prefix); this avoids allocating a temporary string.
