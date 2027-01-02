# Changelog

## Unreleased

Needs a reloco newer than 0.17.0.

- `test.hpp`: the unit tests of reloco (`reloco/test.hpp`), whose failures print each value that has a formatter, bytes as
  hex, and `MICROFMT_CHECK_FMT("0x2a", "{:#x}", 42)` for formatted texts (`docs/testing.md`).
- `test_main.hpp`: `MICROFMT_TEST_MAIN()`, a program of tests that prints in colours on a terminal.

## v0.11.0

Needs reloco 0.15.0 or newer.

- Floating point is opt-in: `float` and `double` can be printed, parsed, logged and traced only with
  `RELOCO_ENABLE_FLOAT`. `reloco::fixed_point` is printed with integer arithmetic, and width works.
- `sinks/packed_log_sink.hpp`: compressed log files, which `zcat` or `lz4cat` read. With `log/log_sealing.hpp` they are
  encrypted for a key that is not on the machine; `microfmt-logopen` or `log_opener` read them.
- `sinks/flash_log_sink.hpp`: log records in flash memory that survive a loss of power, also compressed and encrypted.
- `sinks/live_area.hpp`: lines at the bottom of a terminal that change in place while other output goes on above them;
  `sinks/progress_line.hpp`: progress bars with speed and time left; `sinks/live_log_sink.hpp`: logs above them.
- `trace/ctf_trace.hpp`: traces in the Common Trace Format, for Trace Compass and `babeltrace2`.
- `trace/function_trace.hpp`: records which functions are called and how long they take (`-finstrument-functions`), and shows it as text, in Perfetto, or as CTF.

### Changed

- `dwarf_unwinder_context` refers to its storage as `const ref_cell<..> &`, as `arm_exidx_unwinder_context` does; it
  held pointers. `dwarf_unwinder_holder` is used as before.

### Fixed

- Unwinding with DWARF stops at an entry with a damaged length, which could make it look at the same entry forever.
- Damaged DWARF tables are refused: they could stop programs that trap on overflow, repeat for ever, or give the wrong
  caller when more states were saved than there is room for.
- Demangling a name with a length near 2^64 ends.
- The summary of a frame shows at most four VLAN tags; a frame of nothing but tags filled the log.
- `struct bintime` with the least number of seconds is printed; it stopped programs that trap on overflow.

## v0.10.0

Needs reloco 0.12.0 or newer.

- `formatters/reloco_coap.hpp`, `formatters/reloco_modbus.hpp`, `formatters/reloco_mqtt.hpp`: messages of reloco's CoAP,
  Modbus and MQTT in a line.

## v0.9.0

Needs reloco 0.11.0 or newer.

### Added

Logging:

- `log/deferred.hpp`: records sent as a number and raw arguments; `microfmt-decode` or `log/deferred_decoder.hpp` make
  the text on the host, from the ELF file.
- `log/filter.hpp`: levels per module (`warn,net=debug`), changeable at run time.
- `log/scope.hpp`: nested scopes with fields, printed by all sinks.
- `log/syslog5424.hpp`: RFC 5424 records with structured data, for UDP, TCP and TLS.
- `sinks/io_log_sink.hpp`: sends records through a `reloco::io` reactor without blocking; counts dropped ones.
- `sinks/otlp_http_sink.hpp`: sends records to an OpenTelemetry collector.

Diagnostics:

- `inspector/panic_report.hpp`: registers, backtrace, stack, waiting threads and last log lines by one call that survives
  faults of its own.
- `inspector/source_locator.hpp`: functions, inlined ones too, and lines from DWARF 2 to 5.
- `trace/chrome_trace.hpp`: trace files for Perfetto.
- `capture/pcapng.hpp`, `capture/packet_summary.hpp`: files for Wireshark, and packets in a line.

Formatting:

- `formatters/table.hpp`, `text_diff.hpp`, `text_width.hpp`: tables, differences, widths in terminal columns.
- `formatters/reloco_net.hpp`, `reloco_http.hpp`, `reloco_histogram.hpp`: newer reloco types.
- `i18n/messages.hpp`: translated messages with plural forms, from tables or gettext `.mo` files.

