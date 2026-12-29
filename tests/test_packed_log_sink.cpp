// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/log/log_sealing.hpp>
#include <microfmt/log/logger.hpp>
#include <microfmt/sinks/packed_log_sink.hpp>

#include <reloco/array.hpp>
#include <reloco/inflate.hpp>
#include <reloco/lz4.hpp>
#include <reloco/scope.hpp>
#include <reloco/span.hpp>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace log = microfmt::log;
using bytes = std::vector<std::byte>;

/** Keeps each write. */
struct target {
  std::vector<bytes> writes{};
  void write(microfmt::string_view data) noexcept {
    bytes b;
    for (const char c : data) {
      b.push_back(static_cast<std::byte>(c));
    }
    writes.push_back(std::move(b));
  }
  [[nodiscard]] bytes all() const {
    bytes out;
    for (const bytes &w : writes) {
      for (const std::byte b : w) {
        out.push_back(b);
      }
    }
    return out;
  }
};

std::string text(reloco::span<const std::byte> in) {
  std::string s;
  for (const std::byte b : in) {
    s += static_cast<char>(b);
  }
  return s;
}

/** All members, one after the other. */
std::string gunzip(const bytes &in) {
  reloco::inflate_workspace work;
  std::string s;
  bytes out(100'000);
  reloco::span<const std::byte> rest(in);
  while (!rest.empty()) {
    const auto r = reloco::gzip_decompress(rest, out, work);
    if (!r) {
      return s + "<damaged>";
    }
    s += text(reloco::span<const std::byte>(out).first(r->produced));
    rest = rest.subspan(r->consumed);
  }
  return s;
}

reloco::array<std::byte, 32> key(int n) {
  reloco::array<std::byte, 32> k{};
  for (std::byte &b : k) {
    b = static_cast<std::byte>(n);
    n = (n * 7 + 1) % 251;
  }
  return k;
}

struct opened {
  std::string content;
  std::uint64_t number;
  std::uint64_t missing;
  std::size_t skipped;
  bool first;
  bool repeated;
};

template <typename Opener> std::vector<opened> open_all(Opener &opener, const bytes &file) {
  std::vector<opened> out;
  bytes room(file.size());
  std::size_t at = 0;
  while (const auto b = opener.next(file, at, room)) {
    out.push_back({text(b->content), b->number, b->missing, b->skipped, b->first, b->repeated});
  }
  EXPECT_EQ(at, file.size());
  return out;
}

} // namespace

TEST(PackedLogSink, GzipMembers) {
  target file;
  using sink = log::packed_log_sink<target>;
  {
    const sink out(file);
    const log::logger logger("app", out.as_sink());
    for (int i = 0; i < 2000; ++i) {
      logger.info("request {} took {} ms", i, i % 7);
    }
    EXPECT_GE(file.writes.size(), 1U);
    const std::size_t before = file.writes.size();
    logger.error("bad");
    EXPECT_EQ(file.writes.size(), before + 1); // at once
    logger.info("last");
    out.flush();
    out.flush();
    EXPECT_EQ(file.writes.size(), before + 2);
    logger.info("in the destructor");
    EXPECT_EQ(out.dropped(), 0U);
    EXPECT_GT(out.totals().records, 5 * out.totals().written);
  }
  std::string expected;
  for (int i = 0; i < 2000; ++i) {
    expected += "INFO  app: request " + std::to_string(i) + " took " + std::to_string(i % 7) + " ms\n";
  }
  expected += "ERROR app: bad\nINFO  app: last\nINFO  app: in the destructor\n";
  EXPECT_EQ(gunzip(file.all()), expected);
  for (const bytes &w : file.writes) { // each by itself
    EXPECT_EQ(gunzip(w).find("<damaged>"), std::string::npos);
  }
}

TEST(PackedLogSink, OtherPackings) {
  target file;
  {
    const log::packed_log_sink<target, log::lz4_packing, log::no_sealing, log::json_encoder, 4096> out(file);
    const log::logger logger("app", out.as_sink());
    for (int i = 0; i < 200; ++i) {
      logger.info("request {}", i);
    }
  }
  std::string s;
  bytes room(10'000);
  for (const bytes &w : file.writes) {
    const auto r = reloco::lz4_decompress_frame(w, room);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->consumed, w.size());
    s += text(reloco::span<const std::byte>(room).first(r->produced));
  }
  EXPECT_NE(s.find("\"request 0\""), std::string::npos) << s.substr(0, 200);
  EXPECT_NE(s.find("\"request 199\""), std::string::npos);

  target small;
  {
    const log::packed_log_sink<target, log::gzip_packing<9>, log::no_sealing, log::line_encoder, 1024, 64> out(
        small, log::line_encoder{}, log::level::off);
    const log::logger logger("a", out.as_sink());
    logger.critical("not at once");
    EXPECT_TRUE(small.writes.empty());
    logger.info("{}", microfmt::string_view("0123456789012345678901234567890123456789012345678901234567890123456789"));
  }
  EXPECT_EQ(gunzip(small.all()).substr(0, 20), "CRIT  a: not at once");
}

