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
