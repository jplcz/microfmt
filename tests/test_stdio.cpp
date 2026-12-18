// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstddef>
#include <string>
#include <gtest/gtest.h>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

#if RELOCO_HAS_POSIX_FD
#include <unistd.h>
#endif

namespace {
// Everything in the stream, read from the start.
std::string read_all(microfmt::c_file file) {
  std::string out;
  file.rewind();
  microfmt::array<std::byte, 16> chunk{};
  for (;;) {
    const auto got = file.read(chunk.as_span());
    if (!got) {
      ADD_FAILURE() << "read failed";
      break;
    }
    for (const std::byte b : chunk.as_span().first(*got)) {
      out.push_back(static_cast<char>(b));
    }
    if (*got < chunk.size()) {
      break;
    }
  }
  return out;
}
} // namespace

TEST(StdioTest, FileSinkWritesToTheStream) {
  auto file = microfmt::owned_c_file::temporary();
  ASSERT_TRUE(file);
  microfmt::print(file->borrow(), "Status: {}, Code: 0x{:02x}", "OK", 0x1F);
  EXPECT_EQ(read_all(file->borrow()), "Status: OK, Code: 0x1f");
}

TEST(StdioTest, FilePrintlnAppendsNewline) {
  auto file = microfmt::owned_c_file::temporary();
  ASSERT_TRUE(file);
  microfmt::println(file->borrow(), "Line {:d}", 1);
  microfmt::println(file->borrow());
  EXPECT_EQ(read_all(file->borrow()), "Line 1\n\n");
}

#if RELOCO_HAS_POSIX_FD
TEST(StdioTest, PosixPipeSink) {
  microfmt::array<int, 2> ends{};
  RELOCO_UNSAFE("test code: pipe fills the two descriptors of ends") { ASSERT_EQ(::pipe(ends.data()), 0); }
  RELOCO_UNSAFE("test code: pipe returned two open descriptors, each owned by one owned_c_fd only") {
    const auto reader = microfmt::owned_c_fd::from_raw(ends.unsafe_at(0));
    {
      const auto writer = microfmt::owned_c_fd::from_raw(ends.unsafe_at(1));
      microfmt::println(writer.borrow(), "FD Test: val={}", 42);
    } // closes the write end

    microfmt::array<std::byte, 32> buffer{};
    const auto got = reader.borrow().read(buffer.as_span());
    ASSERT_TRUE(got);
    std::string text;
    for (const std::byte b : buffer.as_span().first(*got)) {
      text.push_back(static_cast<char>(b));
    }
    EXPECT_EQ(text, "FD Test: val=42\n");
  }
}
#endif