Build:

- `JPLCZ_MICROFMT_INSTALL_TOOLS` installs `microfmt-decode`.

### Changed

- CMake fetches the reloco release this version was tested with, not `master`. `JPLCZ_MICROFMT_RELOCO_GIT_TAG`, now
  also read from the environment, selects another.

### Fixed

- `MICROFMT_SHARED` libraries lacked the code of `base_views.hpp`.

## v0.8.0

microfmt follows reloco's Rust-style memory safety (checked by reloco-tidy): raw pointers stay in `RELOCO_UNSAFE`
code behind safe wrappers. Needs reloco 0.10.0 or newer.

### Breaking

I/O and sinks:

- Stdio printing takes `reloco::c_file` (`c_file::out()`/`err()`, `owned_c_file::borrow()`, unsafe
  `c_file::from_raw`) instead of `std::FILE *`: `print`, `println`, `file_sink`, `fprintf`.
- Descriptors are `reloco::c_fd`/`owned_c_fd` instead of `int`: `fd_sink`, `print`/`println`, `socket_sink`,
  `journald_native_sink`, `journald_native_open()`.
- `posix_fd_sink`, `posix_fd_log_sink`, `rotating_file_sink` alias `basic_*` sinks over system traits; errors are
  `reloco::result`, not `errno`.
- `uart_sink`, `chunked_sink` and `itm_sink`'s access constructor take `reloco::function_ref` callbacks instead of
  `void *` plus function pointers; `itm_sink(port_addr)` is unsafe.
- `sbuf_sink` borrows `SBufT &`; `space_notifier` wraps a `function_ref<void()>`.
- Type-erased handles (address spaces, symbol resolvers, sinks) take `const` contexts.

Logging:

- Loggers are Sync: atomic level (`set_level` is `const`, `get_level` not `constexpr`), `reloco::mutex` by default,
  sinks in a `guarded_mutex`; `null_mutex` loggers are single-threaded.
- Loggers hold `sync_log_sink`s (Sync backends with `const context_type &` traits, or unsafe
  `sync_log_sink::unsynchronized`); non-Sync sinks go to the new `local_logger`.
- Extended sinks are Sync the same way (`extended_log_sink::unsynchronized`); JSON/CBOR `as_extended_sink()` is
  unsafe; the meta callback is `log_meta (*)(const log_msg &)`.
- `default_logger()`/`set_default_logger` use `const logger *`; `set_default_logger` is unsafe.

Unsafe raw-pointer APIs (each has a span-based safe form):

- `join(first, last)`, `join_as`, `map_view(first, last, ...)`, `raw_range`, `filter(ptr, count, pred)`,
  `escaped(ptr, len)`, `as_wide_string(ptr[, len])`; `join_view`/`join_as_view` take one `Source`.
- `measure_local_stack`, `quick_local_stack_check`, `paint_local_stack`; wait channels' `unlock`/`wait_for`;
  the untyped `remote_page_table_layout_ref(state, callbacks)` constructor.
- `value_ptr`/`value_ref` format as their address.

Inspector and remote data:

- Remote struct fields are copied out of loaded bytes: field types must be `is_from_bytes_v`;
  `remote_field_traits<T>::format` takes the field's bytes; `remote_object_view::load_raw()` returns them.
- Memory-pattern scanners need `RELOCO_FROM_BYTES` types; predicates are `function_ref`.
- Register contexts take byte spans (`read_register`/`write_register`, `read_raw`/`write_raw`).
- Wait-graph traits and reports use `optional_ref` (`blocked_on`, `owner`, `blocker`, ...); `wait_link(ptr)` is
  unsafe.
- Inspector metadata is a `generator_ref<property_entry>`; tasks list threads through `thread_source`.
- Symbol views take a `symbol_resolution_cell` (`ref_cell<symbol_resolution_context>`).
- `remote_container_view` borrows `const Context &`; `hexdump_checked` takes a `hexdump_reader`
  (`memory_reader_fn_t` is gone).

Parsing:

