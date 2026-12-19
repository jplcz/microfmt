// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// Real shared objects (DLLs on Windows): the core library owns microfmt's
// state (microfmt_compile.hpp); plugins a and b and this program are
// MICROFMT_SHARED consumers built with hidden visibility. Each test sets
// state in one module and observes it through another, so state that split
// per module fails here.

#include "so_api.hpp"

#include <gtest/gtest.h>
#include <microfmt/formatters/ansi.hpp>
#include <microfmt/log/logger.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace {

struct captured_log {
  int count = 0;
  std::string last;
};

captured_log g_captured;

struct capture_tag {};

} // namespace

namespace microfmt::log {
template <> struct log_sink_traits<capture_tag> {
  using context_type = void;
  static void log(const log_msg &message) noexcept {
    ++g_captured.count;
    g_captured.last.assign(message.payload.data(), message.payload.size());
  }
};
} // namespace microfmt::log

namespace {

template <typename F> std::string call(F fn) {
  char buffer[64] = {};
  const std::size_t size = fn(buffer, sizeof(buffer));
  return std::string(buffer, size);
}

} // namespace

TEST(MicrofmtSharedObjects, ExportedFormattersWorkFromEveryPlugin) {
  EXPECT_EQ("\"q\"|42", call(a_format_debug));
  EXPECT_EQ("\"q\"|42", call(b_format_debug));
}

TEST(MicrofmtSharedObjects, ColorToggleSetHereReachesPlugins) {
  microfmt::ansi::style::colors_enabled = false;
  EXPECT_EQ("x", call(a_format_red));
  EXPECT_EQ("x", call(b_format_red));
  microfmt::ansi::style::colors_enabled = true;
  EXPECT_NE(std::string::npos, call(a_format_red).find('\033'));
  EXPECT_NE(std::string::npos, call(b_format_red).find('\033'));
}

TEST(MicrofmtSharedObjects, DefaultLoggerSetHereReceivesPluginLogs) {
  RELOCO_UNSAFE("the logger outlives its use as the default: the test clears the default before it returns") {
    microfmt::log::logger application("application",
                                      microfmt::log::log_sink(capture_tag{}, microfmt::log::level::trace));
    g_captured = {};
    microfmt::log::set_default_logger(&application);
    a_log_info(1);
    b_log_info(2);
    microfmt::log::set_default_logger(nullptr);
    EXPECT_EQ(2, g_captured.count);
    EXPECT_EQ("plugin 2", g_captured.last);
    a_log_info(3); // no default logger any more: dropped
    EXPECT_EQ(2, g_captured.count);
  }
}

#if !defined(_WIN32)
TEST(MicrofmtSharedObjects, FallibleReadsRecoverInEveryPlugin) {
  int value = 5;
  const auto good = reinterpret_cast<std::uintptr_t>(&value);
  EXPECT_EQ(1, a_fallible_read(good));
  EXPECT_EQ(1, b_fallible_read(good));
  EXPECT_EQ(0, a_fallible_read(16));
  EXPECT_EQ(0, b_fallible_read(16));
}
#endif
