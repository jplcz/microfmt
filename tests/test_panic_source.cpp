// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include "source_locator_data.hpp"

#include <gtest/gtest.h>

#include <microfmt/inspector/panic_report.hpp>
#include <microfmt/inspector/source_locator.hpp>
#include <microfmt/sinks/container_sink.hpp>

#include <string>
#include <vector>

namespace {

namespace panic = microfmt::panic;

template <std::size_t N> reloco::span<const std::byte> bytes(const reloco::array<std::uint8_t, N> &a) {
  return a.as_span().as_bytes();
}
std::string lines(const microfmt::source_locator &l, std::uint64_t address, std::size_t room = 8) {
  std::string s;
  microfmt::container_sink<std::string> out(s);
  reloco::array<microfmt::source_frame, 8> work{};
  for (const microfmt::source_frame &f : l.frames(address, work.as_span().first(room))) {
    microfmt::format_to(out.as_sink(), "{}\n", f);
  }
  return s;
}
template <typename... T> std::string print(const T &...parts) {
  std::string s;
  microfmt::container_sink<std::string> out(s);
  (parts.print(out.as_sink()), ...);
  return s;
}

// Frames that are written down, in place of a stack.
struct scripted_tag {};
struct script {
  reloco::array<std::uintptr_t, 4> pcs{};
};
struct scripted_symbols_tag {};

} // namespace

template <> struct microfmt::frame_unwinder_traits<scripted_tag> {
  using context_type = script;
  static bool step(const context_type &c, microfmt::register_context_ref, std::uintptr_t pc, std::uintptr_t &next_fp,
                   std::uintptr_t &next_pc) noexcept {
    for (std::size_t i = 0; i + 1 < c.pcs.size(); ++i) {
      if (c.pcs[i] == pc && c.pcs[i + 1] != 0) {
        next_pc = c.pcs[i + 1];
        next_fp = 0x1000 * (i + 2);
        return true;
      }
    }
    return false;
  }
};
template <> struct microfmt::symbol_resolver_traits<scripted_symbols_tag> {
  using context_type = void;
  static bool resolve(std::uintptr_t address, microfmt::span<char>, microfmt::raw_resolved_symbol &out) noexcept {
    if (address < 0x200000) {
      return false;
    }
    out.symbol_name = "work";
    out.symbol_base = 0x20000000 + 0x201120;
    return true;
  }
};

TEST(SourceLocatorTest, InlinedFunctionsInBothVersionsAndByteOrders) {
  const auto x86 = microfmt::source_locator::open(bytes(x86_64_dwarf5_elf));
  ASSERT_TRUE(x86);
  EXPECT_EQ(lines(*x86, 0x20115d),
            "twice (inlined) at small.c:2:21\nmore (inlined) at small.c:7:10\nwork at small.c:11:10\n");
  EXPECT_EQ(lines(*x86, 0x20115e), lines(*x86, 0x20115d)); // in the middle of an instruction
  EXPECT_EQ(lines(*x86, 0x201120), "work at small.c:10\n");
  EXPECT_EQ(lines(*x86, 0x201128), "more (inlined) at small.c\nwork at small.c:11:10\n"); // line 0: from no line
  EXPECT_EQ(lines(*x86, 0x10), "");
  EXPECT_EQ(lines(*x86, 0x20115d, 2), "twice (inlined) at small.c:2:21\nmore (inlined) at small.c:7:10\n");
  EXPECT_EQ(lines(*x86, 0x20115d, 0), "");

  const auto mips = microfmt::source_locator::open(bytes(mips_dwarf4_elf));
  ASSERT_TRUE(mips);
  EXPECT_EQ(lines(*mips, 0x2016c),
            "twice (inlined) at small.c:2:19\nmore (inlined) at small.c:7:10\nwork at small.c:11:10\n");
  EXPECT_EQ(lines(*mips, 0x201a0), "work at small.c:11:18\n");

  reloco::array<microfmt::source_frame, 4> work{};
  const auto frames = x86->frames(0x201120, work.as_span());
  ASSERT_EQ(frames.size(), 1U);
  const auto with_directory = microfmt::format<64>("{:d}", frames[0]);
  EXPECT_EQ(with_directory.view(), "work at /src/small.c:10");
}

TEST(SourceLocatorTest, NotDebugInformation) {
  EXPECT_FALSE(microfmt::source_locator::open({}));
  EXPECT_FALSE(microfmt::source_locator::open(bytes(x86_64_dwarf5_elf).first(100)));
  const microfmt::source_locator nothing{microfmt::source_locator::sections()};
  EXPECT_EQ(lines(nothing, 0x1000), "");
}

TEST(SourceLocatorTest, DamagedFilesDoNoHarm) {
  const auto try_all = [](std::vector<std::uint8_t> file, std::uint64_t address) {
    for (std::size_t i = 0; i < file.size(); ++i) {
      const std::uint8_t good = file.at(i);
      for (const unsigned bad : {0x00U, 0x7FU, 0xFFU, good ^ 1U, good + 1U}) {
        file.at(i) = static_cast<std::uint8_t>(bad);
        if (const auto l =
                microfmt::source_locator::open(reloco::span<const std::uint8_t>(file.data(), file.size()).as_bytes())) {
          (void)lines(*l, address);
        }
      }
      file.at(i) = good;
    }
  };
  const auto copy = [](const auto &a) { return std::vector<std::uint8_t>(a.begin(), a.end()); };
  try_all(copy(x86_64_dwarf5_elf), 0x20115d);
  try_all(copy(mips_dwarf4_elf), 0x2016c);
}