- Parser combinators take the pool as an argument: `pooled(rule)`, run with `parse_choice`/`attempt`/
  `parse_optional(ts, pool, ...)`; `node_pool::get` returns a reference, `try_get` an `optional_ref`.
- `parse_expression(ts, grammar, actions)`: `make_mixfix` is static, `make_mixfix(op, Parser &p)`, using
  `p.parse(prec)`, `p.stream()` and `p.actions()`.

Writers and records:

- `end()` on the JSON/CBOR writers and `commit()`/`rollback()` on `log_record_tx` consume the object
  (`std::move(w).end()`); the `as_known()` helpers are gone.

### Added

- `local_logger` (`basic_local_logger<MaxSinks, Capacity>`).
- Span forms: `filter(span, pred)`, array `as_wide_string`, `make_remote_string32`/`make_remote_ref32` scratch spans;
  `reloco::array` for `MICROFMT_DEFINE_REGISTER_TYPE` fields, `vec`/`mat`.
- `remote_page_table_layout_ref::bind<Describe, Decode>(levels, state)`.
- `make_binary`/`make_prefix`/`make_ternary` may take a trailing `const token_stream &`.

### Changed

- `scratch_allocator` allocations borrow it shared and live together (like bumpalo).
- `cpu_watchdog_state` operations are `const` (shared between CPUs), and `check_lockups`/`check_cpu_lockup` take
  `const` states.
- `once_flag`, `every_n_counter`, `rate_limiter` and `ansi::style::colors_enabled` are atomic.
- `memory_buffer<N>` is built on `reloco::sso_vector`; GDB/LLDB printers follow the new layouts.
- Views hold `optional_ref`/`reloco::array` instead of pointers and C arrays (`reg_grid_view`, `reg_view`,
  `vec3_view`, `thread_info`/`task_info` metadata, `rtt_control_block::id`, log sink metadata); reference results
  are `expected<T &, E>`.
- `container_sink` and the ring-buffer log sinks hold their target by reference; `pmr::arena_sink` uses a
  `std::pmr::vector`.
- `depth_guard::depth()` reborrows the counter.

### Removed

- The `{fmt}` compatibility layer (`formatters/fmt.hpp`, namespace `fmt`).

### Fixed

- A huge float precision or pointer width in a format string overflowed `int`; both saturate now.
- GDB packet metadata was misordered from `halt_reason` to `restart`.

## v0.7.0

### Added

