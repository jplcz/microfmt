// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/floating.hpp>
#include <microfmt/log/deferred.hpp>
#include <microfmt/log/deferred_decoder.hpp>
#include <microfmt/sinks/container_sink.hpp>

#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace {

namespace log = microfmt::log;

// The wire; and the "ELF file": the entries, collected by what the macro does.
struct wire {
  std::string &bytes;
  void write(microfmt::string_view s) { bytes.append(s.to_std()); }
};
microfmt::instant fixed_time() noexcept { return microfmt::instant() + reloco::duration::from_micros(1204518); }

struct point {
  int x;
  int y;
};

// This very program, for its entries.
std::string own_file() {
  std::string s;
#if defined(__linux__)
  RELOCO_UNSAFE("reads the program's own file with the C library, into a live buffer") {
    if (std::FILE *f = std::fopen("/proc/self/exe", "rb")) {
      reloco::array<char, 4096> part{};
      for (std::size_t n = 0; (n = std::fread(part.data(), 1, part.size(), f)) != 0;) {
        s.append(part.data(), n);
      }
      (void)std::fclose(f);
    }
  }
#endif
  return s;
}
reloco::span<const std::byte> bytes(const std::string &s) {
  return reloco::span<const char>(s.data(), s.size()).as_bytes();
}

template <typename T> void from_a_template(const log::deferred_logger<wire> &to, T v) {
  MICROFMT_DEFER_INFO(to, "template {}", v);
}
inline void from_an_inline(const log::deferred_logger<wire> &to) { MICROFMT_DEFER_WARN(to, "inline"); }

} // namespace

template <> struct microfmt::formatter<point> {
  bool hex{false};
  constexpr void parse(format_parse_context &ctx) noexcept { hex = ctx.front() == 'x'; }
  void format(const point &p, const sink &out) const noexcept {
    if (hex) {
      microfmt::format_to(out, "<{:x},{:x}>", p.x, p.y);
    } else {
      microfmt::format_to(out, "<{},{}>", p.x, p.y);
    }
  }
};

class DeferredLogTest : public ::testing::Test {
protected:
  std::string sent;
  log::deferred_logger<wire> logger{wire{sent}, log::level::debug, &fixed_time};
  const std::string file = own_file();
  std::vector<log::deferred_entry> index = std::vector<log::deferred_entry>(log::deferred_messages::count(bytes(file)));

  void SetUp() override {
    if (file.empty()) {
      GTEST_SKIP() << "needs the program's own file";
    }
    ASSERT_FALSE(index.empty());
  }
  std::string decode(bool lines = false) {
    std::string text;
    microfmt::container_sink<std::string> out(text);
    const auto messages =
        log::deferred_messages::open(bytes(file), reloco::span<log::deferred_entry>(index.data(), index.size()));
    if (!messages) {
      return "no messages";
    }
    log::deferred_stream stream;
    stream.feed(microfmt::string_view(sent.data(), sent.size()), [&](const log::deferred_frame &f) {
      log::deferred_record r;
      if (!messages->read(f, r)) {
        text += "?";
      } else if (lines) {
        microfmt::format_to(out.as_sink(), "{:l}\n", r);
      } else {
        microfmt::format_to(out.as_sink(), "{}\n", r);
      }
    });
    text += std::string(stream.damaged(), '!');
    sent.clear();
    return text;
  }
};

// The same arguments, sent and printed directly.
#define EXPECT_SAME(...)                                                                                               \
  do {                                                                                                                 \
    MICROFMT_DEFER_INFO(logger, __VA_ARGS__);                                                                          \
    microfmt::buffer_sink<300> expected;                                                                               \
    microfmt::format_to(expected.as_sink(), __VA_ARGS__);                                                              \
    EXPECT_EQ(decode(), std::string(expected.view().to_std()) + "\n");                                                 \
  } while (0)

TEST_F(DeferredLogTest, PrintsWhatTheDeviceWouldHave) {
  EXPECT_SAME("nothing");
  EXPECT_SAME("{} {} {}", 0, -1, 255U);
  EXPECT_SAME("{:x} {:#x} {:08} {:x}", 48879, std::uint64_t{0xFFFFFFFFFFFFFFFF}, 42, -255);
  EXPECT_SAME("{} {}", (std::numeric_limits<std::int64_t>::min)(), (std::numeric_limits<std::int64_t>::max)());
  EXPECT_SAME("{} {}", std::int8_t{-128}, std::uint16_t{65535});
  EXPECT_SAME("{} {:?} {}", 'x', '\n', true);
#ifdef RELOCO_ENABLE_FLOAT
  EXPECT_SAME("{} {:.2f} {}", 1.5F, 3.14159, -0.0);
#endif
  EXPECT_SAME("{1} before {0}, {{braces}}", "one", "two");
  EXPECT_SAME("{} {}", microfmt::string_view("view"), static_cast<const char *>("pointer"));
  EXPECT_SAME("{:x} and {}", point{16, 17}, point{1, 2}); // printed by the device
  EXPECT_SAME("{}{:>5}", "", "zzz");
}

