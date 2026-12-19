# Changelog

## Unreleased

microfmt is being ported to reloco's Rust-style memory safety (checked by reloco-tidy): raw pointers stay in
`RELOCO_UNSAFE` code behind safe wrappers.

### Added

- `fuzz/`: libFuzzer harnesses for runtime format strings, printf, `scan`, number parsing (against
  `std::from_chars`) and the lexer and expression parser; `scripts/run-fuzzers.sh`, run in CI (`fuzz.yml`). See
  `docs/fuzzing.md`.
- `make_remote_string32`/`make_remote_ref32` take a span as scratch, besides a C array.
- `MICROFMT_DEFINE_REGISTER_TYPE`: the type's `fields` is a `reloco::array<bit_field, N>`, not a C array.
- `vec`/`mat<Rows, Cols>` take a `reloco::array`.
- `remote_page_table_layout_ref::bind<Describe, Decode>(levels, state)`: typed callbacks taking `const State &`.
  The untyped `(state, callbacks)` constructor is now unsafe.

### Changed

- Breaking: stdio printing takes `reloco::c_file` (re-exported as `microfmt::c_file`/`owned_c_file`) instead of
  `std::FILE *`: `print`, `println`, `file_sink` and `fprintf`. Use `c_file::out()`, `c_file::err()`,
  `owned_c_file::borrow()`, or the unsafe `c_file::from_raw(FILE *)`.
- Breaking: descriptors are `reloco::c_fd`/`owned_c_fd` (re-exported in `microfmt`) instead of `int`: `fd_sink`,
  `print`/`println`, `socket_sink`, `journald_native_sink`; `journald_native_open()` returns an `owned_c_fd`.