- `formatters/redact.hpp`: `redact(v)` prints a sensitive value as `***`, `***` plus its last few characters, a short keyed SipHash (`#3f9a0c12`, so logs still correlate), or as is, under a process-wide atomic policy (`set_redaction_policy`) or a policy given for one value. It works for any formattable type, with the spec forwarded to its formatter, and never buffers the whole text.
- `formatters/human.hpp`: `human_duration` (`1h 02m 03s`, `1.5 ms`), `time_ago`/`time_until`/`relative_time` (`3 min ago`, `in 2 h`), `ordinal` (`22nd`), `plural` (`3 files`) and `compact` (`1.2k`, `3.4M`), using integer arithmetic only.
- `formatters/text_graphics.hpp`: `progress_bar` (`[#####-----] 52%`, or Unicode with eighth-cell steps), `sparkline` (`▁▂▅█▃`, or an ASCII ramp) and `bar_chart` (aligned label, bar and value lines). Scaling never overflows and nothing is buffered.
- `formatters/reloco_json.hpp`: `json_of(v)` and `cbor_of(v)` print any value reloco can serialize (structs described with `RELOCO_JSON_FIELDS`, reloco containers, `fixed_point`, ...) as JSON (`{:N}` indents) or CBOR (raw, or `{:x}` hex), streamed without allocating. Formatters for `reloco::json`, `reloco::json_cref` and `reloco::data_path`. `sink_data_target` and `hex_data_target` let `reloco::json_writer` and `reloco::cbor_writer` write to any microfmt sink. Needs the reloco version with `json.hpp`.
- `log/structured_sink.hpp`: `json_lines_log_sink` and `cbor_log_sink` write each log record as one JSON line or one CBOR map (time, level, logger, message, call site, and with an extended sink the `log_meta`). Records are built in a stack buffer and written in one call; a message that does not fit is cut to the longest prefix that does and marked `truncated`.
- `inspector/stack_usage.hpp`: `measure_stack_usage` reads a stack through an `address_space_ref` and reports its high-water mark (from the RTOS fill pattern: FreeRTOS, Zephyr, ThreadX presets, or any 1-8 byte pattern), current depth, guard zone and canary, with a formatter and `set_thread_stack_usage` for `thread_info`. It reads only the unused part, a scratch-sized chunk at a time. `paint_stack` fills a stack, or the part beyond a running thread's stack pointer. For a kernel inspecting its own threads (at thread exit, or from an exception handler), `measure_local_stack`, `quick_local_stack_check` (guard zone, stack pointer and canary only, no scan) and `paint_local_stack` work in place: no address space, scratch, allocation or lock, constant stack, and `RELOCO_NO_SANITIZE_ADDRESS` so KASAN/ASan stay quiet. Needs reloco with the `RELOCO_NO_SANITIZE_*` macros.
- `inspector/lockup_watchdog.hpp`: soft- and hard-lockup detection for kernels. Per-CPU `cpu_watchdog_state` stamps are updated from the timer tick (with a PC sample), context switches and `touch`. `check_lockups` (from another CPU) and `check_cpu_lockup` (from an NMI) report the CPU, the kind, the ticks stalled, the thread and the last PC, each lockup once. Wrap-safe 32-bit ticks; lock-free, allocation-free, NMI-safe, no 64-bit atomics.
- `inspector/wait_graph.hpp`: wait chains, deadlocks and priority inversion, read from the kernel's own thread and lock structures through `wait_graph_traits`. Three accessors are required (`blocked_on`, `owner`, `effective_priority`); names, ids, kinds and base priority are optional and used for printing. Ready-made `thread_wait_hook`/`wait_object_hook` serve kernels without such data. `analyze_wait_chain` uses Brent's cycle detection: constant memory, no allocation or recursion, bounded by `max_steps`. It reports the running blocker or unowned object at the end of the chain, a deadlock cycle (reported once per cycle) or a thread behind one, and the first owner running below the waiter's priority. Includes a chain formatter and `wait_graph_summary`.
- `inspector/structured.hpp`: `write_task_data`, `write_thread_data` and `write_metadata_data` export inspector data through reloco's JSON or CBOR writer, turning each property's printed value into a typed value when it is a JSON scalar.

## v0.6.0

### Fixed

- Tests failed under MSVC when a source file held non-ASCII literals: MSVC read them in the ANSI code page. Test targets now build with `/utf-8`; the library's interface flags are unchanged.