TEST(PackedLogSink, Sealed) {
  const auto secret = key(3);
  reloco::x25519 reader(secret);
  const auto reader_key = reader.public_key();
  ASSERT_TRUE(reader_key.has_value());

  target file;
  const auto run = [&file, &reader_key](int seed, int records) {
    const auto random = key(seed);
    log::log_sealer<> sealer(*reader_key, random);
    ASSERT_TRUE(sealer.ready().has_value());
    const log::packed_log_sink<target, log::no_packing, log::log_sealer<>, log::line_encoder, 1024, 64> out(file,
                                                                                                            sealer);
    const log::logger logger("a", out.as_sink());
    for (int i = 0; i < records; ++i) {
      logger.error("{}", i);
    }
  };
  run(5, 5);
  run(6, 2);
  ASSERT_EQ(file.writes.size(), 7U);
  const bytes everything = file.all();
  EXPECT_EQ(text(everything).find("ERROR"), std::string::npos);

  log::log_opener<> opener(secret);
  const bytes first = file.writes.at(0);
  EXPECT_EQ(log::sealed_log_cipher(first), 3U);
  auto all = open_all(opener, file.all());
  ASSERT_EQ(all.size(), 7U);
  for (std::size_t i = 0; i < 7; ++i) {
    const std::size_t n = i < 5 ? i : i - 5;
    EXPECT_EQ(all.at(i).content, "ERROR a: " + std::to_string(n) + "\n");
    EXPECT_EQ(all.at(i).number, n);
    EXPECT_EQ(all.at(i).first, n == 0);
    EXPECT_EQ(all.at(i).missing, 0U);
    EXPECT_FALSE(all.at(i).repeated);
  }

  // One missing, one twice, one cut short whose size reaches into the good ones after it, one with a changed byte.
  bytes f = file.writes.at(0);
  const auto add = [](bytes &to, const bytes &b, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
      to.push_back(b.at(i));
    }
  };
  const std::size_t size = f.size();
  add(f, file.writes.at(2), size);
  add(f, file.writes.at(2), size);
  add(f, file.writes.at(3), 60);
  add(f, file.writes.at(5), size);
  bytes changed = file.writes.at(6);
  changed.at(50) ^= std::byte{1};
  add(f, changed, size);
  log::log_opener<> second(secret);
  all = open_all(second, f);
  ASSERT_EQ(all.size(), 4U);
  EXPECT_EQ(all.at(1).missing, 1U);
  EXPECT_TRUE(all.at(2).repeated);
  EXPECT_EQ(all.at(3).skipped, 60U);
  EXPECT_TRUE(all.at(3).first);
  EXPECT_EQ(second.skipped_at_end(), size);

  // Everything of the header counts.
  for (std::size_t i = 0; i < 48; ++i) {
    bytes w = file.writes.at(1);
    w.at(i) ^= std::byte{1};
    log::log_opener<> o(secret);
    EXPECT_TRUE(open_all(o, w).empty()) << i;
  }
  const auto wrong = key(4);
  log::log_opener<> other(wrong);
  EXPECT_TRUE(open_all(other, file.all()).empty());
}

TEST(PackedLogSink, SealsWhatIsPacked) {
  const auto secret = key(3);
  reloco::x25519 reader(secret);
  const auto reader_key = reader.public_key();
  ASSERT_TRUE(reader_key.has_value());
  target file;
  const auto random = key(9);
  log::log_sealer<> sealer(*reader_key, random);
  {
    const log::packed_log_sink<target, log::gzip_packing<>, log::log_sealer<>> out(file, sealer);
    const log::logger logger("a", out.as_sink());
    for (int i = 0; i < 5000; ++i) {
      logger.info("number {}", i);
    }
  }
  log::log_opener<> opener(secret);
  const bytes f = file.all();
  bytes room(f.size());
  bytes packed;
  std::size_t at = 0;
  while (const auto b = opener.next(f, at, room)) {
    for (const std::byte v : b->content) {
      packed.push_back(v);
    }
  }
  const std::string s = gunzip(packed);
  EXPECT_NE(s.find("INFO  a: number 0\n"), std::string::npos);
  EXPECT_NE(s.find("INFO  a: number 4999\n"), std::string::npos);

  // A key that is none: nothing is written, least of all in the clear.
  target none;
  log::log_sealer<> bad(reloco::x25519_public_key{}, random);
  EXPECT_FALSE(bad.ready().has_value());
  const log::packed_log_sink<target, log::gzip_packing<>, log::log_sealer<>> out(none, bad);
  const log::logger logger("a", out.as_sink());
  logger.info("x");
  logger.error("y");
  EXPECT_TRUE(none.writes.empty());
  EXPECT_EQ(out.dropped(), 2U);
}

TEST(PackedLogSink, SeveralThreads) {
  target file;
  {
    const log::packed_log_sink<target, log::lz4_packing, log::no_sealing, log::line_encoder, 2048, 128> out(file);
    const log::sync_log_sink sink = out.as_sink();
    const auto r = reloco::scope([&sink](reloco::thread_scope &s) noexcept {
      for (int t = 0; t < 4; ++t) {
        const auto h = s.spawn([&sink, t]() noexcept {
          const log::logger logger("t", sink);
          for (int i = 0; i < 500; ++i) {
            logger.info("{}:{};", t, i);
          }
        });
        EXPECT_TRUE(h.has_value());
      }
    });
    EXPECT_TRUE(r.has_value());
  }
  std::string s;
  bytes room(4096);
  for (const bytes &w : file.writes) {
    const auto got = reloco::lz4_decompress_frame(w, room);
    ASSERT_TRUE(got.has_value());
    s += text(reloco::span<const std::byte>(room).first(got->produced));
  }
  for (int t = 0; t < 4; ++t) {
    for (int i = 0; i < 500; ++i) {
      const std::string line = " " + std::to_string(t) + ":" + std::to_string(i) + ";\n";
      EXPECT_NE(s.find(line), std::string::npos) << line;
    }
  }
}
