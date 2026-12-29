// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// This whole file is compiled with -finstrument-functions if the compiler has it (MICROFMT_TEST_INSTRUMENTED), so the
// hooks are also called for what the hooks and the recorder call themselves.

#include <gtest/gtest.h>

#include <microfmt/trace/function_trace.hpp>

#include <reloco/array.hpp>
#include <reloco/cell.hpp>
#include <reloco/duration.hpp>
#include <reloco/instant.hpp>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace trace = microfmt::trace;
using microfmt::string_view;

/** @brief A clock that the test moves. */
struct hand {
  const reloco::cell<std::uint64_t> &time;
  MICROFMT_NO_INSTRUMENT std::uint64_t operator()() const noexcept { return time.get(); }
};
using recorder = trace::function_recorder<16, hand>;
using small_recorder = trace::function_recorder<8, hand>;

struct names {
  void operator()(const microfmt::sink &out, std::uintptr_t function) const noexcept {
    constexpr reloco::array<string_view, 4> known{{"main", "parse", "send", "wait"}};
    out.write(function < 4 ? known[function] : string_view("?"));
  }
};

template <std::size_t N> std::string graph(const trace::function_recorder<N, hand> &from) {
  microfmt::buffer_sink<2048> out;
  std::vector<trace::function_calls<4>> work(1);
  trace::print_function_graph(out.as_sink(), from, work.at(0), names{});
  std::string text;
  for (const char c : out.view()) {
    text += c;
  }
  return text;
}

} // namespace

TEST(FunctionTrace, Graph) {
  const reloco::cell<std::uint64_t> time(5000);
  const recorder r({}, hand{time});
  r.enter(0); // not started
  r.start();
  EXPECT_TRUE(r.running());
  r.enter(0);
  time.set(5100);
  r.enter(1);
  time.set(6500);
  r.exit(1);
  r.enter(2);
  r.enter(3);
  time.set(2'006'500);
  r.exit(3);
  time.set(2'007'000);
  r.exit(2);
  r.exit(0);
  r.stop();
  r.enter(0);
  EXPECT_EQ(r.size(), 8U);
  EXPECT_EQ(graph(r), "     TIME us    DURATION us\n"
                      "       0.000                 main {\n"
                      "       0.100          1.400    parse;\n"
                      "       1.500                   send {\n"
                      "       1.500       2000.000      wait;\n"
                      "    2002.000       2000.500    } send\n"
                      "    2002.000       2002.000  } main\n");
  r.start();
  r.stop();
  EXPECT_EQ(r.size(), 0U);
  EXPECT_EQ(graph(r), "     TIME us    DURATION us\n");
}

TEST(FunctionTrace, WhatDoesNotMatch) {
  const reloco::cell<std::uint64_t> time(0);
  const recorder r({}, hand{time});
  r.start();
  r.exit(3); // entered before
  r.enter(0);
  r.enter(1);
  r.enter(2);
  time.set(1000);
  r.exit(0); // 1 and 2 were left by longjmp
  r.enter(1);
  time.set(3000);
  r.enter(2); // both still running
  r.stop();
  EXPECT_EQ(graph(r), "     TIME us    DURATION us\n"
                      "       0.000                 main {\n"
                      "       0.000                   parse {\n"
                      "       0.000          1.000      send;\n"
                      "       1.000          1.000    } parse\n"
                      "       1.000          1.000  } main\n"
                      "       1.000                 parse {\n"
                      "       3.000          0.000    send;\n"
                      "       3.000          2.000  } parse\n");
  // Deeper than the four levels of the analysis.
  r.start();
  for (std::uintptr_t i = 0; i < 6; ++i) {
    r.enter(i % 4);
  }
  for (std::uintptr_t i = 6; i-- != 0;) {
    r.exit(i % 4);
  }
  r.stop();
  struct {
    std::size_t entered{0};
    std::size_t left{0};
    void enter(reloco::instant, std::uintptr_t f, std::size_t depth) noexcept { entered += f == depth ? 1U : 100U; }
    void exit(reloco::instant, std::uintptr_t f, std::size_t depth, reloco::duration) noexcept {
      left += f == depth ? 1U : 100U;
    }
  } seen;
  std::vector<trace::function_calls<4>> work(1);
  work.at(0).walk(r, seen);
  EXPECT_EQ(seen.entered, 4U);
  EXPECT_EQ(seen.left, 4U);
}

TEST(FunctionTrace, Memory) {
  const reloco::cell<std::uint64_t> time(0);
  const small_recorder newest({}, hand{time});
  newest.start();
  for (std::uintptr_t i = 0; i < 10; ++i) {
    newest.enter(100 + i);
    newest.exit(100 + i);
  }
  newest.stop();
  EXPECT_EQ(newest.size(), 8U);
  EXPECT_EQ(newest.overwritten(), 12U);
  EXPECT_EQ(newest.at(0).function, 106U);
  EXPECT_FALSE(newest.at(0).is_exit());
  EXPECT_EQ(newest.at(7).function, 109U);
  EXPECT_TRUE(newest.at(7).is_exit());
  EXPECT_NE(graph(newest).find("(12 earlier records were overwritten)"), std::string::npos);

  trace::function_trace_options how;
  how.keep_first = true;
  const small_recorder oldest(how, hand{time});
  oldest.start();
  for (std::uintptr_t i = 0; i < 10; ++i) {
    oldest.enter(i);
  }
  EXPECT_FALSE(oldest.running());
  EXPECT_EQ(oldest.size(), 8U);
  EXPECT_EQ(oldest.at(0).function, 0U);
  EXPECT_EQ(oldest.at(7).function, 7U);
}