- `MICROFMT_SHARED` builds with MSVC failed with C2487: `detail::const_char_like` and `detail::int_formatter_specs` were exported both as whole classes and member by member, which Windows compilers other than MinGW GCC reject. They are now exported member by member only.
- `sinks/journald_native_sink.hpp` did not compile on macOS (no `SOCK_CLOEXEC` or `MSG_NOSIGNAL`). journald is Linux-only, so `journald_native_open()` and the socket constructor are now declared only on Linux; the constructor taking a send function works everywhere.
- `itanium_demangler::format_symbol` (and `demangle_view`) wrote partial demangled text followed by the raw symbol when parsing failed partway; it now validates first and writes either the demangled name or the raw symbol. Anonymous namespaces print as `(anonymous namespace)` rather than `_GLOBAL__N_1`, and integer template arguments (`Tmpl<int, 3>`, `A<true, -2u, (char)65>`) no longer fail the parse.
- The `system_clock` time-point formatter (`chrono.hpp`) wrote years before 0 as a wrapped 32-bit number; it now writes them ISO 8601-expanded (`-0001-12-31T...`), as it does years past 9999 (`+10000-...`).
- `gdb_printers.hpp` failed to assemble with Clang on 32-bit ARM, where `@` starts a comment: the generator (`tools/gdb/generate_embedded_header.py`) now emits `%progbits` there, as structo's already did.
- Under `MICROFMT_SHARED`, the process-default logger (`log::default_logger`/`set_default_logger`) now sits behind `MICROFMT_API` functions (new `log/logger.ipp`), defined only by `microfmt_compile.hpp`. Before, each shared object kept its own pointer in an inline function, so a logger set by the program never reached a plugin's `MICROFMT_LOG_*` calls.
- Under `MICROFMT_SHARED`, `ansi::style::colors_enabled` is defined once, in `ansi.ipp`. Before, its `inline` definition gave each DLL its own copy, and turning colors off in the program did not affect formatting done by the library.
- `microfmt_compile.hpp` now includes `formatters/ansi.hpp` and `log/logger.hpp`, so the shared library actually defines their `MICROFMT_API` functions (`ansi::emit_style` was missing before).
- `fallible_address_space.hpp` under `MICROFMT_SHARED`: the thread-local recovery slot now sits behind the `MICROFMT_API` functions `detail::fallible_tls_get`/`fallible_tls_set` (new `fallible_address_space.ipp`), defined only by the `MICROFMT_SHARED_BUILD` translation unit (`microfmt_compile.hpp`, POSIX targets). Before, each shared object had its own copy, so a fault in one module could reach another module's process-wide signal handler, which found no recovery context and re-raised the signal.
- `MICROFMT_FORMATTER_INSTANCE` under `-fvisibility=hidden` with GCC: the `formatter<Type>` members were left hidden, because GCC ignores the visibility attribute on an explicit instantiation after `microfmt_compile.hpp` has already instantiated the class. The `formatter` template now has default visibility under `MICROFMT_SHARED` (ELF), and the instantiation keeps `MICROFMT_API` only on MSVC.

- `MICROFMT_API`, `MICROFMT_API_CLASS` and `MICROFMT_FORMATTER_INSTANCE` use `__declspec(dllexport)`/`dllimport` on every Windows toolchain (`_WIN32`), not only MSVC. MinGW ignores the visibility attribute, and its linker stops exporting everything automatically once a DLL has a single explicit `dllexport`.

### Added

