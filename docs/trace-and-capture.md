<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar

SPDX-License-Identifier: BSD-2-Clause
-->

# Traces and packet captures

## Traces for Perfetto (`trace/chrome_trace.hpp`)

`chrome_trace` writes what happened when as a file for <https://ui.perfetto.dev> or `chrome://tracing`.

```cpp
microfmt::trace::chrome_trace trace(file_sink);
trace.name_track({1, 7}, "net rx");
{
  const auto span = trace.span({1, 7}, "parse", microfmt::log::field("bytes", n));
}                                                               // written when it ends
trace.counter(now, {1, 0}, "queue", microfmt::log::field("used", used));
trace.task_switch(now, cpu, prev->id, next->id, next->name);    // a track for each CPU
trace.finish();
```

A track is a process and a thread, or whatever pair of numbers suits you. The file can be read without `finish()`, as
after a crash.

## Traces for Trace Compass and babeltrace (`trace/ctf_trace.hpp`)

`ctf_stream` writes the Common Trace Format (CTF 1.8): binary, with 12 bytes for an event and those of its arguments,
and some 20 ns to write one. Use it where the JSON of `chrome_trace` is too large or too slow.

```cpp
namespace trace = microfmt::trace;
inline constexpr trace::ctf_event<std::uint32_t, microfmt::string_view> received(1, "net_rx", "bytes", "from");

trace::write_ctf_metadata(metadata_file, {}, received);     // the file `metadata` in the directory of the trace
static trace::ctf_stream stream(file, cpu);                 // another file there, one for each CPU
stream.event(now, received, n, "eth0");
stream.flush();
```

```console
$ babeltrace2 trace/
[23:13:20.000001005] (+?.?????????) net_rx: { cpu_id = 0 }, { bytes = 1514, from = "eth0" }
```

- A device may keep the metadata out of its image: a program on the host can write it from the same declarations.
- A stream has no lock, and one packet of memory (4 KiB unless told otherwise). A file that was cut off is good up to
  its last whole packet.
- With `ctf_options::kernel` and the events `ctf_sched_switch`, `ctf_sched_wakeup`, `ctf_irq_entry` and `ctf_irq_exit`,
  the trace says that it is one of a Linux kernel by LTTng. That is what the views of Trace Compass for CPUs, tasks and
  interrupts look for.

## Which functions are called (`trace/function_trace.hpp`)

GCC and Clang call a hook at the beginning and end of each function that is compiled with `-finstrument-functions`.
`function_recorder` keeps the last of these calls in memory, 16 bytes for each beginning and end.

```cpp
namespace trace = microfmt::trace;
static const trace::function_recorder<4096> recorder;             // one for each CPU, or thread

MICROFMT_NO_INSTRUMENT static const auto &recorder_here() noexcept {
  RELOCO_UNSAFE("there is one CPU") { return recorder; }
}
MICROFMT_FUNCTION_TRACE_HOOKS(recorder_here)                      // in one file, compiled without the option

recorder_here().start();
work();
recorder_here().stop();

static trace::function_calls<> calls;                             // memory for the analysis
trace::print_function_graph(console, recorder_here(), calls, names);
```

```text
     TIME us    DURATION us
       0.000                 fib(int) {
       0.440                   fib(int) {
       0.600          0.180      fib(int);
       1.000          0.160      fib(int);
       1.330          0.890    } fib(int)
       1.480          0.150    fib(int);
       1.780          1.780  } fib(int)
```

- `names` writes the name of an address to a sink, such as from a symbol table or `dladdr`. Without it there are
  addresses, for `addr2line` on the host.
- `write_function_trace` writes the same to a `chrome_trace`, for Perfetto, or to a `ctf_stream`.
- A hook takes some 25 ns with a cycle counter (`function_recorder<4096, my_counter>`, and its `frequency` in the
  options), and some 70 ns with `reloco::instant`. `shortest` in the options leaves out calls that took less, which
  makes the memory last longer.
- Clang does not call the hook when an exception leaves a function. Such a call ends with the next one around it.

## Packet captures (`capture/pcapng.hpp`)

`pcapng_writer` writes a file for Wireshark to any sink.

```cpp
microfmt::capture::pcapng_writer file(sink);
const auto eth0 = file.add_interface("eth0", microfmt::capture::link_type::ethernet);
file.packet(eth0, time, frame);
```

## Packets in a line (`capture/packet_summary.hpp`)

```cpp
microfmt::println(out, "{}", microfmt::capture::ethernet_summary(frame));
microfmt::println(out, "{}", microfmt::capture::usb_setup_summary(setup));
```

`ip_summary` is for packets without an Ethernet header. The bytes are not trusted: only what is there is read, and a
packet that is missing something ends in `[cut short]`.