TEST(FunctionTrace, ShortCallsAndSlowClocks) {
  const reloco::cell<std::uint64_t> time(1000);
  trace::function_trace_options how;
  how.frequency = 32768;
  how.shortest = 10;
  const small_recorder r(how, hand{time});
  r.start();
  r.enter(0);
  for (int i = 0; i < 100; ++i) {
    r.enter(1); // nothing of this stays
    r.enter(2);
    time.set(time.get() + 4);
    r.exit(2);
    time.set(time.get() + 5);
    r.exit(1);
  }
  r.enter(3);
  time.set(time.get() + 10);
  r.exit(3);
  r.exit(0);
  r.stop();
  ASSERT_EQ(r.size(), 4U);
  EXPECT_EQ(r.overwritten(), 0U);
  EXPECT_EQ(r.at(1).function, 3U);
  EXPECT_EQ(r.time_of(r.at(3)).duration_since(r.time_of(r.at(1))).as_nanos() / 10, 30517U); // 10 / 32768 s
  EXPECT_EQ(r.time_of({std::uint64_t{32768} << 34U, 0}).duration_since(reloco::instant()).as_secs(), 1ULL << 33U);
}

TEST(FunctionTrace, Files) {
  const reloco::cell<std::uint64_t> time(1000);
  const small_recorder r({}, hand{time});
  r.start();
  r.enter(0);
  time.set(2500);
  r.enter(1);
  r.exit(1);
  r.stop(); // 0 is still running
  std::vector<microfmt::buffer_sink<4096>> json(1);
  std::vector<trace::function_calls<>> work(1);
  {
    trace::chrome_trace<> out(json.at(0).as_sink());
    trace::write_function_trace(out, {1, 7}, r, work.at(0), names{});
    out.finish();
  }
  std::string text;
  for (const char c : json.at(0).view()) {
    text += c;
  }
  EXPECT_EQ(text, "[\n{\"ph\":\"B\",\"ts\":1.000,\"pid\":1,\"tid\":7,\"name\":\"main\"},\n"
                  "{\"ph\":\"B\",\"ts\":2.500,\"pid\":1,\"tid\":7,\"name\":\"parse\"},\n"
                  "{\"ph\":\"E\",\"ts\":2.500,\"pid\":1,\"tid\":7},\n"
                  "{\"ph\":\"E\",\"ts\":2.500,\"pid\":1,\"tid\":7}\n]\n");

  struct target {
    std::size_t bytes{0};
    void write(string_view v) noexcept { bytes += v.size(); }
  } file;
  {
    trace::ctf_stream stream(file);
    trace::write_function_trace(stream, r);
  }
  EXPECT_EQ(file.bytes, 60U + 3 * (12U + 8U));
}

#if RELOCO_DETAIL_INSTANT_HAS_NOW && defined(MICROFMT_TEST_INSTRUMENTED)
namespace {

const trace::function_recorder<1024> hook_recorder;
MICROFMT_NO_INSTRUMENT const trace::function_recorder<1024> &recorder_here() noexcept {
  RELOCO_UNSAFE("only the thread of the tests starts it") { return hook_recorder; }
}

MICROFMT_NOINLINE int leaf(int v) noexcept { return v + 1; }
MICROFMT_NOINLINE int branch(int v) noexcept { return leaf(leaf(v)); }
MICROFMT_NOINLINE void throws() {
  if (leaf(1) == 2) {
    throw std::runtime_error("out");
  }
}
template <typename F> std::uintptr_t address(F *f) noexcept {
  RELOCO_UNSAFE("only the address counts") { return reinterpret_cast<std::uintptr_t>(f); }
}

} // namespace

MICROFMT_FUNCTION_TRACE_HOOKS(recorder_here)

TEST(FunctionTrace, Hooks) {
  recorder_here().start();
  const int v = branch(1);
  recorder_here().stop();
  EXPECT_EQ(v, 3);
  ASSERT_EQ(recorder_here().size(), 6U);
  const reloco::array<std::uintptr_t, 6> want{
      {address(&branch), address(&leaf), address(&leaf), address(&leaf), address(&leaf), address(&branch)}};
  for (std::size_t i = 0; i < 6; ++i) {
    EXPECT_EQ(recorder_here().at(i).function, want[i]) << i;
    EXPECT_EQ(recorder_here().at(i).is_exit(), i == 2 || i >= 4) << i;
    EXPECT_GE(recorder_here().at(i).when, recorder_here().at(0).when);
  }
}

TEST(FunctionTrace, HooksAndExceptions) {
  recorder_here().start();
  try {
    throws();
  } catch (const std::runtime_error &) {
    recorder_here().stop();
  }
  recorder_here().stop();
  const std::size_t n = recorder_here().size();
  ASSERT_GE(n, 3U);
  EXPECT_EQ(recorder_here().at(0).function, address(&throws));
  bool left = false;
  for (std::size_t i = 0; i < n; ++i) {
    left = left || (recorder_here().at(i).function == address(&throws) && recorder_here().at(i).is_exit());
  }
#if defined(__clang__)
  EXPECT_FALSE(left); // Clang has no hook for that
#else
  EXPECT_TRUE(left);
#endif
}
#endif
