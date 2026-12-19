<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>

SPDX-License-Identifier: BSD-2-Clause
-->

# Inspector: tasks and threads

`task_info` and `thread_info` are non-owning descriptors for scheduler and
crash-diagnostic data. They combine fixed telemetry fields with type-erased
handles for address spaces, register contexts, image enumeration, custom
metadata, and thread traversal.

## Task descriptors

`task_info` records the team ID, name, scheduling state, priority, CPU ticks,
and memory usage. Its optional handles provide:

| Member | Purpose |
|---|---|
| `space` | Reads memory belonging to the task |
| `elf_enumerator` | Enumerates executable images and unwind metadata |
| `extended_metadata` | A `metadata_map` that appends platform-specific properties |
| `threads` | A `thread_source` (`generator_ref<thread_info>`) that enumerates the task's threads |

Build the thread source with `thread_source::of<&next>(state)` over your own
iteration state and `bool next(State &, thread_info &) noexcept`. Call
`get_next_thread` until it returns `false`. The state is borrowed and must
outlive the traversal.

## Thread descriptors

`thread_info` records the thread ID, name, priority, execution state, CPU
ticks, stack capacity, and stack high-water usage. Its `regs` handle provides
type-erased access to the saved architecture register context.

Both descriptors are views. They do not own strings, callback contexts,
address spaces, register state, or enumerators. Keep every referenced object
alive while the descriptor is used.

## Unified metadata views

`make_metadata_view` combines each descriptor's core fields with its optional
extended metadata callback:

```cpp
microfmt::task_info::metadata_state state;
auto metadata = task.make_metadata_view(state);

microfmt::array<char, 64> scratch{};
microfmt::md::writer document(output);
microfmt::md::write_metadata_table(
    document, metadata, scratch.as_span(), "Task Metadata");
```

The caller owns the small `metadata_state`; it must outlive the returned
`metadata_map`. Iteration consumes the state. Call `make_metadata_view` again
to reset it before another traversal. Creating a metadata view from a
temporary task or thread descriptor is rejected.

Core task metadata is emitted before extended task metadata. Core thread
metadata includes both `stack_size_bytes` and `stack_usage_bytes`, followed by
extended thread metadata. The extended metadata is a `metadata_map`, built as
described in [Inspector: metadata maps](metadata.md).

## Stack usage

`<microfmt/inspector/stack_usage.hpp>` measures a stack through an
`address_space_ref`. It reports the high-water mark from the fill pattern most
RTOSes paint stacks with, and checks a guard zone, a canary and the current
depth:

```cpp
#include <microfmt/inspector/stack_usage.hpp>

microfmt::stack_region region{stack_base, stack_size};   // lowest address; grows down by default
microfmt::stack_check_options options;
options.pattern = microfmt::stack_fill_pattern::freertos(); // 0xa5; also zephyr(), threadx(), word32_le(...)
options.guard_bytes = 16;                                   // must still hold the pattern
options.sp = sp;                                            // optional
reloco::array<std::byte, 64> scratch{};
auto report = microfmt::measure_stack_usage(space, region, options, scratch.as_span());
microfmt::format_to(out, "{}", *report);                    // 1840/4096 B (44%), current 512 B
microfmt::set_thread_stack_usage(thread, *report);          // fills stack_size and stack_usage
```

The scan starts at the far end of the stack (the end it grows towards) and
stops at the first byte that lost the pattern. It reads one `scratch`-sized
chunk at a time, only through the unused part. `overflowed()` is true when
no unused byte is left, the guard zone or the canary (`stack_canary`) was
overwritten, or the stack pointer lies outside the stack; the formatter then
ends with `, OVERFLOW`. A used byte that happens to equal the pattern makes
the mark that many bytes lower.

`paint_stack` fills a stack with the pattern, for a stack the RTOS does not
paint. Given a running thread's stack pointer and a margin, it paints only
the part beyond `sp - margin`, so the thread can be measured from then on.
That part must not be in use while it is painted.

### Inside a kernel

A kernel checking its own threads' stacks uses the direct forms. They read
memory in place, need no `address_space_ref` or scratch, allocate and lock
nothing, use constant stack, and carry `RELOCO_NO_SANITIZE_ADDRESS`, so
reading unused (poisoned) stack does not trip KASAN or ASan. They are unsafe,
as reading through a raw pointer is: the block states why the region (and the
canary) is the thread's own readable memory:

```cpp
// Thread exit: full scan.
microfmt::stack_usage_report r;
RELOCO_UNSAFE("t's stack, allocated by the kernel, until t is freed below") {
  r = microfmt::measure_local_stack({t->stack_base, t->stack_size}, options);
}
if (r.overflowed()) { panic(); }
record_high_water(t, r.high_water);

// Exception or interrupt handler: guard zone, SP and canary only, no scan.
options.sp = frame->sp;              // or microfmt::approximate_stack_pointer() for the current stack
microfmt::stack_usage_report q;
RELOCO_UNSAFE("the current thread's own stack") {
  q = microfmt::quick_local_stack_check({cur->stack_base, cur->stack_size}, options);
}
if (q.overflowed()) { /* report after returning to a safe context */ }

// Thread creation:
RELOCO_UNSAFE("a new thread's stack, not yet running") {
  (void)microfmt::paint_local_stack({stack_base, stack_size}, microfmt::stack_fill_pattern::freertos());
}
```

