// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/inspector/lockup_watchdog.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/scope.hpp>
#include <string>
#include <thread>

namespace {

std::string text(const microfmt::lockup_report &r) {
  microfmt::buffer_sink<128> out;
  microfmt::format_to(out.as_sink(), "{}", r);
  return std::string(out.view().to_std());
}

constexpr microfmt::lockup_check_options thresholds{50, 20, true};

} // namespace

TEST(LockupWatchdogTest, SoftLockupWhenNothingIsScheduled) {
  microfmt::cpu_watchdog_state cpu;
  cpu.arm(1000);
  cpu.on_switch(1000, 0xC0DE1000U);
  for (uint32_t t = 1001; t <= 1049; ++t) {
    cpu.on_tick(t, 0x80012A4U);
  }
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 1, 1049, thresholds).kind, microfmt::lockup_kind::none);
  cpu.on_tick(1050, 0x80012A4U);
  const auto r = microfmt::check_cpu_lockup(cpu, 1, 1050, thresholds);
  EXPECT_EQ(r.kind, microfmt::lockup_kind::soft);
  EXPECT_EQ(r.stalled, 50U);
  EXPECT_EQ(r.thread, 0xC0DE1000U);
  EXPECT_EQ(r.pc, 0x80012A4U);
  EXPECT_EQ(text(r), "CPU 1: soft lockup for 50 ticks, thread 0xc0de1000, pc 0x80012a4");

  // Reported once, until the CPU schedules again.
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 1, 1060, thresholds).kind, microfmt::lockup_kind::none);
  cpu.on_switch(1061, 0x2000U);
  cpu.on_tick(1095);
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 1, 1100, thresholds).kind, microfmt::lockup_kind::none);
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 1, 1115, thresholds).kind, microfmt::lockup_kind::hard); // no tick for 20
}

TEST(LockupWatchdogTest, HardLockupWinsAndRepeatsWithoutReportOnce) {
  microfmt::cpu_watchdog_state cpu;
  cpu.arm(0);
  cpu.on_switch(0, 7);
  cpu.on_tick(5, 0x1234);
  // No tick for 20 and nothing scheduled for 60: hard, not soft.
  const auto r = microfmt::check_cpu_lockup(cpu, 0, 60, thresholds);
  EXPECT_EQ(r.kind, microfmt::lockup_kind::hard);
  EXPECT_EQ(r.stalled, 55U);
  EXPECT_EQ(text(r), "CPU 0: hard lockup for 55 ticks, thread 0x7, pc 0x1234");

  microfmt::lockup_check_options again = thresholds;
  again.report_once = false;
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 0, 61, again).kind, microfmt::lockup_kind::hard);
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 0, 62, again).kind, microfmt::lockup_kind::hard);

  // A tick clears the hard report; the soft one is still pending and now shows.
  cpu.on_tick(63);
  const auto soft = microfmt::check_cpu_lockup(cpu, 0, 63, thresholds);
  EXPECT_EQ(soft.kind, microfmt::lockup_kind::soft);
  EXPECT_EQ(text(soft), "CPU 0: soft lockup for 63 ticks, thread 0x7");
}

TEST(LockupWatchdogTest, TouchDisarmAndThresholdsOff) {
  microfmt::cpu_watchdog_state cpu;
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 0, 1000, thresholds).kind, microfmt::lockup_kind::none); // never armed
  cpu.arm(0);
  cpu.touch(100);
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 0, 110, thresholds).kind, microfmt::lockup_kind::none);
  cpu.disarm();
  EXPECT_FALSE(cpu.armed());
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 0, 10000, thresholds).kind, microfmt::lockup_kind::none);

  cpu.arm(0);
  const microfmt::lockup_check_options soft_only{50, 0, true};
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 0, 1000, soft_only).kind, microfmt::lockup_kind::soft);
  EXPECT_EQ(text(microfmt::lockup_report{3}), "CPU 3: ok");
}

