// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <string>

#include <microfmt/log/log_msg.hpp>
#include <microfmt/sinks/systemd_sink.hpp>

namespace {

struct journal_record {
  int priority{0};
  std::string identifier;
  std::string message;
};

// The journal callback is a plain function, so what it receives goes to a per-thread record (Rust: thread_local!).
thread_local journal_record captured_journal;

void capture_journal(int priority, microfmt::string_view identifier, microfmt::string_view message) noexcept {
  captured_journal.priority = priority;
  captured_journal.identifier = identifier.to_std();
  captured_journal.message = message.to_std();
}

} // namespace

TEST(SystemdSinkTest, MapsSeverityAndForwardsStructuredFields) {
  captured_journal = {};
  microfmt::log::systemd_sink<128, 32> journal(capture_journal);
  auto output = journal.as_sink();

  output.log(microfmt::log::log_msg{
      .logger_name = "telemetry",
      .lvl = microfmt::log::level::err,
      .payload = "sensor timeout",
  });

  EXPECT_EQ(captured_journal.priority, LOG_ERR);
  EXPECT_EQ(captured_journal.identifier, "telemetry");
  EXPECT_EQ(captured_journal.message, "sensor timeout");
}

TEST(SystemdSinkTest, HonorsConfiguredSinkThreshold) {
  captured_journal = {};
  microfmt::log::systemd_sink<> journal(capture_journal);
  auto output = journal.as_sink();
  output.set_level(microfmt::log::level::critical);

  output.log(microfmt::log::log_msg{
      .logger_name = "telemetry",
      .lvl = microfmt::log::level::warn,
      .payload = "low battery",
  });

  EXPECT_TRUE(captured_journal.message.empty());
}
