// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <microfmt/log/log_msg.hpp>
#include <microfmt/sinks/async_queue_sink.hpp>
#include <microfmt/sinks/journald_native_sink.hpp>
#include <microfmt/sinks/rotating_file_sink.hpp>

namespace {

// In-memory file system standing in for the real one.
struct fake_fs {
  std::map<std::string, std::string> files;
  std::map<int, std::string> open_fds;
  int next_fd{3};
};

fake_fs &fs() {
  static fake_fs state;
  RELOCO_UNSAFE("test code: tests run on one thread, one at a time") {
    fake_fs *const at = &state;
    return *at;
  }
}

// The system the rotating sink opens, writes, renames and measures files through.
struct fake_system {
  RELOCO_UNSAFE("callers pass a NUL-terminated path")
  static reloco::result<int> open(const char *path, const reloco::fd_open_options &) noexcept {
    RELOCO_UNSAFE("the caller promises the path") {
      const std::string name(path);
      fs().files[name];
      const int fd = fs().next_fd++;
      fs().open_fds[fd] = name;
      return fd;
    }
  }
  static reloco::result<std::size_t> read(int, reloco::span<std::byte>) noexcept { return std::size_t{0}; }
  static reloco::result<std::size_t> write(int fd, reloco::span<const std::byte> bytes) noexcept {
    std::string &file = fs().files[fs().open_fds[fd]];
    for (const std::byte b : bytes) {
      file.push_back(static_cast<char>(b));
    }
    return bytes.size();
  }
  static reloco::result<void> close(int fd) noexcept {
    fs().open_fds.erase(fd);
    return {};
  }
  RELOCO_UNSAFE("callers pass NUL-terminated paths")
  static reloco::result<void> rename(const char *from, const char *to) noexcept {
    RELOCO_UNSAFE("the caller promises the paths") {
      const auto it = fs().files.find(from);
      if (it == fs().files.end()) {
        return reloco::unexpected(reloco::error::not_found);
      }
      const std::string content = it->second;
      fs().files.erase(it);
      fs().files[to] = content;
      return {};
    }
  }
  static reloco::result<std::size_t> file_size(int fd) noexcept { return fs().files[fs().open_fds[fd]].size(); }
};

template <std::size_t PathCapacity> using fake_rotating_sink = microfmt::basic_rotating_file_sink<fake_system, PathCapacity>;

// The fake transport is a plain function, as the system call it stands for, so what it receives goes to a
// per-thread record (Rust: thread_local!): each test reads only what its own thread sent.
thread_local std::string datagram;
thread_local bool send_ok = true;

#if RELOCO_HAS_POSIX_FD
reloco::result<void> capture_datagram(reloco::c_fd, microfmt::string_view d) noexcept {
  datagram.assign(d.to_std());
  if (!send_ok) {
    return reloco::unexpected(reloco::error::io_error);
  }
  return {};
}

reloco::c_fd fake_socket() {
  RELOCO_UNSAFE("test code: the fake send never uses the number") { return reloco::c_fd::from_raw(5); }
}
#endif

} // namespace

TEST(AsyncQueueSinkTest, DrainsInOrderAcrossWraparound) {
  microfmt::async_queue_sink<8> queue;
  std::string out;
  auto append = [&out](microfmt::string_view sv) noexcept { out.append(sv.to_std()); };
  microfmt::callback_sink drain_to(append);

  queue.write("abcdef");
  EXPECT_EQ(queue.drain(drain_to.as_sink(), 4), 4U);
  queue.write("ghij"); // wraps around the end of the storage
  EXPECT_EQ(queue.drain(drain_to.as_sink()), 6U);

  EXPECT_EQ(out, "abcdefghij");
  EXPECT_EQ(queue.size(), 0U);
}

TEST(AsyncQueueSinkTest, KeepsOldestAndCountsDroppedWhenFull) {
  microfmt::async_queue_sink<4> queue;
  queue.write("abcdef");
  EXPECT_EQ(queue.dropped_bytes(), 2U);

  std::string out;
  auto append = [&out](microfmt::string_view sv) noexcept { out.append(sv.to_std()); };
  microfmt::callback_sink drain_to(append);
  queue.drain(drain_to.as_sink());
  EXPECT_EQ(out, "abcd");
}

