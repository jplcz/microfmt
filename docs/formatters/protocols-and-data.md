<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Protocols and structured output

The bus protocol views provide readable diagnostic output by default and
compact trace output on request. JSON and CBOR writers stream structured data
directly to a sink.

## Shared bus-format flags

CAN, I2C, and SPI views use the same leading flags:

| Flag | Effect |
|---|---|
| `c`, `C` | Compact trace representation |
| `x` | Lowercase hexadecimal digits |
| none | Verbose representation with uppercase hexadecimal |

All payload spans are borrowed and must remain valid during formatting.

## `can.hpp`

Use `can_frame(id, payload)` for an 11-bit CAN frame,
`can_extended(id, payload)` for a 29-bit frame, and `can_fd(...)` for CAN-FD.
`can_flags` and `can_frame_view` also represent remote frames and protocol
state explicitly.

```cpp
const uint8_t payload[]{0xde, 0xad, 0xbe, 0xef};
microfmt::format_to(out, "{:c}", microfmt::can_frame(0x123, payload));
```

See `examples/can_demo.cpp`.

## `i2c.hpp`

`i2c_write(address, payload)` and `i2c_read(address, payload)` construct
seven-bit transactions. `i2c_10bit(...)` represents a ten-bit transaction.
`i2c_status` reports success, address/data NACK, arbitration loss, or timeout.

```cpp
const uint8_t request[]{0x75};
microfmt::format_to(out, "{:c}", microfmt::i2c_write(0x68, request));
```

See `examples/i2c_demo.cpp`.

## `spi.hpp`

`spi_duplex(tx, rx, chip_select, mode)`, `spi_write(...)`, and
`spi_read(...)` construct SPI transfer views. Verbose output identifies MOSI,
MISO, chip select, mode, and transfer status.

```cpp
const uint8_t command[]{0x9f, 0x00, 0x00};
microfmt::format_to(out, "{:c}", microfmt::spi_write(command, 0));
```

See `examples/spi_demo.cpp`.

## `json.hpp`

`json::object_writer` and `json::array_writer` stream JSON directly to a sink.
Their RAII lifetime writes opening and closing delimiters, while `kv(...)` and
`val(...)` handle strings, booleans, null, and integral values.

`json::json_obj(lambda)` creates a formattable view:

```cpp
auto object = microfmt::json::json_obj([](auto &writer) {
  writer.kv("name", "microfmt").kv("ready", true).kv("count", 3);
});
microfmt::format_to(out, "{}", object);
```

Strings are escaped as JSON strings. The view formatter has no custom
specifier. See `examples/json_demo.cpp`.

## `cbor.hpp`

`cbor::map_writer` and `cbor::array_writer` emit indefinite-length CBOR
containers directly to a sink. Construction writes the opening marker and
destruction or `end()` writes the break marker.

`cbor::cbor_map(lambda)` integrates map generation into a format call:

```cpp
auto map = microfmt::cbor::cbor_map([](auto &writer) {
  writer.kv("ready", true).kv("count", 3);
});
microfmt::format_to(out, "{}", map);
```

The view formatter has no custom specifier. See `examples/cbor_demo.cpp`.

## `reloco_json.hpp`

Bridges to reloco's JSON and CBOR support (`reloco/json.hpp`), for values
reloco can serialize: structs described with `RELOCO_JSON_FIELDS`, reloco
strings and containers, `optional`, `fixed_point`, and `reloco::json`
documents. Unlike `json.hpp` and `cbor.hpp` above, you describe a type once
and print it whole:

```cpp
#include <microfmt/formatters/reloco_json.hpp>

struct net_cfg { reloco::inline_string<16> name; std::uint16_t mtu; };
RELOCO_JSON_FIELDS(net_cfg, name, mtu)

microfmt::format_to(out, "cfg={}", microfmt::json_of(cfg));    // cfg={"name":"eth0","mtu":1500}
microfmt::format_to(out, "{:2}", microfmt::json_of(cfg));      // indented by two spaces
microfmt::format_to(out, "{:x}", microfmt::cbor_of(cfg));      // a2646e616d65...
microfmt::format_to(out, "{}", microfmt::cbor_of(cfg));        // raw CBOR bytes
microfmt::format_to(out, "{} at {}", doc["addrs"], where);     // a json value, a data_path
```

| Argument | Specifiers | Output |
|---|---|---|
| `json_of(v[, work])` | none, or `N` (indent by N spaces) | JSON text |
| `cbor_of(v[, work])` | none (raw bytes) or `x` (lowercase hex) | CBOR |
| `reloco::json`, `reloco::json_cref` | none, or `N` | JSON text; a missing `json_cref` is `null` |
| `reloco::data_path` | none | the JSON Pointer, `...` first when truncated |

Output streams straight into the sink without allocating. The exception is a
type that has only `to_json`/`from_json` hooks, which goes through a
temporary `json` from `work` (`reloco::default_allocator()` unless given). A
sink cannot fail, so a value that fails part way leaves partial output; use
`reloco::write_json` or `reloco::write_cbor` where the error matters.

`sink_data_target` and `hex_data_target` are the bridges these use. They
turn a microfmt `sink` into a `reloco::data_sink`, so a `reloco::json_writer`
or `reloco::cbor_writer` can write to any microfmt sink:

```cpp
microfmt::sink_data_target target(uart.as_sink());
reloco::json_writer w(target);
w.begin_object().key("up").value(true).end_object();
```

## Network, HTTP and measurements of reloco

| Header | Types | Example |
|---|---|---|
| `reloco_net.hpp` | IP and socket addresses, `io_events`, `url_view`, `civil_time` | `[fe80::1%2]:80` |
| `reloco_http.hpp` | HTTP versions, headers, request and response heads | `GET /x HTTP/1.1 {host: a}` |
| `reloco_coap.hpp` | CoAP messages, codes and types | `CON GET /sensors/1 id=7 token=1001`; `{:p}` shows the payload |
| `reloco_modbus.hpp` | Modbus requests (`modbus_request(bytes)`) and answers (`modbus_answer(bytes)`), functions and exceptions | `read_holding_registers 100 count=2`; `{:x}` for hexadecimal |
| `reloco_mqtt.hpp` | MQTT events and connection options | `message home/door qos=1 4 bytes`; `{:p}` shows the data |
| `reloco_histogram.hpp` | `reloco::histogram` | `n=3 min=1 p50=2 ... max=9`; `{:d}` for times, `{:b}` for bars |

Secrets are hidden unless you ask for them: passwords in URLs, and headers such as `Authorization` and `Cookie`. The head
of each file lists the specs. A password of MQTT is never shown. What came over the network cannot forge lines of a log:
control characters print as `.`. Errors of TLS and I/O print like other `reloco::error`s (`reloco.hpp`).
