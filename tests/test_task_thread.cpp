// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/inspector/task.hpp>
#include <microfmt/inspector/thread.hpp>

#include <type_traits>
#include <utility>

namespace {

struct extra_metadata_state {
  int value;
  bool emitted;
};

bool next_extra_metadata(extra_metadata_state &state, microfmt::property_entry &out) noexcept {
  if (state.emitted) {
    return false;
  }
  state.emitted = true;
  out = microfmt::property_entry::of("core", state.value);
  return true;
}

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

template <typename T, typename = void> struct can_make_metadata_from_rvalue : std::false_type {};

template <typename T>
struct can_make_metadata_from_rvalue<T, std::void_t<decltype(std::declval<const T &&>().make_metadata_view(
                                            std::declval<typename T::metadata_state &>()))>> : std::true_type {};

static_assert(!can_make_metadata_from_rvalue<microfmt::task_info>::value);
static_assert(!can_make_metadata_from_rvalue<microfmt::thread_info>::value);

TEST(TaskState, FormatsEveryState) {
  {
    const auto result12 = microfmt::format<16>("{}", microfmt::task_state::ready);
    EXPECT_EQ(result12.view(), "READY");
  }
  {
    const auto result11 = microfmt::format<16>("{}", microfmt::task_state::running);
    EXPECT_EQ(result11.view(), "RUNNING");
  }
  {
    const auto result10 = microfmt::format<16>("{}", microfmt::task_state::suspended);
    EXPECT_EQ(result10.view(), "SUSPENDED");
  }
  {
    const auto result9 = microfmt::format<16>("{}", microfmt::task_state::waiting);
    EXPECT_EQ(result9.view(), "WAITING");
  }
  {
    const auto result8 = microfmt::format<16>("{}", microfmt::task_state::terminated);
    EXPECT_EQ(result8.view(), "TERMINATED");
  }
}

TEST(ThreadState, FormatsEveryState) {
  {
    const auto result7 = microfmt::format<16>("{}", microfmt::thread_state::ready);
    EXPECT_EQ(result7.view(), "READY");
  }
  {
    const auto result6 = microfmt::format<16>("{}", microfmt::thread_state::running);
    EXPECT_EQ(result6.view(), "RUNNING");
  }
  {
    const auto result5 = microfmt::format<16>("{}", microfmt::thread_state::suspended);
    EXPECT_EQ(result5.view(), "SUSPENDED");
  }
  {
    const auto result4 = microfmt::format<16>("{}", microfmt::thread_state::waiting);
    EXPECT_EQ(result4.view(), "WAITING");
  }
  {
    const auto result3 = microfmt::format<16>("{}", microfmt::thread_state::sleeping);
    EXPECT_EQ(result3.view(), "SLEEPING");
  }
  {
    const auto result2 = microfmt::format<16>("{}", microfmt::thread_state::terminated);
    EXPECT_EQ(result2.view(), "TERMINATED");
  }
}

TEST(ThreadInfo, ExposesCoreAndExtendedMetadata) {
  extra_metadata_state extra{3, false};
  microfmt::thread_info thread;
  thread.thread_id = 17;
  thread.name = "worker";
  thread.priority = 8;
  thread.state = microfmt::thread_state::running;
  thread.cpu_ticks = 120;
  thread.stack_size = 4096;
  thread.stack_usage = 1536;
  thread.extended_metadata = microfmt::metadata_map::of<&next_extra_metadata>(extra);
  microfmt::thread_info::metadata_state state;
  {
    const auto result1 = microfmt::format<256>("{}", thread.make_metadata_view(state));

    EXPECT_EQ(result1.view(), "{\"thread_id\": 17, \"name\": \"worker\", \"priority\": 8, "
                              "\"state\": RUNNING, \"cpu_ticks\": 120, \"stack_size_bytes\": "
                              "4096, \"stack_usage_bytes\": 1536, \"core\": 3}");
  }
}

TEST(TaskInfo, ExposesCoreAndExtendedMetadata) {
  extra_metadata_state extra{2, false};
  microfmt::task_info task;
  task.team_id = 41;
  task.name = "telemetry";
  task.state = microfmt::task_state::waiting;
  task.priority = 5;
  task.cpu_ticks = 900;
  task.memory_usage = 32768;
  task.extended_metadata = microfmt::metadata_map::of<&next_extra_metadata>(extra);
  microfmt::task_info::metadata_state state;
  {
    const auto result0 = microfmt::format<256>("{}", task.make_metadata_view(state));

    EXPECT_EQ(result0.view(), "{\"team_id\": 41, \"name\": \"telemetry\", \"state\": WAITING, "
                              "\"priority\": 5, \"cpu_ticks\": 900, \"memory_usage\": 32768, "
                              "\"core\": 2}");
  }
}

TEST(TaskInfo, IteratesThreadsAndHandlesMissingGenerator) {
  microfmt::array<microfmt::thread_info, 2> threads{};
  threads[0].thread_id = 1;
  threads[0].name = "main";
  threads[1].thread_id = 2;
  threads[1].name = "worker";
  thread_sequence sequence{threads.as_span()};
  microfmt::task_info task;
  task.threads = microfmt::thread_source::of<&next_thread>(sequence);
  microfmt::thread_info thread;

  ASSERT_TRUE(task.get_next_thread(thread));
  EXPECT_EQ(thread.thread_id, 1U);
  ASSERT_TRUE(task.get_next_thread(thread));
  EXPECT_EQ(thread.thread_id, 2U);
  EXPECT_FALSE(task.get_next_thread(thread));

  const microfmt::task_info empty;
  EXPECT_FALSE(empty.get_next_thread(thread));
}

TEST(TaskAndThreadInfo, MetadataViewCanBeReset) {
  microfmt::thread_info thread;
  thread.thread_id = 8;
  thread.name = "idle";
  microfmt::thread_info::metadata_state state;

  const auto first = microfmt::format<256>("{}", thread.make_metadata_view(state));
  const auto second = microfmt::format<256>("{}", thread.make_metadata_view(state));

  EXPECT_EQ(first.view(), second.view());
}

} // namespace