#if RELOCO_HAS_POSIX_FD
TEST(JournaldNativeSinkTest, BuildsTextFormatDatagram) {
  datagram.clear();
  send_ok = true;
  microfmt::log::journald_native_sink<256> journal(fake_socket(), capture_datagram);
  auto output = journal.as_sink();
  output.log(microfmt::log::log_msg{.logger_name = "net", .lvl = microfmt::log::level::err, .payload = "link down"});

  EXPECT_EQ(datagram, "PRIORITY=3\nSYSLOG_IDENTIFIER=net\nMESSAGE=link down\n");
}

TEST(JournaldNativeSinkTest, UsesBinaryFormForMultilineMessages) {
  datagram.clear();
  send_ok = true;
  microfmt::log::journald_native_sink<256> journal(fake_socket(), capture_datagram);
  auto output = journal.as_sink();
  output.log(microfmt::log::log_msg{.lvl = microfmt::log::level::info, .payload = "a\nb"});

  const std::string expected = std::string("PRIORITY=6\nMESSAGE\n") + std::string("\x03\0\0\0\0\0\0\0", 8) + "a\nb\n";
  EXPECT_EQ(datagram, expected);
}

TEST(JournaldNativeSinkTest, TruncatesLongMessageAndCountsSendFailure) {
  datagram.clear();
  send_ok = false;
  microfmt::log::journald_native_sink<64> journal(fake_socket(), capture_datagram);
  auto output = journal.as_sink();
  const std::string payload(200, 'x');
  output.log(microfmt::log::log_msg{.lvl = microfmt::log::level::warn, .payload = payload});

  EXPECT_EQ(datagram.size(), 64U);
  EXPECT_EQ(datagram.at(datagram.size() - 1), '\n');
  EXPECT_EQ(journal.dropped_records(), 1U);
  send_ok = true;
}

#endif // RELOCO_HAS_POSIX_FD

TEST(RotatingFileSinkTest, RotatesBeforeExceedingLimitAndShiftsBackups) {
  fs() = {};
  fake_rotating_sink<64> sink("app.log", 10, 2);
  sink.write("aaaaaa");
  sink.write("bbbbbb"); // 6 + 6 > 10: rotate first
  sink.write("cccccc"); // rotate again, backups shift
  sink.write("dddd");   // fits (6 + 4)

  EXPECT_EQ(fs().files["app.log"], "ccccccdddd");
  EXPECT_EQ(fs().files["app.log.1"], "bbbbbb");
  EXPECT_EQ(fs().files["app.log.2"], "aaaaaa");
  EXPECT_EQ(sink.dropped_bytes(), 0U);
}

TEST(RotatingFileSinkTest, OldestBackupIsOverwritten) {
  fs() = {};
  fake_rotating_sink<64> sink("a.log", 4, 1);
  sink.write("1111");
  sink.write("2222");
  sink.write("3333");

  EXPECT_EQ(fs().files["a.log"], "3333");
  EXPECT_EQ(fs().files["a.log.1"], "2222");
  EXPECT_EQ(fs().files.count("a.log.2"), 0U);
}

TEST(RotatingFileSinkTest, OversizedWriteGoesWholeIntoFreshFile) {
  fs() = {};
  fake_rotating_sink<64> sink("a.log", 4, 1);
  sink.write("12");
  sink.write("0123456789");

  EXPECT_EQ(fs().files["a.log"], "0123456789");
  EXPECT_EQ(fs().files["a.log.1"], "12");
}

TEST(RotatingFileSinkTest, ResumesSizeOfExistingFile) {
  fs() = {};
  fs().files["a.log"] = "xxxxxxxx";
  fake_rotating_sink<64> sink("a.log", 10, 1);
  EXPECT_EQ(sink.current_size(), 8U);
  sink.write("yyy");

  EXPECT_EQ(fs().files["a.log.1"], "xxxxxxxx");
  EXPECT_EQ(fs().files["a.log"], "yyy");
}
