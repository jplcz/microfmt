// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <cstddef>

#include <microfmt/log/log_msg.hpp>
#include <microfmt/sinks/android_log_sink.hpp>
#if defined(MICROFMT_COMPILE_WITH_SYSLOG)
#include <microfmt/sinks/syslog_sink.hpp>
#endif

namespace {

// Text a fake backend received, cut to N characters.
template <std::size_t N> struct captured_text {
  microfmt::array<char, N> chars{};
  std::size_t size{0};

  void assign(microfmt::string_view text) noexcept {
    size = text.size() < N ? text.size() : N;
    microfmt::span<char>(chars).first(size).copy_from(microfmt::span<const char>(text).first(size));
  }
  [[nodiscard]] microfmt::string_view view() const noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view(microfmt::span<const char>(chars).first(size));
  }
};

#if defined(MICROFMT_COMPILE_WITH_SYSLOG)
struct syslog_record {
  int priority{0};
  captured_text<128> message{};
};
#endif

struct android_record {
  int priority{0};
  captured_text<64> tag{};
  captured_text<128> message{};
};

// The fake backends are plain functions, as the system calls they stand for, so what they receive goes to a
// per-thread record (Rust: thread_local!): each test reads only what its own thread logged.
#if defined(MICROFMT_COMPILE_WITH_SYSLOG)
thread_local syslog_record captured_syslog;
#endif
thread_local android_record captured_android_log;

#if defined(MICROFMT_COMPILE_WITH_SYSLOG)
void capture_syslog(int priority, microfmt::string_view message) noexcept {
  captured_syslog.priority = priority;
  captured_syslog.message.assign(message);
}
#endif

void capture_android_log(int priority, microfmt::string_view tag, microfmt::string_view message) noexcept {
  captured_android_log.priority = priority;
  captured_android_log.tag.assign(tag);
  captured_android_log.message.assign(message);
}

} // namespace

#if defined(MICROFMT_COMPILE_WITH_SYSLOG)
TEST(PlatformLogSinkTest, SyslogMapsLevelAndIncludesLoggerName) {
  captured_syslog = {};
  microfmt::log::syslog_sink<64> syslog(capture_syslog);
  auto output = syslog.as_sink();
  const microfmt::log::log_msg message{
      .logger_name = "daemon",
      .lvl = microfmt::log::level::warn,
      .payload = "connection lost",
  };

  output.log(message);

  EXPECT_EQ(captured_syslog.priority, LOG_WARNING);
  EXPECT_EQ(captured_syslog.message.view(), "[daemon] connection lost");
}
#endif

TEST(PlatformLogSinkTest, AndroidMapsLevelsAndHonorsSinkThreshold) {
  captured_android_log = {};
  microfmt::log::android_log_sink<64, 16> android("microfmt", capture_android_log);
  auto output = android.as_sink();
  output.set_level(microfmt::log::level::err);

  output.log(microfmt::log::log_msg{
      .logger_name = "sensor",
      .lvl = microfmt::log::level::info,
      .payload = "ready",
  });
  EXPECT_EQ(captured_android_log.message.size, 0U);

  output.log(microfmt::log::log_msg{
      .logger_name = "sensor",
      .lvl = microfmt::log::level::err,
      .payload = "overheat",
  });

  EXPECT_EQ(captured_android_log.priority, ANDROID_LOG_ERROR);
  // The originating logger's name is forwarded as the logcat tag.
  EXPECT_EQ(captured_android_log.tag.view(), "sensor");
  EXPECT_EQ(captured_android_log.message.view(), "overheat");
}

TEST(PlatformLogSinkTest, AndroidFallsBackToSinkTagWhenLoggerNameIsEmpty) {
  captured_android_log = {};
  microfmt::log::android_log_sink<64, 16> android("microfmt", capture_android_log);
  auto output = android.as_sink();

  output.log(microfmt::log::log_msg{
      .lvl = microfmt::log::level::info,
      .payload = "no logger name",
  });

  EXPECT_EQ(captured_android_log.tag.view(), "microfmt");
}
