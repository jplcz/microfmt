// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/log/logger.hpp>
#include <microfmt/sinks/live_area.hpp>
#include <microfmt/sinks/live_log_sink.hpp>
#include <microfmt/sinks/progress_line.hpp>

#include <reloco/cell.hpp>
#include <reloco/duration.hpp>
#include <reloco/scope.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using reloco::duration;

/** A terminal of a few sequences, which never scrolls. */
struct screen {
  reloco::cell<unsigned> width{20};
  std::vector<std::string> rows{""};
  std::size_t row{0};
  std::size_t column{0};
  std::string escape{};
  std::size_t writes{0};
  bool wrong{false};

  [[nodiscard]] unsigned columns() const noexcept { return width.get(); }
  void write(microfmt::string_view text) noexcept {
    ++writes;
    for (const char c : text) {
      take(c);
    }
  }
  void take(char c) {
    if (!escape.empty()) {
      escape += c;
      if (escape.size() > 2 && c >= '@') {
        run();
        escape.clear();
      }
    } else if (c == '\x1b') {
      escape = c;
    } else if (c == '\n') {
      ++row;
      column = 0;
      if (row == rows.size()) {
        rows.emplace_back();
      }
    } else {
      std::string &r = rows.at(row);
      r.resize(column, ' ');
      r += c; // whatever was behind it is cleared by the end of the line
      ++column;
    }
  }
  void run() {
    const char what = escape.at(escape.size() - 1);
    if (what == 'A') {
      const auto n = std::stoul(escape.substr(2));
      wrong = wrong || n > row;
      row -= n <= row ? n : row;
    } else if (what == 'J') {
      rows.resize(row + 1);
      rows.at(row).resize(column);
    } else if (what == 'K') {
      rows.at(row).resize(column);
    } else if (what != 'm') {
      wrong = true;
    }
  }
  [[nodiscard]] std::string shown() const {
    std::string s;
    for (const std::string &r : rows) {
      s += r + "|";
    }
    return s;
  }
};

constexpr duration always{};

std::string text(microfmt::string_view format, const microfmt::progress_state &s) {
  microfmt::buffer_sink<200> out;
  microfmt::format_to(out.as_sink(), format, s);
  std::string t;
  for (const char c : out.view()) {
    t += c;
  }
  return t;
}

} // namespace

TEST(LiveArea, ChangesLinesInPlace) {
  screen t;
  {
    const microfmt::live_area area(t, always);
    area.set(0, "one {}", 1);
    EXPECT_EQ(t.shown(), "one 1||");
    area.set(1, "two");
    EXPECT_EQ(t.shown(), "one 1|two||");
    area.print("printed {}", 7);
    EXPECT_EQ(t.shown(), "printed 7|one 1|two||");
    area.set(0, "1");
    EXPECT_EQ(t.shown(), "printed 7|1|two||");
    area.clear(1);
    EXPECT_EQ(t.shown(), "printed 7|1||");
    area.set(2, "a\nb\tc"); // a gap stays empty
    EXPECT_EQ(t.shown(), "printed 7|1||a b c||");
    area.set(4, "there is no such line");
    area.finish();
    EXPECT_EQ(t.shown(), "printed 7|1||a b c||");
    area.set(0, "new");
    area.erase();
    EXPECT_EQ(t.shown(), "printed 7|1||a b c||");
    area.set(0, "last");
  }
  EXPECT_EQ(t.shown(), "printed 7|1||a b c|last||");
  EXPECT_FALSE(t.wrong);
}

TEST(LiveArea, TextAboveInPieces) {
  screen t;
  const microfmt::live_area area(t, always);
  area.set(0, "bar");
  const microfmt::sink out = area.as_sink();
  out.write("be");
  EXPECT_EQ(t.shown(), "be|");
  area.set(0, "changed"); // not in the middle of a line
  EXPECT_EQ(t.shown(), "be|");
  out.write("gun\n");
  EXPECT_EQ(t.shown(), "begun|changed||");
  const microfmt::log::live_log_sink above(area);
  const microfmt::log::logger logger("app", above.as_sink());
  logger.info("hello");
  EXPECT_EQ(t.shown(), "begun|INFO  app: hello|changed||");
  out.write("open");
  area.finish();
  EXPECT_EQ(t.shown(), "begun|INFO  app: hello|open|changed||");
  EXPECT_FALSE(t.wrong);
}

TEST(LiveArea, CutsAtTheWidth) {
  screen t;
  t.width.set(8);
  const microfmt::live_area<screen, 2, 16> area(t, always);
  area.set(0, "0123456789");
  EXPECT_EQ(t.shown(), "0123456||");
  area.set(0, "a\xe6\xbc\xa2\xe6\xbc\xa2\xe6\xbc\xa2z"); // 1 + 2 + 2 + 2 columns
  EXPECT_EQ(t.shown(), "a\xe6\xbc\xa2\xe6\xbc\xa2\xe6\xbc\xa2||");
  t.width.set(7); // resized
  area.draw();
  EXPECT_EQ(t.shown(), "a\xe6\xbc\xa2\xe6\xbc\xa2||");
  area.set(1, "{}", microfmt::string_view("0123456789012345678901234567890"));
  t.width.set(40);
  area.draw();
  EXPECT_EQ(t.shown(), "a\xe6\xbc\xa2\xe6\xbc\xa2\xe6\xbc\xa2z|0123456789012345||");
  area.set(0, "\x1b[31m{}\x1b[0m", 12);
  EXPECT_EQ(t.shown(), "12|0123456789012345||");
}