TEST(PanicReportTest, BacktraceWithLines) {
  const auto debug = microfmt::source_locator::open(bytes(x86_64_dwarf5_elf));
  ASSERT_TRUE(debug);
  constexpr std::uintptr_t bias = 0x20000000;
  // The second is a return address: the call is before it, in `twice`, and not at 0x201170.
  const microfmt::frame_unwinder<scripted_tag> unwinder{script{{bias + 0x201120, bias + 0x201170, 0x40, 0}}};
  const microfmt::frame_pointer_iterator frames(unwinder.ref(), microfmt::register_context_ref(), 0x1000,
                                                bias + 0x201120);
  const auto resolver = microfmt::symbol_resolver_ref::make<scripted_symbols_tag>();
  const microfmt::symbol_resolution_cell symbols{microfmt::symbol_resolution_context()};
  reloco::array<microfmt::source_frame, 4> work{};
  const auto trace = panic::backtrace(frames, resolver, symbols);
  const std::string text = print(trace.with_lines(*debug, bias, work.as_span()));
  EXPECT_NE(text.find("  #0 pc="), std::string::npos) << text;
  EXPECT_NE(text.find("        work at small.c:10\n  #1 pc="), std::string::npos) << text;
  EXPECT_NE(text.find("        twice (inlined) at small.c:2:19\n        more (inlined) at small.c:7:10\n"
                      "        work at small.c:11:10\n  #2 pc="),
            std::string::npos)
      << text;
  EXPECT_EQ(print(trace).find("small.c"), std::string::npos);
  EXPECT_EQ(print(panic::backtrace({}, resolver, symbols)), "  none\n");
}

TEST(PanicReportTest, LastLinesOfTheLog) {
  microfmt::ring_buffer_sink<32> ring;
  EXPECT_EQ(print(panic::last_lines(ring, 3)), "");
  ring.write("one\ntwo\nthree\n");
  EXPECT_EQ(print(panic::last_lines(ring, 2)), "two\nthree\n");
  EXPECT_EQ(print(panic::last_lines(ring, 9)), "one\ntwo\nthree\n");
  EXPECT_EQ(print(panic::last_lines(ring, 0)), "");
  ring.write("four\nfive\nsix\nseven\neight"); // around the end
  for (std::size_t n = 1; n < 6; ++n) {
    const std::string all = "three\nfour\nfive\nsix\nseven\neight\n";
    std::size_t at = all.size() - 1;
    for (std::size_t i = 0; i < n; ++i) {
      at = all.rfind('\n', at - 1);
    }
    EXPECT_EQ(print(panic::last_lines(ring, n)), all.substr(at + 1)) << n;
  }
}

TEST(PanicReportTest, ReportGoesOnAfterAFault) {
  static const panic::progress state;
  std::string s;
  microfmt::container_sink<std::string> out(s);
  reloco::array<std::byte, 64> area{};
  area.as_span().fill(std::byte{0xA5});
  area[63] = std::byte{1};
  reloco::array<microfmt::thread_wait_hook, 2> threads{};

  const reloco::cell<int> calls{0};
  RELOCO_UNSAFE("the space is only read, from the live array") {
    const microfmt::address_space_ref space(microfmt::local_space_tag{});
    const auto stack = panic::stack(space, {reinterpret_cast<std::uintptr_t>(area.data()), area.size()});
    const auto again = panic::section("last", [](const microfmt::sink &to) noexcept { to.write("  fine\n"); });
    // The broken part faults: the fault handler reports too, from inside of it.
    const auto broken = panic::section("broken", [&](const microfmt::sink &to) noexcept {
      calls.set(calls.get() + 1);
      to.write("  half a li");
      EXPECT_FALSE(panic::print_report(to, state, {"on another CPU", {}, 1}));
      const auto same = panic::section("broken", [](const microfmt::sink &) noexcept { FAIL(); });
      EXPECT_TRUE(panic::print_report(to, state, {"fault"}, stack, same, panic::waits(threads), again));
    });
    EXPECT_FALSE(state.begun());
    EXPECT_TRUE(panic::print_report(
        out.as_sink(), state,
        {"out of memory", reloco::call_location_ref(reloco::call_location{"mm.c", 7}), 0, "init", "v1"}, stack,
        broken));
  }
  EXPECT_EQ(calls.get(), 1);
  EXPECT_TRUE(state.begun());
  EXPECT_EQ(s, "\n==== PANIC: out of memory ====\nat mm.c:7\ncpu 0, task init, build v1\n"
               "-- stack --\n  1/64 B (1%)\n"
               "-- broken --\n  half a li\n==== and again: fault ====\n\n-- broken: failed --\n"
               "-- waiting threads --\n  0 of 2 threads, 0 deadlocks\n"
               "-- last --\n  fine\n==== end of report ====\n==== end of report ====\n");
  state.reset();
  EXPECT_FALSE(state.begun());
}
