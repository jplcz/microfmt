<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar

SPDX-License-Identifier: BSD-2-Clause
-->

# Filtering, context, storage and export of logs

Everything here works with the loggers of [Using microfmt](usage.md#logging), allocates nothing while logging, and keeps
its buffers inside the sink, not on the stack.

| You want | Header |
|---|---|
| Levels per module, changed at run time | `log/filter.hpp` |
| Fields that every line of a request or connection carries | `log/scope.hpp` |
| Records sent to a socket or a TLS connection without blocking | `sinks/io_log_sink.hpp` |
| RFC 5424 syslog | `log/syslog5424.hpp` |
| OpenTelemetry | `sinks/otlp_http_sink.hpp` |
| A few bytes per record, text made on the host | `log/deferred.hpp` |
| Compressed log files | `sinks/packed_log_sink.hpp` |
| Log files that only somebody else can read | `log/log_sealing.hpp` |
| Records in flash memory that survive a reset | `sinks/flash_log_sink.hpp` |

## Levels per module

```cpp
microfmt::log::level_filter<> filter;
filter.set("warn,net=debug,net.arp=info,usb.*=off");      // as RUST_LOG; on an error nothing changes
microfmt::log::filtered_log_sink filtered(filter, console.as_sink());
microfmt::log::logger net("net.tcp", filtered.as_sink());
net.set_level(microfmt::log::level::trace);               // the filter decides
```

A module is a logger's name and everything below it: `net` covers `net.tcp` and `net::tcp`, not `network`. The rule with
the most characters counts.

## Scopes

```cpp
const log::scope conn(logger, "conn", log::field("id", 7), log::field("peer", peer));
const log::scope request(conn, "request", log::field("path", path));
request.warn("slow: {}", t);        // conn{id=7 peer=10.0.0.2}:request{path=/x}: slow: 1.2 s
```

A scope is an object that you pass on. There is no hidden state per thread, so scopes work in interrupts and coroutines.
JSON, CBOR, syslog and OTLP sinks write the fields as data.

## To the network

`io_log_sink` sends through a `reloco::io` reactor. What it sends is up to the encoder (`log/encoders.hpp`):
`line_encoder`, `json_encoder`, `cbor_encoder` or `syslog5424_encoder`.

```cpp
log::io_log_sink out(r, tls_connection, log::syslog5424_encoder{identity, log::syslog_framing::octet_counted});
log::logger logger("app", out.as_sink());
```

A thread that logs only copies the record into a buffer. When the buffer is full, records are dropped, and a warning
says how many. `otlp_http_sink` does the same for an OpenTelemetry collector (OTLP/HTTP with JSON) and repeats requests
that failed for the moment. Run the reactor until `pending()` is false before the program ends.

## Deferred logging

For slow links and small devices. The device sends a number for the message and the raw arguments; the host makes the
text, from the device's ELF file.

```cpp
static const log::deferred_logger dlog(uart);             // uart has write(string_view)
MICROFMT_DEFER_INFO(dlog, "rx {} bytes from {:#x}", size, address);
```

```console
$ microfmt-decode firmware.elf < /dev/ttyUSB0
[1.204518] [info] net.cpp:87: rx 1514 bytes from 0x40028000
```

- **Build the tool** with `JPLCZ_MICROFMT_BUILD_TOOLS`, or use `log/deferred_decoder.hpp` in a program of your own.
- **Remove the strings from the image** with `objcopy -O binary -R '.microfmt.*' firmware.elf firmware.bin`: no code
  reads them. Build with optimization, or copies may remain in the constants.
- **With `--gc-sections`** and a compiler that lacks the attribute `retain`, keep them in the linker script:
  `.microfmt 0 (INFO) : { KEEP(*(.microfmt.*)) }`.
- **Arguments:** numbers, characters, pointers and strings are formatted by the host. Values of other types are
  formatted by the device and sent as text.
- **Limits:** 254 bytes for a record and 16 arguments. Long strings are cut. Named arguments are not supported.
- **Lost data:** frames have a checksum and a sequence number, so the host shows how many records are missing.

## Compressed log files

```cpp
static microfmt::rotating_file_sink<> file("app.log.gz", 1 << 20, 5);
static log::packed_log_sink out(file);                    // too large for a stack
log::logger logger("app", out.as_sink());
```

`zcat`, `zless` and `zgrep` read the files. With `log::lz4_packing` it is `lz4cat`, and faster.

- Records are packed in batches of 32 KiB. A batch is written when it is full, with each record of the level `err` or
  above, and on `out.flush()`. Call that every few seconds: what is in memory is lost if the machine stops.
- Every batch can be read without the others. A file that was cut off, or continued after a restart, is no problem.
- `gzip_packing<12>` and a `Batch` of 4096 bytes need some 32 KiB of memory in all, the defaults 230 KiB.
- Whoever fills a batch compresses it. If that is too slow, put an `async_queue_sink` in front.

## Encrypted log files

The machine that logs has a public key only. It cannot read its own old logs, and neither can who takes it.

```console
$ microfmt-logopen --new-key > logs.key                   # keep this file elsewhere
public key: ee8eacd2553ff641a7e3991c435aac2c9466d413c102795b2e95aa3b17e19807
```

```cpp
static log::log_sealer<> sealer(public_key, random);      // 32 new random bytes at every start: they are secret
static log::packed_log_sink out(file, sealer);            // compresses, then encrypts
```

```console
$ microfmt-logopen logs.key app.log.2 app.log.1 app.log
```

- Changed, missing and repeated batches are noticed, and the rest is still printed. That the end of a log is missing
  cannot be noticed, nor that somebody else with the public key wrote a log of their own.
- The format is HPKE (RFC 9180) and is described in `log/log_sealing.hpp`. `log_opener` reads it in a program of yours.
- **Choose a crypto library** with one of reloco's `RELOCO_CRYPTO_*` macros, and build the tool with
  `JPLCZ_MICROFMT_TOOLS_USE_OPENSSL`. Without that, reloco's own code does the work, which is **not meant for security**.
  The library also makes `log_sealer<reloco::aes_256_gcm>` possible.

## In flash memory

```cpp
static auto flash = reloco::flash_log<my_flash>::open(my_flash(...));     // see reloco's flash_log.hpp
static log::flash_log_sink keep(*flash, {}, log::level::warn);
log::logger logger("app", console.as_sink(), keep.as_sink());
```

A record is in the memory when the call returns. When the memory is full, the newest take the place of the oldest.
After a restart, `keep.print(position, uart, buffer)` prints what is there, and later what has been added.

To have more records in the memory, compress them: a `packed_log_sink` whose target is a `log::flash_log_writer`.