TEST(LiveArea, NoTerminal) {
  screen t;
  t.width.set(0);
  {
    const microfmt::live_area area(t, always);
    area.set(0, "a");
    area.print("p");
    area.set(0, "b");
    EXPECT_EQ(t.shown(), "p||");
  }
  EXPECT_EQ(t.shown(), "p|b||");
}

TEST(LiveArea, DrawsNotTooOften) {
  screen t;
  const microfmt::live_area area(t, duration::from_secs(1000));
  area.set(0, "0");
  for (int i = 1; i < 100; ++i) {
    area.set(0, "{}", i);
  }
  EXPECT_EQ(t.shown(), "0||");
  EXPECT_FALSE(area.due());
  EXPECT_EQ(t.writes, 1U);
  area.draw();
  EXPECT_EQ(t.shown(), "99||");
}

TEST(LiveArea, SeveralThreads) {
  screen t;
  {
    const microfmt::live_area<screen> area(t, always);
    const auto r = reloco::scope([&area](reloco::thread_scope &s) noexcept {
      for (std::size_t n = 0; n < 4; ++n) {
        const auto h = s.spawn([&area, n]() noexcept {
          for (int i = 0; i < 200; ++i) {
            area.set(n, "{}:{}", n, i);
            if (i % 50 == 0) {
              area.print("p{}", n);
            }
          }
        });
        EXPECT_TRUE(h.has_value());
      }
    });
    EXPECT_TRUE(r.has_value());
  }
  EXPECT_FALSE(t.wrong);
  ASSERT_EQ(t.rows.size(), 21U); // 16 printed, 4 lines, and the cursor
  EXPECT_EQ(t.rows.at(16), "0:199");
  EXPECT_EQ(t.rows.at(19), "3:199");
}

TEST(Progress, Text) {
  microfmt::progress_state s;
  s.label = "copy";
  s.value = 3 << 20;
  s.total = 12 << 20;
  s.width = 8;
  s.unit = microfmt::progress_unit::bytes;
  EXPECT_EQ(text("{:a}", s), "copy [##------]  25%  3.0 MiB/12.0 MiB");
  s.per_second = 1 << 20;
  EXPECT_EQ(text("{:a}", s), "copy [##------]  25%  3.0 MiB/12.0 MiB  1.0 MiB/s  9 s left");
  EXPECT_EQ(text("{}", s), "copy ██░░░░░░  25%  3.0 MiB/12.0 MiB  1.0 MiB/s  9 s left");
  s.value = s.total;
  EXPECT_EQ(text("{:a}", s), "copy [########] 100%  12.0 MiB/12.0 MiB  1.0 MiB/s");
  s.total = 0;
  s.unit = microfmt::progress_unit::items;
  s.value = 42;
  s.per_second = 0;
  s.elapsed = duration::from_millis(63'250);
  EXPECT_EQ(text("{:a}", s), "copy |  42  1m 03s");
  EXPECT_EQ(text("{}", s), "copy ⠹  42  1m 03s");
}

TEST(Progress, Meter) {
  microfmt::progress_meter m;
  EXPECT_EQ(m.per_second(), 0U);
  m.update(duration::from_millis(50), 100); // too soon to tell
  EXPECT_EQ(m.per_second(), 0U);
  m.update(duration::from_millis(1000), 100);
  EXPECT_EQ(m.per_second(), 100U);
  m.update(duration::from_millis(2000), 500); // four times as fast: some of it
  EXPECT_EQ(m.per_second(), 175U);
  for (std::uint64_t i = 3; i < 60; ++i) {
    m.update(duration::from_secs(i), 500 + (i - 2) * 400);
  }
  EXPECT_GE(m.per_second(), 395U);
  EXPECT_LE(m.per_second(), 400U);
  m.update(duration::from_secs(100), 0); // begun anew
  EXPECT_EQ(m.per_second(), 0U);
  m.update(duration::from_secs(101), ~std::uint64_t{0});
  EXPECT_GT(m.per_second(), std::uint64_t{1} << 62U);
  m.update(duration::from_secs(200), ~std::uint64_t{0});
  EXPECT_LT(m.per_second(), std::uint64_t{1} << 60U);
}

TEST(Progress, Line) {
  screen t;
  t.width.set(100);
  const microfmt::live_area area(t, always);
  {
    const microfmt::progress_line p(area, 0, "files", 4, microfmt::progress_unit::items, true);
    EXPECT_EQ(t.shown(), "files [--------------------]   0%  0/4||");
    p.advance();
    p.advance(2);
    EXPECT_EQ(p.value(), 3U);
    EXPECT_EQ(t.shown().substr(0, 43), "files [###############-----]  75%  3/4||" + std::string());
    p.set_total(6);
    p.draw();
    EXPECT_EQ(t.shown().substr(0, 38), "files [##########----------]  50%  3/6");
    p.finish();
    p.finish();
    p.advance();
    EXPECT_EQ(t.shown().substr(0, 12), "files: 3 in ");
  }
  EXPECT_EQ(t.rows.size(), 2U);
  {
    const microfmt::progress_line gone(area, 0, "gone");
    EXPECT_EQ(t.rows.size(), 3U);
  }
  EXPECT_EQ(t.rows.size(), 2U);
  EXPECT_FALSE(t.wrong);
}