`quick_local_stack_check` takes time proportional to `guard_bytes`. Its
report has `scanned == false`, so `high_water` and `unused` are not
meaningful; the formatter prints `256 B, not scanned` in place of the usage.
Neither function formats anything, so a handler can test `overflowed()` and
leave reporting to a safer context.

## Lockup watchdog

`<microfmt/inspector/lockup_watchdog.hpp>` detects CPUs that stopped making
progress. Each CPU owns a `cpu_watchdog_state` and stamps it with a 32-bit
tick count (jiffies or any wrapping counter):

```cpp
#include <microfmt/inspector/lockup_watchdog.hpp>

reloco::array<microfmt::cpu_watchdog_state, MAX_CPUS> watchdog;

void timer_isr(frame &f)        { watchdog[cpu()].on_tick(jiffies, f.pc); }   // interrupts are on
void context_switch(task *next) { watchdog[cpu()].on_switch(jiffies, reinterpret_cast<uintptr_t>(next)); }
void cpu_online()               { watchdog[cpu()].arm(jiffies); }
void cpu_offline()              { watchdog[cpu()].disarm(); }                 // also around tickless idle
void long_flash_erase()         { /* ... */ watchdog[cpu()].touch(jiffies); /* ... */ }

// From CPU 0's tick, every second or so:
microfmt::lockup_check_options options{5 * HZ, 2 * HZ};  // soft, hard thresholds in ticks
reloco::array<microfmt::lockup_report, MAX_CPUS> found{};
const size_t n = microfmt::check_lockups(watchdog.as_span(), jiffies, options, found.as_span());
for (size_t i = 0; i < n; ++i) {
  MICROFMT_LOG_ERROR("{}", found[i]);  // CPU 1: soft lockup for 5200 ticks, thread 0xc0de1000, pc 0x80012a4
}
```

- **Soft lockup:** ticks still arrive, but nothing was scheduled for
  `soft_threshold` ticks. A thread is hogging the CPU, for example spinning
  on a lock with preemption off.
- **Hard lockup:** no tick for `hard_threshold` ticks. Interrupts are off,
  or the CPU is wedged.

A hard lockup wins over a soft one. A threshold of 0 turns that check off.

The report names the thread last switched to and the PC sampled at the
CPU's last tick. Each lockup is reported once (`report_once`), until the CPU
makes progress again. Stamps are wrap-safe, and a stamp written after the
checker read `now` does not count as a lockup.

A CPU can also check itself with `check_cpu_lockup`, from an NMI or a
hardware watchdog's early-warning interrupt. That handler's own frame then
gives a full backtrace of the stuck code through the unwinders.

Everything is lock-free and allocation-free, and uses only 32-bit and
pointer-sized atomics, so it works on Cortex-M and 32-bit RISC-V. It is safe
in interrupt and NMI context. On SMP, give each state its own cache line.

## Wait chains, deadlocks and priority inversion

`<microfmt/inspector/wait_graph.hpp>` shows what each thread is blocked on
and who holds it. It reads the kernel's own structures through traits:
nothing is added to them and nothing is allocated.

```cpp
#include <microfmt/inspector/wait_graph.hpp>

template <> struct microfmt::wait_graph_traits<kernel::task> {
  using thread_type = kernel::task;
  using object_type = kernel::lock_object;

  // Required. They turn the kernel's raw links into borrows: wait_link is unsafe (Rust's ptr.as_ref()),
  // and the block states why the link is null or points at a live object.
  static reloco::optional_ref<const kernel::lock_object> blocked_on(const kernel::task &t) noexcept {
    RELOCO_UNSAFE("read with the scheduler locked: pended_on is null or a live object") {
      return microfmt::wait_link(t.pended_on);
    }
  }
  static reloco::optional_ref<const kernel::task> owner(const kernel::lock_object &o) noexcept {
    if (o.type != kernel::MUTEX) {
      return {};   // semaphores have no owner
    }
    RELOCO_UNSAFE("read with the scheduler locked: holder is null or a live task") {
      return microfmt::wait_link(o.holder);
    }
  }
  static int32_t effective_priority(const kernel::task &t) noexcept { return t.prio; }

  // Optional, for printing; each is detected, and addresses are printed without them.
  static int32_t base_priority(const kernel::task &t) noexcept { return t.base_prio; }
  static reloco::string_view thread_name(const kernel::task &t) noexcept { return t.name; }
  static microfmt::wait_object_kind object_kind(const kernel::lock_object &o) noexcept;
  static reloco::string_view object_name(const kernel::lock_object &o) noexcept;
  // also thread_id(task) and object_id(lock_object), as uintptr_t
};

microfmt::wait_graph_summary summary;
for (kernel::task &t : kernel::all_tasks()) {
  const auto r = microfmt::analyze_wait_chain(t, options);
  summary.add(r);
  if ((r.state == microfmt::wait_state::deadlocked && r.first_in_cycle) || r.priority_inversion) {
    MICROFMT_LOG_ERROR("{}", microfmt::wait_chain_view(t, options));
  }
}
// net (prio 5) -> mutex rx_lock -> log (prio 2) -> mutex uart -> net (prio 5): deadlock
// high (prio 9) -> mutex a -> mid (prio 5) -> mutex b -> low (prio 1): running, priority inversion
```

