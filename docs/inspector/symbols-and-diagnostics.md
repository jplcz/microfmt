<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Inspector: symbols and diagnostics

Symbol and diagnostic views turn raw addresses into useful crash output while
keeping string and resolver storage outside formatter stack frames.

## Enumerate target images

`elf_enumerator.hpp` describes loaded ELF images through
`elf_image_enumerator_ref`. An enumerator backend locates the target image
that owns an address and reports its load base plus relevant sections, including
ARM EXIDX ranges when present.

The erased reference derives its context type and operations from
`elf_image_enumerator_traits<Tag>`. `elf_image_enumerator<Tag>` retains that
context by value and exposes `ref()`; direct references can instead borrow a
caller-owned context. A backend can represent a process loader list, dump
modules, or a fixed firmware image table.

### `dl_elf_enumerator.hpp`: a ready-made `dladdr`/`dl_iterate_phdr` backend

`dl_elf_enumerator.hpp` provides a ready-to-use `elf_image_enumerator_traits`
specialization for Linux and BSD systems (guarded by an `#error` on other
OSes), backed by POSIX `dladdr()` and the glibc/BSD `dl_iterate_phdr()`
extension:

```cpp
#include <microfmt/inspector/dl_elf_enumerator.hpp>

microfmt::elf_image_enumerator<microfmt::dl_elf_enumerator_tag> enumerator(
    microfmt::dl_elf_enumerator_context{});
auto ref = enumerator.ref();

microfmt::elf_image_info info{};
if (ref.find_by_pc(program_counter, info)) {
  // info.image_name, info.load_base, info.image_size are populated.
}
```

`find_by_pc` resolves the owning image via `dladdr()` and cross-references
`dl_iterate_phdr()` to fill in `load_base`/`image_size` from the image's
`PT_LOAD` segments; `enumerate` walks every loaded image via
`dl_iterate_phdr()` directly. `dl_elf_enumerator_context` is stateless: both
operations query the dynamic linker directly and require no registration
step. `image_name` points to storage owned by the dynamic linker and remains
valid for as long as the corresponding image stays loaded.

Neither API exposes ELF section headers, but both unwind-table fields can
still be resolved from program headers alone on the platforms that emit
them: `exidx_start`/`exidx_end` come from the image's `PT_ARM_EXIDX` segment
(32-bit ARM/AArch32 `.ARM.exidx` tables), and `debug_frame_start`/
`debug_frame_end` come from decoding the `.eh_frame_hdr` pointed to by the
image's `PT_GNU_EH_FRAME` segment — the same technique libgcc's
`_Unwind_Find_FDE` and LLVM libunwind use to locate `.eh_frame` (not the
debug-only `.debug_frame` section, which has no program-header entry and is
typically not mapped at runtime at all). `debug_frame_end` is set to
`UINTPTR_MAX` in that case, since `.eh_frame_hdr` records where `.eh_frame`
starts but not its size; callers stop at the standard zero-length terminator
record instead. Both fields stay `0` on platforms or images lacking the
corresponding segment.

## Resolve and render symbols

`symbol_resolver_ref` dispatches address lookup to a
`symbol_resolver_traits<Tag>` implementation. A resolver produces a
`raw_resolved_symbol`; the reference derives offsets from the matched symbol
and image in `resolved_symbol_info`.

### `dl_symbol_resolver.hpp`: a ready-made `dladdr` backend

`dl_symbol_resolver.hpp` provides a ready-to-use `symbol_resolver_traits`
specialization for Linux and BSD systems (guarded by an `#error` on other
OSes), backed by POSIX `dladdr()`:

```cpp
#include <microfmt/inspector/dl_symbol_resolver.hpp>

auto resolver =
    microfmt::symbol_resolver_ref::make<microfmt::dl_symbol_resolver_tag>();

char name_scratch[128];
microfmt::symbol_resolution_cell symbol_context{microfmt::symbol_resolution_context{name_scratch}};
microfmt::format_to(output, "{:#}",
                    microfmt::make_remote_symbol(program_counter, resolver,
                                                 symbol_context));
// e.g. "my_app!my_namespace::my_function(int)+0x36"
```

`dladdr()` reports the nearest preceding symbol and its owning shared
object/executable for an address in the calling process. The resolver is
stateless (`context_type = void`); `symbol_name`/`image_name` point to storage
owned by the dynamic linker and remain valid for as long as the owning image
stays loaded, so `scratch` is unused. Build with `-rdynamic` (or export
dynamic symbols by other means) so non-exported/static symbols in the main
executable are visible to `dladdr()`.

Use `remote_symbol_view` or `make_remote_symbol(...)` to format an address with
a resolver and a caller-owned `symbol_resolution_context`. The context keeps
both symbol-name scratch and resolver temporaries outside formatter stack
frames. Views reach it through a `symbol_resolution_cell` (a
`reloco::ref_cell`), since formatting writes it through a `const` view; a view
whose context is already borrowed prints the bare address:

```cpp
char name_scratch[128];
microfmt::symbol_resolution_cell symbol_context{microfmt::symbol_resolution_context{name_scratch}};
auto view =
    microfmt::make_remote_symbol(program_counter, resolver, symbol_context);
microfmt::format_to(output, "pc={:#}", view);
```

The `#` form requests detailed symbol output where supported. If resolution
fails, the view still renders an address or fault-oriented representation, so
diagnostic output remains useful without symbols.

## Demangling

`demangle.hpp` provides bounded C++ symbol presentation through
`demangle_view` and the associated helpers. Demangling is part of rendering
policy: keep its target text and working storage in the view or resolver
context rather than creating a large formatter-local buffer.

`itanium_demangler::format_type(name, sink)` demangles a bare mangled type
instead of a whole symbol, such as an Itanium `type_info` name:
`N2ns7DerivedE` becomes `ns::Derived`. Names it cannot parse, including ones
with back-references (`S_`), are written raw, so the output is never a guess.

Use a resolver's demangling option only when its additional code and output are
appropriate for the diagnostic path. Stripped images and non-C++ symbols
should continue to render cleanly.

## Diagnostic views

`remote_diagnostics.hpp` combines address, symbol, and memory-read results
into fault-aware diagnostic text. It is useful for return addresses, function
references, and failures discovered by a remote renderer.

`remote_diag_ref<T>::load()` returns
`expected<T *, remote_load_error>`, using the same null-address,
scratch-size/alignment, invalid-space, and read-failure diagnostics as
`remote_ref<T>`. Its formatter converts a failed load into symbol-aware fault
text, while direct callers can inspect the error and choose their own recovery
policy.

Pass a `symbol_resolution_cell` to every symbol or diagnostic view. Its
bounded scratch span and temporary records must remain exclusive to that
formatting operation; nested symbol formatting needs a separate context so an
inner resolver cannot overwrite text that an outer view still references.

## Primary use case: an in-process crash handler

`examples/crash_handler_demo.cpp` is a complete, standalone program combining
this guide's `dl_symbol_resolver.hpp` with the register contexts and
`ucontext_adapter.hpp` backend from
[Architectures and registers](architectures-and-registers.md). It installs a
real `SIGSEGV`/`SIGBUS` handler that, on a genuine fault, dumps all CPU
registers and resolves the faulting program counter to a demangled
`image!symbol+offset` string, then terminates the process. Reading it end to
end is a good way to see how the address-space, register-context, and
symbol-resolver layers described across these guides fit together in a single
diagnostic path.
