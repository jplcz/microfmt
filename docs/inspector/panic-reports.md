<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar

SPDX-License-Identifier: BSD-2-Clause
-->

# Panic reports and source lines

## Panic reports (`inspector/panic_report.hpp`)

One call prints all that is known when a kernel or a firmware dies. Every buffer is yours, and no function needs more
than 256 bytes of stack.

```cpp
namespace panic = microfmt::panic;
static panic::progress state;                    // one for the system

panic::print_report(uart, state, {"page fault", {}, cpu, task_name},
                    panic::registers<microfmt::aarch64_abi_traits>(regs),
                    panic::backtrace(frames, resolver, symbols).with_lines(debug, load_bias, work.as_span()),
                    panic::stack(space, region),
                    panic::waits(all_tasks),
                    panic::last_lines(log_ring, 20),
                    panic::section("heap", [&](const microfmt::sink &out) noexcept { heap.print(out); }));
```

All parts are optional, and come in the order you give them.

**If the report itself faults,** make the same call from the fault handler. `progress` knows how far the report got: the
call names the part that failed and goes on with the next one. A second CPU that panics meanwhile gets `false` and prints
nothing.

## Source lines (`inspector/source_locator.hpp`)

`source_locator` finds the function, file and line of an address in the DWARF debug information (versions 2 to 5) of an
ELF file, with the functions that were inlined there:

```cpp
const auto debug = microfmt::source_locator::open(file_bytes);
reloco::array<microfmt::source_frame, 8> work{};
for (const auto &f : debug->frames(pc - load_bias, work.as_span())) {
  microfmt::println(out, "{}", f);
}
// parse_header (inlined) at http.c:120:9
// serve at http.c:311:5
```

- **Return addresses:** look up the address before it, or you get the line after the call. `panic::backtrace` does.
- **Speed:** it reads from the start each time, which can take 100 ms for a large program. It is for crash handlers and
  tools.
- **Not supported:** compressed sections (`-gz`) and split debug information (`-gsplit-dwarf`).
- **Damaged data** gives wrong or no answers, but is never read beyond its end.
