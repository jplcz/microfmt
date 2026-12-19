// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <string>

#include <microfmt/log/log_msg.hpp>
#include <microfmt/sinks/posix_fd_sink.hpp>
#include <microfmt/sinks/socket_sink.hpp>
#include <microfmt/sinks/win_debug_sink.hpp>

namespace {

// Scripted fake transport: each call consumes the next step (a byte count, or an error).
struct step {
  std::ptrdiff_t result;
  reloco::error err;
};

constexpr reloco::error none = reloco::error::io_error; // unused when the step succeeds

struct fake_transport {
  std::array<step, 8> steps{};
  std::size_t step_count{0};
  std::size_t calls{0};
  std::string received;
  int last_fd{-1};

  reloco::result<std::size_t> run(int fd, microfmt::string_view data) noexcept {
    last_fd = fd;
    const step s = calls < step_count ? steps.at(calls) : step{-1, reloco::error::io_error};
    ++calls;
    if (s.result < 0) {
      return reloco::unexpected(s.err);
    }
    const auto n = static_cast<std::size_t>(s.result) < data.size() ? static_cast<std::size_t>(s.result) : data.size();
    received += data.substr(0, n).to_std();
    return n;
  }
};

// The transport hooks are plain functions, so the fake lives per thread (Rust: thread_local!): each test sees only
// its own thread's calls.
fake_transport &transport() {
  thread_local fake_transport state;
  return state;
}

// The descriptor system the fd sinks write through.
struct fake_system {
  static reloco::result<int> open(const char *, const reloco::fd_open_options &) noexcept { return 3; }
  static reloco::result<std::size_t> read(int, reloco::span<std::byte>) noexcept { return std::size_t{0}; }
  static reloco::result<std::size_t> write(int fd, reloco::span<const std::byte> bytes) noexcept {
    std::string text;
    for (const std::byte b : bytes) {
      text.push_back(static_cast<char>(b));
    }
    return transport().run(fd, microfmt::string_view(text));
  }
  static reloco::result<void> close(int) noexcept { return {}; }
};

using fake_fd = reloco::basic_c_fd<fake_system>;
using fake_fd_sink = microfmt::basic_fd_sink<fake_system>;

// A descriptor number for the fake system, which never reaches the OS.
fake_fd fd_number(int fd) {
  RELOCO_UNSAFE("test code: the fake system only records the number") { return fake_fd::from_raw(fd); }
}

#if RELOCO_HAS_POSIX_FD
reloco::result<std::size_t> fake_send(reloco::c_fd socket, microfmt::string_view data) noexcept {
  return transport().run(socket.as_raw(), data);
}

reloco::c_fd socket_number(int fd) {
  RELOCO_UNSAFE("test code: the fake send only records the number") { return reloco::c_fd::from_raw(fd); }
}
#endif

void script(std::initializer_list<step> list) {
  transport() = {};
  for (const step s : list) {
    transport().steps.at(transport().step_count++) = s;
  }
}

// What the debug-output callback (a plain function) received, per thread.
thread_local std::string debug_chunks;
thread_local std::size_t debug_chunk_count = 0;

// Stands in for OutputDebugStringA, which takes a C string.
void capture_debug(const char *text) noexcept {
  RELOCO_UNSAFE("win_debug_sink passes a NUL-terminated chunk of its own buffer") { debug_chunks += text; }
  debug_chunks += '|';
  ++debug_chunk_count;
}

} // namespace

TEST(PosixFdSinkTest, ContinuesShortWritesAndEintr) {
  script({{3, none}, {-1, reloco::error::interrupted}, {100, none}});
  fake_fd_sink sink(fd_number(7));
  sink.write("hello world");

  EXPECT_EQ(transport().received, "hello world");
  EXPECT_EQ(transport().last_fd, 7);
  EXPECT_EQ(sink.dropped_bytes(), 0U);
}

TEST(PosixFdSinkTest, DropsAndCountsBytesOnHardError) {
  script({{2, none}, {-1, reloco::error::io_error}});
  fake_fd_sink sink(fd_number(1));
  sink.write("abcdef");

  EXPECT_EQ(transport().received, "ab");
  EXPECT_EQ(sink.dropped_bytes(), 4U);
}