- Breaking: `posix_fd_sink`, `posix_fd_log_sink` and `rotating_file_sink` are aliases of `basic_fd_sink`,
  `basic_fd_log_sink` and `basic_rotating_file_sink` over system traits (reloco's `c_fd.hpp`), replacing the raw
  write function and `rotating_file_ops`; errors come back as `reloco::result`, not `errno`.
- Breaking: type-erased handles (address spaces, symbol resolvers, sinks) take `const` contexts.
- Breaking: `logger` (and the default logger) is Sync and holds `sync_log_sink`s: handles built from Sync
  backends whose `log_sink_traits` take `const context_type &`, or through the unsafe `sync_log_sink::unsynchronized`.
  The built-in console, descriptor, socket and OS sinks are Sync (drop counters are atomics); ring-buffer,
  `sink_log_adapter` and JSON/CBOR sinks still give a `log_sink`, for the new one-thread `local_logger`
  (`basic_local_logger<MaxSinks, Capacity>`).
- `scratch_allocator` is no longer a `RELOCO_POINTER` view: like bumpalo's `Bump`, its allocations borrow it
  shared and live together.
- Breaking: inspector metadata is a `generator_ref<property_entry>` (`metadata_map`), built with
  `property_entry::of`; tasks list threads through `thread_source`.
- Breaking: memory-pattern value scanners need `RELOCO_FROM_BYTES` types; dependent predicates are
  `reloco::function_ref`.
- Breaking: register contexts take byte spans: `read_register`/`write_register` receive the typed state and a
  `span<std::byte>` / `span<const std::byte>`; `read_raw`/`write_raw` take one span instead of pointer and size.
- Breaking: `join(first, last)` and `join_as<...>(first, last)` are unsafe (use `join(span.subspan(...))`);
  `join_view`/`join_as_view` take one `Source` parameter (`span<const T>` for contiguous ranges) instead of an
  iterator pair. `join` accepts a temporary span.
- Breaking: remote struct fields are read by copying out of the loaded bytes: field types must be
  `reloco::is_from_bytes_v` (`RELOCO_FROM_BYTES` for your own), `remote_field_traits<T>::format` takes the field's
  `span<const std::byte>`, and `remote_object_view::load_raw()` returns the object's bytes. Scratch needs no
  alignment.
- Breaking: wait-graph traits return `reloco::optional_ref` (`blocked_on`, `owner`), as do the report's `blocker`,
  `unowned_object` and `inverted_owner`; `wait_link(ptr)` (unsafe) turns a kernel's raw link into one. The ready-made
  hooks link through `unsafe_set_blocked_on`/`unsafe_set_owner` and read through `blocked_on()`/`owner()`.
- Breaking: `itm_sink(port_addr)` over a hardware address is unsafe (`RELOCO_UNSAFE`); the constructor taking access
  functions stays safe.
- Breaking: `measure_local_stack`, `quick_local_stack_check` and `paint_local_stack` are unsafe: they read and write
  the caller's addresses in place.
- Breaking: `basic_logger` and `extended_logger` lock with `reloco::mutex` by default and keep their sinks in a `reloco::guarded_mutex`, so a shared logger is safe; `null_mutex` loggers are single-threaded (not Sync).
- Breaking: `set_default_logger` is unsafe (the logger must outlive every use through the default); the default slot is atomic.
- `reg_grid_view` holds the source's bytes and an `optional_ref` descriptor, and reads each word from the bytes (no aliasing cast); `reg_grid_desc::names` is a `reloco::array`.
- Breaking: `remote_container_view` borrows its context as `const Context &` (was `value_ref(context)`); a `container_context` formats a copy of its state each time.
- Breaking: `hexdump_checked` takes a `hexdump_reader` (`function_ref<size_t(uintptr_t, span<uint8_t>)>`) instead of a C callback and `void *`; `memory_reader_fn_t` and `memory_scanner_context`'s `dump_view`/`reader_space` are gone.
- `json_lines_log_sink`/`cbor_log_sink` take their metadata as `optional_ref<const log_meta>`; `rtt_control_block::id` is a `reloco::array<char, 16>`.
- `ansi::style::colors_enabled` is a `std::atomic<bool>`, safe to set from any thread; `ansi::red("text")` and friends hold a `string_view`, not a reference to the array.
- Breaking: `map_view(first, last, ...)` is unsafe, as `join(first, last)` is; `map_view(span)` slices instead.
- Breaking: `value_ptr` and `value_ref` format as their address, as raw pointers do (reading the pointee is unsafe).
- `container_sink` holds its container by reference (no longer move-assignable); `ring_buffer_log_sink`,
  `ring_buffer_log_reader` and `log_record_tx` hold the ring by reference.
- `pmr::arena_sink` stores its text in a `std::pmr::vector`.
- `thread_info::metadata_state::thread` and `task_info::metadata_state::task` are `reloco::optional_ref`; reference
  results (`remote_ref::load()`, ...) are `expected<T &, E>`.
- `memory_buffer<N>` is built on `reloco::sso_vector<char, N>`: its iterators are reloco's checked iterators, and
  `detail::memory_buffer_base` is gone.
- GDB/LLDB printers follow the new `memory_buffer`, `buffer_sink`, `c_string_sink` and `c_string_span_sink` layouts.
- Breaking: symbol views (`remote_symbol_view`, `remote_fn_ptr`, `remote_diag_ref`, trap/frame/hybrid backtrace
  views) take a `symbol_resolution_cell` (`reloco::ref_cell<symbol_resolution_context>`); a view whose context is
  already borrowed prints the bare address. `arm_exidx_unwinder_context::elf_img_storage` is a
  `const reloco::ref_cell<elf_image_info> &`.
- Breaking: raw-pointer factories are unsafe: `raw_range`, `filter(ptr, count, pred)`, `escaped(ptr, len)` and
  `as_wide_string(ptr[, len])`. `filter(span, pred)` and an array `as_wide_string` overload are new.
- Breaking: `sbuf_sink` borrows `SBufT &`; `space_notifier` wraps a `reloco::function_ref<void()>`; wait channels'
  `unlock`/`wait_for` are unsafe (the caller holds the lock), as with `lock_api`.
- `reg_view::desc` is an `optional_ref`; `vec3_view::values` is a `reloco::array`.
- Breaking: parser combinators take the pool as an argument: `pooled(rule)` makes a `(token_stream &, Pool &)`
  rule, run with `parse_choice(ts, pool, ...)`, `attempt(ts, pool, rule)` or `parse_optional(ts, pool, rule)`
  (`pooled(pool, rule)` is gone). `node_pool::get` returns a reference and `try_get` an `optional_ref`.
- Breaking: extended sinks are Sync. `extended_log_sink_traits` entries take `const context_type &`, the context
  must be Sync (`extended_log_sink::unsynchronized` is the unsafe way around it), and `json_lines`/`cbor`
  `as_extended_sink()` is unsafe. Wait-channel members are `const`. The meta callback is a plain
  `log_meta (*)(const log_msg &)`, without the `void *` user pointer.
- `once_flag`, `every_n_counter` and `rate_limiter` are const-shared (all-atomic, `&self` methods); the
  `MICROFMT_LOGGER_LOG_ONCE`/`_EVERY_N`/`_RATE_LIMITED` macros keep a `static const` one per call site.
- Breaking: a logger is Sync. Its level is atomic and `set_level` is `const`; `get_level` is no longer `constexpr`.
  `default_logger()` returns, and `set_default_logger` takes, `const logger *`; declare a shared logger `const`.
- Breaking: `uart_sink`, `chunked_sink` and `itm_sink`'s custom-access constructor take `reloco::function_ref`
  callbacks (bind a device with `function_ref(reloco::nontype<&my_uart::ready>, uart)`) instead of a `void *`
  context and function pointers. `register_traits::find_by_gdb`/`find_by_dwarf`/`find_by_name` return
  `optional_ref<const register_mapping>`.
- `depth_guard::depth()` reborrows the counter for a nested guard. `make_binary`, `make_prefix` and `make_ternary`
  may take a trailing `const token_stream &` to locate errors instead of capturing the stream.

### Removed

- The `{fmt}` compatibility layer (`formatters/fmt.hpp`, namespace `fmt`).

### Fixed

- A float precision or pointer width too large for `int` (`{:.99999999999999999999f}`) overflowed while
  parsing the format; both saturate as the float width does. Found by `fuzz_format`.
- GDB packet metadata was out of order from `halt_reason` to `restart`: `client_request_encoder` wrote `!` for
  `halt_reason`, `?` for `continue_exec` and so on. The table is now generated from the packet list.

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