`wait_link` also takes a pointer made from an address, for links a kernel keeps
as integers: `wait_link(reinterpret_cast<const kernel::task *>(o.holder_addr))`.
Keeping a link as an address (`uintptr_t`) is how to store one without a
borrow, as Rust's `*const T` has no lifetime; only reading it back is unsafe.
The ready-made hooks store theirs that way.

To use other traits for the same type, pass them as the second template
argument: `analyze_wait_chain<kernel::task, my_traits>(t)` or
`wait_chain_view<kernel::task, my_traits>(t)`.

For a kernel that keeps no such data, embed the ready-made hooks, which come
with their traits. Keep them current under the scheduler lock. Linking is
unsafe: the linked object must stay alive until the link is cleared, which is
what lets the analysis read the links from safe code:

```cpp
struct task  { /* ... */ microfmt::thread_wait_hook wait{"net", 5}; };
struct mutex { /* ... */ microfmt::wait_object_hook hook{microfmt::wait_object_kind::mutex, "rx_lock"}; };
//   blocking on m:  RELOCO_UNSAFE("...") { current->wait.unsafe_set_blocked_on(m.hook); }  (clear_blocked_on() when woken)
//   acquiring m:    RELOCO_UNSAFE("...") { m.hook.unsafe_set_owner(current->wait); }        (clear_owner() on release)
//   inheritance:    t.wait.effective_priority = boosted;
auto r = microfmt::analyze_wait_chain(t.wait);
```

Each thread waits on at most one object, and each object has at most one
owner. So following "thread → object → owner" gives a chain that either
ends or runs into a cycle. `analyze_wait_chain` follows it with Brent's
cycle detection, in time proportional to the chain and constant memory, with
no recursion and no marks written to the threads. It reports one of:

- `running`: the thread is not blocked.
- `waiting`: the chain ends, either at the running thread holding everyone
  up (`blocker`) or at an object nobody owns, such as a semaphore, queue or
  event (`unowned_object`).
- `deadlocked`: the thread is in a cycle. `first_in_cycle` holds for exactly
  one thread of each cycle, so a scan over all threads reports each deadlock
  once.
- `behind_deadlock`: blocked on a chain that leads into a cycle.
- `chain_too_long`: the walk passed `max_steps`. The hooks may be corrupted.

Separately, `priority_inversion` is set when an owner down the chain runs at
a less urgent effective priority than the waiting thread, meaning priority
inheritance is missing or incomplete. Set `lower_value_is_more_urgent` for
kernels where lower numbers are more urgent, such as Zephyr and ThreadX.

Read the hooks while they cannot change: with the scheduler lock held, with
the system halted in a debugger, or in a panic handler with the other CPUs
stopped. The step bound keeps a torn graph from looping forever.

## JSON and CBOR export

`<microfmt/inspector/structured.hpp>` writes a task with all its threads, one
thread, or any `metadata_map` through a `reloco::json_writer` or
`reloco::cbor_writer`, for debugger scripts and CI to read:

```cpp
#include <microfmt/inspector/structured.hpp>

microfmt::sink_data_target target(uart.as_sink());
reloco::json_writer w(target);
reloco::array<char, 128> scratch{};
microfmt::write_task_data(w, task, scratch.as_span());
(void)w.finish();
// {"team_id":7,"name":"init","state":"RUNNING",...,"threads":[{"thread_id":1,...}]}
```

Each property's printer output becomes a typed value when it is a JSON scalar
(a number, a quoted string, `true`, `false` or `null`), and a string
otherwise, such as `RUNNING`. Extended metadata is exported the same way, so
existing printers need no change. `scratch` holds one printed value at a
time; a value that does not fit is written as its truncated text. In CBOR, a
number that is not a 64-bit integer stays a string. `write_task_data` runs
the task's thread generator to the end.

The `formatter<metadata_map>` output is meant for reading, not parsing: it
writes printed values as they are (`"state": RUNNING`). Use these functions
when the output must be valid JSON.

## Example

`examples/task_thread_demo.cpp` creates a task with two threads, enumerates
them through the callback wrapper, and writes task and thread metadata tables
directly to standard output.