TEST(PosixFdSinkTest, EagainDropsByDefaultAndRetriesOnRequest) {
  script({{-1, reloco::error::try_again}});
  fake_fd_sink dropping(fd_number(1));
  dropping.write("xyz");
  EXPECT_EQ(dropping.dropped_bytes(), 3U);

  script({{-1, reloco::error::try_again}, {-1, reloco::error::try_again}, {10, none}});
  fake_fd_sink retrying(fd_number(1), microfmt::posix_fd_policy::retry);
  retrying.write("xyz");
  EXPECT_EQ(transport().received, "xyz");
  EXPECT_EQ(retrying.dropped_bytes(), 0U);
}

TEST(PosixFdSinkTest, ZeroLengthWriteIsDroppedInsteadOfSpinning) {
  script({{0, none}});
  fake_fd_sink sink(fd_number(1));
  sink.write("abc");

  EXPECT_EQ(transport().calls, 1U);
  EXPECT_EQ(sink.dropped_bytes(), 3U);
}

TEST(PosixFdSinkTest, FormatsThroughTypeErasedSink) {
  script({{100, none}, {100, none}, {100, none}}); // one write per formatted piece
  fake_fd_sink sink(fd_number(1));
  microfmt::format_to(sink.as_sink(), "{}-{}", 1, "two");

  EXPECT_EQ(transport().received, "1-two");
}

TEST(PosixFdSinkTest, LogAdapterWritesOneLinePerRecord) {
  script({{100, none}});
  fake_fd_sink target(fd_number(1));
  microfmt::log::basic_fd_log_sink<fake_system, 64> adapter(target);
  auto output = adapter.as_sink();
  output.log(microfmt::log::log_msg{.logger_name = "net", .lvl = microfmt::log::level::info, .payload = "up"});

  EXPECT_EQ(transport().received, "[net] up\n");
}

#if RELOCO_HAS_POSIX_FD
TEST(SocketSinkTest, DatagramModeSendsOnePacketPerWrite) {
  script({{5, none}});
  microfmt::socket_sink sink(socket_number(4), fake_send);
  sink.write("hello");

  EXPECT_EQ(transport().calls, 1U);
  EXPECT_EQ(transport().received, "hello");
  EXPECT_EQ(sink.dropped_bytes(), 0U);
}

TEST(SocketSinkTest, DatagramModeDoesNotResendAfterFailure) {
  script({{-1, reloco::error::resource_exhausted}});
  microfmt::socket_sink sink(socket_number(4), fake_send);
  sink.write("hello");

  EXPECT_EQ(transport().calls, 1U);
  EXPECT_EQ(sink.dropped_bytes(), 5U);
}

TEST(SocketSinkTest, StreamModeContinuesShortSends) {
  script({{2, none}, {-1, reloco::error::interrupted}, {10, none}});
  microfmt::socket_sink sink(socket_number(4), fake_send, microfmt::socket_sink_mode::stream);
  sink.write("hello");

  EXPECT_EQ(transport().received, "hello");
  EXPECT_EQ(sink.dropped_bytes(), 0U);
}

TEST(SocketSinkTest, LogAdapterAddsNewlineOnlyWhenRequested) {
  script({{100, none}});
  microfmt::socket_sink target(socket_number(4), fake_send);
  microfmt::log::socket_log_sink<64> packet(target, false);
  auto output = packet.as_sink();
  output.log(microfmt::log::log_msg{.lvl = microfmt::log::level::warn, .payload = "low"});
  EXPECT_EQ(transport().received, "low");

  script({{100, none}});
  microfmt::log::socket_log_sink<64> stream(target);
  auto stream_output = stream.as_sink();
  stream_output.log(microfmt::log::log_msg{.lvl = microfmt::log::level::warn, .payload = "low"});
  EXPECT_EQ(transport().received, "low\n");
}

#endif // RELOCO_HAS_POSIX_FD

TEST(WinDebugSinkTest, SplitsLongOutputIntoNulTerminatedChunks) {
  debug_chunks.clear();
  debug_chunk_count = 0;
  microfmt::win_debug_sink<5> sink(capture_debug);
  sink.write("abcdefghij");

  EXPECT_EQ(debug_chunks, "abcd|efgh|ij|");
  EXPECT_EQ(debug_chunk_count, 3U);
}

TEST(WinDebugSinkTest, LogAdapterSendsRecordLine) {
  debug_chunks.clear();
  microfmt::win_debug_sink<64> target(capture_debug);
  microfmt::log::win_debug_log_sink<64> adapter(target);
  auto output = adapter.as_sink();
  output.log(microfmt::log::log_msg{.logger_name = "ui", .lvl = microfmt::log::level::err, .payload = "boom"});

  EXPECT_EQ(debug_chunks, "[ui] boom\n|");
}