- `itanium_demangler::format_type` and `demangle_type_to`: demangle a bare mangled type such as a `type_info` name (`N2ns7DerivedE` → `ns::Derived`), falling back to the raw name. Back-references (`S_`, `S0_`), which the demangler does not track, fail the parse here instead of printing placeholders.
- `log/rate_limit.hpp`: `MICROFMT_LOGGER_LOG_ONCE`, `MICROFMT_LOGGER_LOG_EVERY_N` and `MICROFMT_LOGGER_LOG_RATE_LIMITED` (and `MICROFMT_LOG_*` forms for the default logger) thin out a noisy call site; the rate-limited form logs how many messages it dropped. Their state (`log::once_flag`, `log::every_n_counter`, `log::rate_limiter`) is constant-initialized, lock-free and never blocks, without 64-bit atomics.
- `formatters/wide_string.hpp`: UTF-16/UTF-32 text (`char16_t`, `char32_t`, `wchar_t`) written as UTF-8, from reloco and `std` `u16`/`u32` string views and from `as_wide_string(...)`; malformed input becomes U+FFFD, `{:?}` escapes it. It needs no wide-character support from the C++ runtime; `std::wstring_view` is formatted only when `MICROFMT_HAS_STD_WSTRING_VIEW` (detected, overridable) is 1.
- `formatters/text_encoding.hpp`: `percent_encoded` (RFC 3986, path and form variants), `csv_field` (RFC 4180) and `shell_quoted` (POSIX shell, as `shlex.quote`). `base_views.hpp`: `base32` and `base32hex` (RFC 4648).
- `formatters/rfc3339.hpp`: `rfc3339(...)` timestamps from Unix seconds and nanoseconds, `timespec`, or (in `chrono.hpp`) `system_clock` time points, with 0-9 sub-second digits and a UTC offset, without `<chrono>` or the C library.
- `formatters/engineering.hpp`: `si(value, unit)` for floating-point values with SI prefixes from quecto to quetta (`3.30 µF`), rounding into the next prefix, and `eng(value)` for engineering notation (`4.70e3`).
- `formatters/checksum.hpp`: `crc32_of`, `crc32c_of`, `xxh64_of` and `checksum_of<Crc>` write a buffer's checksum as fixed-width hex (`{:X}`, `{:#}`), using reloco's `crc.hpp` and `xxhash.hpp`.
- `MICROFMT_ENABLE_ABI_CHECK` (off by default): under `MICROFMT_SHARED`, a module built with a different `MICROFMT_DISABLE_DEBUG_FLAG` than the microfmt shared library fails to link (or a plugin fails to load), naming the setting (`detail/abi_check.hpp`). It is opt-in because its exported marker symbols become part of the library's interface, which breaks mixing separately built packages.
- Shared-object tests (`tests/shared_objects/`): a core library, two plugins and a test program, all built with hidden visibility in C++17, check formatting, colors, the default logger and fault recovery across modules. `scripts/check-windows-dlls.sh` runs them as MinGW-w64 DLLs under Wine.
- `MICROFMT_FORMATTER_THUNK_INSTANCE(Type)`: instantiates only `format_type_thunk<Type>`, for types whose `formatter` is a full explicit specialization. `MICROFMT_FORMATTER_INSTANCE` on those had no effect (Clang's `-Winstantiation-after-specialization`); the codesize testbed now uses the new macro for them.

### Changed

- `auto_si` and `auto_bytes` (`units.hpp`) go up to exa (`E`/`Ei`): a `uint64_t` byte count of 2^60 or more printed as `1024.00 PiB` and up, and now prints as `1.00 EiB`.
- The coredump frame checksum (`coredump::detail::crc16_update`, CRC-16/CCITT-FALSE) now uses reloco's `crc.hpp`. The values are unchanged.
- Logging (`log/`) no longer needs C++20: `log_msg::loc` is now a `reloco::call_location_ref` (`file`/`line`, the same two-word layout in every language mode, and empty when `RELOCO_ENABLE_CALL_LOCATION` is 0) instead of `std::source_location`. The macros no longer use `__VA_OPT__`, and the concepts became traits. Code that read `msg.loc.file_name()`/`line()` reads `msg.loc.value().file`/`line` after checking `has_value()`; `function_name()` and `column()` are no longer recorded. In C++20, `log_loc` still accepts a `std::source_location`.
- `formatter<reloco::error>` now uses `reloco::error_name()`, so every enumerator (including the new POSIX `errno` counterparts) prints its name.

## v0.5.3

## v0.5.2

### Fixed

- DWARF CFI decoder (`dwarf_cfi_decoder`): parses the CIE and reads `.eh_frame` FDEs (pc-relative and other `DW_EH_PE_*` pointer encodings, `z` augmentation data). It also applies the CIE's `code_align`/`data_align` factors, the CIE initial instructions, `DW_CFA_restore`, and `restore_state` keeps the current location. Opcodes it cannot apply fail the FDE instead of desynchronising the stream.

## v0.5.1

### Added

- Compile-time log level `MICROFMT_ACTIVE_LEVEL` (and CMake option `JPLCZ_MICROFMT_ACTIVE_LEVEL`): `MICROFMT_LOG_*`/`MICROFMT_LOGGER_*` macros below it become no-ops, so their format strings are not compiled into the binary.

## v0.5.0

## v0.4.0

### Added

- Lexer engine with token formatters and a highlighter, plus lexer rules for C, C++, Lua, SQL, INI, TOML and config files.
- Parsing toolkit: number parser, token stream (with lexer modes and stream parsing), expression parsing with ternary and mixfix operators, operator tables, left recursion, packrat memoization, error recovery (lists and blocks), source spans, AST node and string pools, and a mini-language demo.
- More basic formatters, an extended logger, a sink guide, and Lua-style float support.
- Formatter cheatsheet published as a single page (Doxygen docs removed).

### Changed

- Reduced code size: equivalent argument types are collapsed, `const_char_like` is outlined, strings are compacted and `join_view` is shared.
- CI runs on `ubuntu-26.04`.

### Fixed

- Formatter bugs and reloco-tidy findings; several string pool fixes.
- GCC 15 pedantic/shadow errors and a platform-dependent `fix_type` test.
