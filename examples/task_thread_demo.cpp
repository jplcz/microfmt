// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/inspector/task.hpp>
#include <microfmt/sinks/stdio.hpp>

namespace {

struct thread_sequence {
  microfmt::span<const microfmt::thread_info> remaining;
};

bool next_thread(thread_sequence &sequence, microfmt::thread_info &out) noexcept {
  if (sequence.remaining.empty()) {
    return false;
  }
  out = sequence.remaining[0];
  sequence.remaining = sequence.remaining.subspan(1);
  return true;
}

} // namespace

int main() {
  const microfmt::array<microfmt::thread_info, 2> threads{{
      {.thread_id = 101,
       .name = "telemetry-main",
       .priority = 8,
       .state = microfmt::thread_state::running,
       .cpu_ticks = 18420,
       .stack_size = 4096,
       .stack_usage = 1760},
      {.thread_id = 102,
       .name = "network-rx",
       .priority = 10,
       .state = microfmt::thread_state::waiting,
       .cpu_ticks = 7350,
       .stack_size = 3072,
       .stack_usage = 1280},
  }};
  thread_sequence sequence{threads.as_span()};
  const microfmt::task_info task{
      .team_id = 42,
      .name = "telemetry",
      .state = microfmt::task_state::running,
      .priority = 8,
      .cpu_ticks = 25770,
      .memory_usage = 65536,
      .threads = microfmt::thread_source::of<&next_thread>(sequence),
  };

  auto output = microfmt::stdout_sink();
  microfmt::md::writer document(output);
  microfmt::array<char, 64> value_scratch{};

  document.h1("Task and Thread Report").newline();

  microfmt::task_info::metadata_state task_metadata;
  microfmt::md::write_metadata_table(document, task.make_metadata_view(task_metadata), value_scratch.as_span(), "Task Metadata");

  microfmt::thread_info thread;
  while (task.get_next_thread(thread)) {
    document.newline();
    microfmt::thread_info::metadata_state thread_metadata;
    microfmt::md::write_metadata_table(document, thread.make_metadata_view(thread_metadata), value_scratch.as_span(),
                                       "Thread Metadata");
  }

  return 0;
}