TEST_F(DeferredLogTest, LineWithTimeLevelAndPlace) {
  MICROFMT_DEFER_ERROR(logger, "rx {} bytes", 1514);
  const std::string line = std::to_string(__LINE__ - 1);
  EXPECT_LE(sent.size(), 16U);
  EXPECT_EQ(decode(true), "[1.204518] [" + std::string(to_string_view(log::level::err).to_std()) +
                              "] test_deferred_log.cpp:" + line + ": rx 1514 bytes\n");
}

TEST_F(DeferredLogTest, TemplatesInlineFunctionsAndLevels) {
  from_a_template(logger, 1);
  from_a_template(logger, "text");
  from_an_inline(logger);
  int evaluated = 0;
  MICROFMT_DEFER_TRACE(logger, "not sent {}", ++evaluated);
  logger.set_level(log::level::off);
  MICROFMT_DEFER_CRITICAL(logger, "not sent {}", ++evaluated);
  EXPECT_EQ(evaluated, 0);
  EXPECT_EQ(decode(), "template 1\ntemplate text\ninline\n");
}

TEST_F(DeferredLogTest, LongTextsAreCut) {
  const std::string text(400, 'a');
  MICROFMT_DEFER_INFO(logger, "{}|{}|{}", text.c_str(), 7, "end");
  EXPECT_EQ(logger.dropped(), 0U);
  const std::string got = decode();
  EXPECT_GT(got.size(), 200U);
  EXPECT_EQ(got.substr(got.find_first_not_of('a')), "|7|end\n"); // there was room for a longer number
}

TEST_F(DeferredLogTest, MissingAndDamagedRecords) {
  std::vector<std::string> frames;
  for (int i = 0; i < 4; ++i) {
    MICROFMT_DEFER_INFO(logger, "number {}", i);
    frames.push_back(sent);
    sent.clear();
  }
  const auto messages =
      log::deferred_messages::open(bytes(file), reloco::span<log::deferred_entry>(index.data(), index.size()));
  ASSERT_TRUE(messages);
  std::string text;
  microfmt::container_sink<std::string> out(text);
  auto feed = [&](log::deferred_stream &to, const std::string &s) {
    to.feed(microfmt::string_view(s.data(), s.size()), [&](const log::deferred_frame &f) {
      log::deferred_record r;
      ASSERT_TRUE(messages->read(f, r));
      microfmt::format_to(out.as_sink(), "{}+{};", f.missing, r);
    });
  };
  log::deferred_stream stream;
  feed(stream, frames.at(0).substr(5)); // the end of one, as when the host starts late
  EXPECT_EQ(stream.damaged(), 1U);
  feed(stream, frames.at(1));
  feed(stream, std::string(700, 'x') + std::string(3, '\0'));
  EXPECT_EQ(stream.damaged(), 2U);
  feed(stream, frames.at(3));
  EXPECT_EQ(text, "0+number 1;1+number 3;");

  // Whatever is changed in a frame, nothing wrong comes out.
  for (std::size_t i = 0; i + 1 < frames.at(2).size(); ++i) {
    for (int bit = 0; bit < 8; ++bit) {
      std::string bad = frames.at(2);
      bad.at(i) = static_cast<char>(static_cast<unsigned char>(bad.at(i)) ^ (1U << bit));
      log::deferred_stream other;
      int whole = 0;
      other.feed(microfmt::string_view(bad.data(), bad.size()), [&](const log::deferred_frame &) { ++whole; });
      EXPECT_EQ(whole, 0) << i << ' ' << bit;
    }
  }
}

TEST_F(DeferredLogTest, FilesWithoutMessages) {
  EXPECT_EQ(log::deferred_messages::count(bytes("nothing in it")), 0U);
  const auto none = log::deferred_messages::open(bytes("nothing in it"),
                                                 reloco::span<log::deferred_entry>(index.data(), index.size()));
  ASSERT_FALSE(none);
  EXPECT_EQ(none.error(), reloco::error::not_found);
  const auto small = log::deferred_messages::open(bytes(file), reloco::span<log::deferred_entry>(index.data(), 1));
  ASSERT_FALSE(small);
  EXPECT_EQ(small.error(), reloco::error::capacity_exceeded);
}