TEST(LockupWatchdogTest, StampsWrapAndRacesAreNotLockups) {
  microfmt::cpu_watchdog_state cpu;
  cpu.arm(0xFFFFFFF0U);
  cpu.on_tick(0xFFFFFFFFU);
  EXPECT_EQ(microfmt::check_cpu_lockup(cpu, 0, 0x5U, thresholds).kind, microfmt::lockup_kind::none);
  const auto r = microfmt::check_cpu_lockup(cpu, 0, 0x14U, thresholds); // 21 ticks after the last one
  EXPECT_EQ(r.kind, microfmt::lockup_kind::hard);
  EXPECT_EQ(r.stalled, 21U);

  // The checker read `now`, then the CPU stamped a later tick: not a lockup.
  microfmt::cpu_watchdog_state racing;
  racing.arm(500);
  racing.on_tick(501);
  EXPECT_EQ(microfmt::check_cpu_lockup(racing, 0, 500, thresholds).kind, microfmt::lockup_kind::none);
}

TEST(LockupWatchdogTest, CheckingAllCpus) {
  reloco::array<microfmt::cpu_watchdog_state, 4> cpus;
  for (auto &c : cpus) {
    c.arm(0);
  }
  for (uint32_t t = 1; t <= 100; ++t) {
    for (std::size_t i = 0; i < cpus.size(); ++i) {
      if (i != 2 || t < 30) {
        cpus[i].on_tick(t); // CPU 2 stops taking interrupts at 30
      }
      if (i != 1 || t < 10) {
        cpus[i].on_switch(t, 100 + i); // CPU 1 stops scheduling at 10
      }
    }
  }
  reloco::array<microfmt::lockup_report, 4> found{};
  ASSERT_EQ(microfmt::check_lockups(cpus.as_span(), 100, thresholds, found.as_span()), 2U);
  EXPECT_EQ(text(found[0]), "CPU 1: soft lockup for 91 ticks, thread 0x65");
  EXPECT_EQ(text(found[1]), "CPU 2: hard lockup for 71 ticks, thread 0x66");
  EXPECT_EQ(microfmt::check_lockups(cpus.as_span(), 101, thresholds, found.as_span()), 0U); // reported once

  // A full output leaves the rest unreported for the next check.
  cpus[1].on_switch(101, 1);
  cpus[2].on_tick(101);
  ASSERT_EQ(microfmt::check_lockups(cpus.as_span(), 200, thresholds, found.as_span().first(1)), 1U);
  EXPECT_EQ(found[0].cpu, 0U);
  ASSERT_EQ(microfmt::check_lockups(cpus.as_span(), 200, thresholds, found.as_span()), 3U);
  EXPECT_EQ(found[0].cpu, 1U);
}

// Real concurrency: a "CPU" thread keeps ticking while it spins without scheduling; another thread checks.
TEST(LockupWatchdogTest, DetectsASpinningCpuFromAnotherThread) {
  microfmt::cpu_watchdog_state cpu;
  std::atomic<uint32_t> clock{0};
  std::atomic<bool> stop{false};
  std::atomic<bool> started{false};
  cpu.arm(0);
  microfmt::lockup_report r;
  auto threads = reloco::scope([&](reloco::thread_scope &s) noexcept {
    auto spinning = s.spawn([&cpu, &clock, &stop, &started]() noexcept {
      cpu.on_switch(clock.load(), 42);
      started.store(true);
      while (!stop.load()) {
        cpu.on_tick(clock.load(), 0xABC);
        std::this_thread::yield();
      }
    });
    ASSERT_TRUE(spinning.has_value());
    while (!started.load()) {
      std::this_thread::yield();
    }
    for (uint32_t t = 1; t < 100000 && r.kind == microfmt::lockup_kind::none; ++t) {
      clock.store(t);
      std::this_thread::yield();
      r = microfmt::check_cpu_lockup(cpu, 0, t, microfmt::lockup_check_options{50, 0, true});
    }
    stop.store(true); // the scope joins the spinning thread once this body returns
  });
  ASSERT_TRUE(threads.has_value());
  EXPECT_EQ(r.kind, microfmt::lockup_kind::soft);
  EXPECT_EQ(r.thread, 42U);
}
