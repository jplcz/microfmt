// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <cstddef>

#include <microfmt/log/logger.hpp>

namespace {

struct captured_log {
  microfmt::log::level level{microfmt::log::level::off};
  microfmt::array<char, 64> message{};
  std::size_t message_size{0};
  std::size_t count{0};
};

// Per thread, as Rust's thread_local!: the logger is global, but each test thread reads what it logged itself.
thread_local captured_log captured;

void capture_log(const microfmt::log::log_msg &message) noexcept {
  captured.level = message.lvl;
  captured.message_size =
      message.payload.size() < captured.message.size() ? message.payload.size() : captured.message.size();
  microfmt::span<char>(captured.message)
      .first(captured.message_size)
      .copy_from(microfmt::span<const char>(message.payload).first(captured.message_size));
  ++captured.count;
}

microfmt::string_view captured_text() noexcept {
  return microfmt::string_view(microfmt::span<const char>(captured.message).first(captured.message_size));
}

// Tag selecting `capture_log` as a stateless `log_sink` backend, following
// the same tag + `log_sink_traits<Tag>` pattern every built-in backend
// (stdout_color_sink, syslog_sink, ...) uses.
struct capture_log_tag {};

} // namespace

namespace microfmt::log {
template <> struct log_sink_traits<capture_log_tag> {
  using context_type = void;

  static void log(const log_msg &message) noexcept { capture_log(message); }
};
} // namespace microfmt::log

namespace {

// Shared by every thread, so const (Rust: a `static`): logging and set_level work through a shared logger.
const microfmt::log::logger application_logger("application",
                                               microfmt::log::sync_log_sink(capture_log_tag{}, microfmt::log::level::trace));

} // namespace

#define MICROFMT_DEFAULT_LOGGER application_logger
#include <microfmt/log/macros.hpp>

TEST(LoggerConfigurationTest, DefaultMacrosUseApplicationLoggerOverride) {
  captured = {};
  application_logger.set_level(microfmt::log::level::trace);

  MICROFMT_LOG_INFO("value={}", 42);

  EXPECT_EQ(captured.count, 1U);
  EXPECT_EQ(captured.level, microfmt::log::level::info);
  EXPECT_EQ(captured_text(), "value=42");
}

TEST(LoggerConfigurationTest, CompileTimeFormatStringsUseLoggerOverloads) {
  RELOCO_UNSAFE("the logger outlives its use as the default: the test clears the default before it returns") {
    captured = {};
    application_logger.set_level(microfmt::log::level::trace);

    application_logger.info(MICROFMT_STRING("value={:04x}"), 0x2a);

    EXPECT_EQ(captured.count, 1U);
    EXPECT_EQ(captured.level, microfmt::log::level::info);
    EXPECT_EQ(captured_text(), "value=002a");

    captured = {};
    microfmt::log::set_default_logger(&application_logger);
    microfmt::log::warn(MICROFMT_STRING("enabled={}"), true);

    EXPECT_EQ(captured.count, 1U);
    EXPECT_EQ(captured.level, microfmt::log::level::warn);
    EXPECT_EQ(captured_text(), "enabled=true");

    captured = {};
    MICROFMT_LOGGER_ERROR(application_logger, "code={:02X}", 0x2a);

    EXPECT_EQ(captured.count, 1U);
    EXPECT_EQ(captured.level, microfmt::log::level::err);
    EXPECT_EQ(captured_text(), "code=2A");

    captured = {};
    MICROFMT_LOGGER_DEBUG(application_logger, "ready");

    EXPECT_EQ(captured.count, 1U);
    EXPECT_EQ(captured.level, microfmt::log::level::debug);
    EXPECT_EQ(captured_text(), "ready");

    microfmt::log::set_default_logger(nullptr);
  }
}

TEST(LoggerConfigurationTest, LogAcceptsPreBuiltLogMsgForAdvancedUsage) {
  captured = {};
  application_logger.set_level(microfmt::log::level::trace);

  application_logger.log(microfmt::log::log_msg{
      .logger_name = "forwarded",
      .lvl = microfmt::log::level::warn,
      .payload = "relayed payload",
  });

  EXPECT_EQ(captured.count, 1U);
  EXPECT_EQ(captured.level, microfmt::log::level::warn);
  EXPECT_EQ(captured_text(), "relayed payload");

  // Still honors the logger's configured level threshold.
  captured = {};
  application_logger.set_level(microfmt::log::level::err);
  application_logger.log(microfmt::log::log_msg{
      .lvl = microfmt::log::level::info,
      .payload = "filtered out",
  });
  EXPECT_EQ(captured.count, 0U);

  application_logger.set_level(microfmt::log::level::trace);
}

TEST(LoggerConfigurationTest, DefaultLoggerCanBeSetOrCleared) {
  RELOCO_UNSAFE("the logger outlives its use as the default: the test clears the default before it returns") {
    captured = {};
    microfmt::log::set_default_logger(nullptr);
    EXPECT_EQ(microfmt::log::default_logger(), nullptr);

    microfmt::log::info("not emitted");
    EXPECT_EQ(captured.count, 0U);

    microfmt::log::set_default_logger(&application_logger);
    EXPECT_EQ(microfmt::log::default_logger(), &application_logger);

    microfmt::log::info("configured={}", true);
    EXPECT_EQ(captured.count, 1U);
    EXPECT_EQ(captured.level, microfmt::log::level::info);
    EXPECT_EQ(captured_text(), "configured=true");

    microfmt::log::set_default_logger(nullptr);
  }
}
