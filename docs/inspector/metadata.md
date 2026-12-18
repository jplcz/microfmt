<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Inspector: metadata maps

The metadata map types attach heterogeneous, formatted properties to
diagnostic objects without allocation or virtual dispatch.

## Choose the appropriate type

`metadata_map` (`generator_ref<property_entry>`) is a type-erased,
non-owning generator view, like Rust's `&mut dyn FnMut(&mut Property) -> bool`.
It borrows caller-owned state and steps it with a typed callback. Each
`get_next` call asks the callback to populate one `property_entry`; returning
`false` ends iteration. A default-constructed `metadata_map` is empty.

A `property_entry` is a key and a borrowed value with the way to print it.
Build one with `property_entry::of(key, value)`, which prints with
`formatter<T>`, or `property_entry::with<&print>(key, value)`, which prints
with `void print(const T &, const sink &) noexcept`. Neither accepts a
temporary value. A default-constructed entry has no value and prints `null`.

`concrete_metadata_map` manages a fixed-capacity table of `property_entry`
objects supplied by the caller. It does not allocate the table or copy the
property values. Use it when metadata is assembled locally and then exposed
as a `metadata_map`.

## Building a concrete map

```cpp
#include <microfmt/inspector/concrete_metadata_map.hpp>

microfmt::array<microfmt::property_entry, 4> entries{};
microfmt::concrete_metadata_map metadata(entries.as_span());

int priority = 5;
bool supervised = true;

metadata.set("priority", priority);
metadata.set("supervised", supervised);

microfmt::concrete_metadata_map::span_iteration_state state;
auto view = metadata.make_view(state);
microfmt::format_to(output, "{}", view);
// {"priority": 5, "supervised": true}
```

`set` returns `false` when a new key would exceed the supplied capacity.
Setting an existing key updates its borrowed value and formatter without
increasing `size()`. Values can have different formattable types.

The keys, entry storage, values, concrete map, and iteration state are all
caller-owned. They must remain alive until the view has finished formatting.
Both keys and values are borrowed: `set` rejects a temporary value, and
reloco-tidy checks that the map does not outlive what it borrows.

## Iteration state

Formatting consumes the current generator state. Call `make_view(state)` again
to reset the state before another traversal:

```cpp
auto first = metadata.make_view(state);
microfmt::format_to(output, "{}", first);

priority = 7;
auto second = metadata.make_view(state);
microfmt::format_to(output, "{}", second);
```

Do not create a view from a temporary `concrete_metadata_map`; the rvalue
overload is deleted. A `metadata_map` built from a callback borrows its state
in the same way, so the state must outlive all calls to `get_next`.

## Direct generator views

For metadata produced incrementally, keep the iteration state in a struct of
your own and write a `noexcept` callback that steps it:

```cpp
struct counters_state {
  const counters *source;  // or a span of what is left to visit
  int step = 0;
};

bool next_counter(counters_state &state, microfmt::property_entry &out) noexcept {
  switch (state.step++) {
  case 0:
    out = microfmt::property_entry::of("rx", state.source->rx);
    return true;
  case 1:
    out = microfmt::property_entry::of("tx", state.source->tx);
    return true;
  default:
    return false;
  }
}

counters_state state{&totals};
auto view = microfmt::metadata_map::of<&next_counter>(state);
```

The callback controls ordering and termination. An empty `metadata_map`
returns `false` from `get_next`. An entry without a value formats as `null`.

The formatter emits JSON-like diagnostic text. Keys are surrounded with
quotes but are not escaped, so use trusted, prevalidated diagnostic keys.

## Markdown tables

`microfmt::md::write_metadata_table` consumes a `metadata_map` and writes each
property as a row in a two-column Markdown table. Supply a character scratch
buffer large enough for the longest formatted value:

```cpp
microfmt::concrete_metadata_map::span_iteration_state state;
microfmt::array<char, 64> value_scratch{};

microfmt::md::writer document(output);
microfmt::md::write_metadata_table(
    document, metadata.make_view(state), value_scratch.as_span(), "Runtime Metadata");
```

See `examples/metadata_table_demo.cpp` for a complete application that streams
the generated document to standard output.
