<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar

SPDX-License-Identifier: BSD-2-Clause
-->

# Fuzzing

microfmt reads text it does not control: format strings chosen at run time, printf formats from config files,
input to `scan` and the number parsers, source code for the lexer and expression parser, packets, log files, and the
tables that stacks are unwound with. `fuzz/` holds
[libFuzzer](https://llvm.org/docs/LibFuzzer.html) harnesses that run them on generated inputs under AddressSanitizer
and UndefinedBehaviorSanitizer (signed overflow traps, as in every microfmt build).

## Harnesses

| Harness | Covers | Checks beyond "no crash" |
|---|---|---|
| `fuzz_format` | `format_to` with a runtime format string over integers, strings, characters, booleans and floats (widths and precisions from arguments included) | A fixed-size sink receives a prefix of the full output; the same input formats the same way twice |
| `fuzz_printf` | `printf_to` and `snprintf` with a runtime format and typed arguments | `written` counts the bytes produced; an error's offset points at a `%`; `snprintf` fails as `printf_to` does and writes a NUL-terminated prefix of its output |
| `fuzz_scan` | `scan` and `scan_prefix` with runtime format and text, into integers, floats, words, characters and booleans | `consumed` stays inside the text; `scan` succeeds exactly when `scan_prefix` consumes the whole text; scanned words come from the text |
| `fuzz_numbers` | `parse<T>` for every integer width in every radix, `float` and `double` | **Differential against `std::from_chars`**: same acceptance and value for integers, same bits for floats (an underflow, which `parse` rounds to zero as Rust does, aside) |
| `fuzz_lexer` | The lexer under every preset (C, C++, Lua, SQL, TOML, INI, config, JSON), with and without whitespace and comment tokens; `parse_expression` over a small integer grammar | Tokens are the source's bytes at their offsets, move forward, consume input and end within size + 1 tokens; `peek()` matches `next()`; expression errors point into the source; parsing is deterministic |
| `fuzz_captures` | Summaries of Ethernet, IP and USB packets, and files of translations (`.mo`) | A summary is one line of less than 256 characters; texts of translations lie in the file |
| `fuzz_deferred` | Records of deferred logs that are printed on another machine, with a damaged table of formats or damaged arguments | The arguments fit their array; every record found can be printed, also in full |
| `fuzz_gdb` | Both sides of GDB's remote protocol, C++ symbols | What is decoded lies in the buffer; a request is the same after it was written and read again; a symbol gives the same name twice |
| `fuzz_unwind` | Stacks that are unwound with damaged tables: DWARF call frame information for six architectures, and Arm's exception tables | A step ends, and reads only the memory it was given |
| `fuzz_sealed_log` | `log_opener` over files of encrypted batches that were cut, changed, repeated and mixed with other bytes | Only batches as they were written come out, with their numbers; the reader ends at the end of the file |

Each harness starts with control bytes that pick the arguments, the type or the preset; the comment at the top of
each file describes its input layout. A runtime format may ask for any width (`{:999999999}`): the harnesses count
such output but keep only its first 4 KiB.

## Running

```sh
CXX=clang++ scripts/run-fuzzers.sh                          # every harness, 60 s each, in parallel
CXX=clang++ scripts/run-fuzzers.sh build-fuzz 600 fuzz_scan  # one harness for 10 minutes
```

The script configures `build-fuzz/` with `JPLCZ_MICROFMT_BUILD_FUZZERS=ON`, builds the harnesses and fuzzes each one
from a copy of its seed corpus in `build-fuzz/fuzz-work/<harness>/`. It exits non-zero and lists the crash files if
any harness fails. `JPLCZ_MICROFMT_FUZZ_JOBS` limits how many run at once; `JPLCZ_MICROFMT_RELOCO_SOURCE_DIR` points
at a local reloco checkout.

CI (`.github/workflows/fuzz.yml`) runs every harness for 60 s on pushes and pull requests that touch `include/`,
`fuzz/` or the build, for 10 minutes weekly, and for a chosen time when started by hand. A failed run keeps the crash
files and logs as the `fuzz-findings` artifact: add a reproducer to `fuzz/corpus/<harness>/` with its fix.

Every seed corpus (`fuzz/corpus/<harness>/`) also runs under CTest (`Fuzz.<harness>.corpus`); with a compiler other
than Clang, `JPLCZ_MICROFMT_FUZZ_ENGINE=standalone` links the harnesses with a main that only replays files. Copy a
crash reproducer into the corpus once it is fixed, so it stays a regression test.
