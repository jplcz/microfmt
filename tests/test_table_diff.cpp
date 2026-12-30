// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/reloco.hpp>
#include <microfmt/formatters/table.hpp>
#include <microfmt/formatters/text_diff.hpp>

#include <string>
#include <tuple>

namespace {

template <typename... Args> std::string fmt(microfmt::string_view f, const Args &...args) {
  std::string s;
  microfmt::format_to(std::back_inserter(s), f, args...);
  return s;
}

using microfmt::table_column;
using microfmt::text_align;

} // namespace

TEST(TextWidthTest, CountsColumns) {
  EXPECT_EQ(microfmt::text_width("abc"), 3U);
  EXPECT_EQ(microfmt::text_width("zażółć"), 6U);
  EXPECT_EQ(microfmt::text_width("日本"), 4U);
  EXPECT_EQ(microfmt::text_width("e\xCC\x81"), 1U);
  EXPECT_EQ(microfmt::text_width("\x1b[31mred\x1b[0m"), 3U);
  EXPECT_EQ(microfmt::text_width("\x1b]8;;http://a\x1b\\link\x1b]8;;\x07"), 4U);
  EXPECT_EQ(microfmt::text_width("\xFF"), 1U);
  microfmt::width_sink w; // a character in two pieces
  w.write("\xE6\x97");
  w.write("\xA5");
  EXPECT_EQ(w.width(), 2U);
}

TEST(TableTest, FitsColumnsToTheirCells) {
  using percent = reloco::fixed_point<std::int32_t, 8>;
  using row = std::tuple<const char *, int, percent>;
  const reloco::array<row, 2> rows{{row{"idle", 0, percent::from_raw(24950)}, // 97.46
                                    row{"net-worker", 12, percent::from_raw(640)}}};
  const reloco::array<table_column, 3> columns{
      {{"task"}, {"prio", text_align::right}, {"cpu", text_align::right, 0, ".1f"}}};
  EXPECT_EQ(fmt("{}", microfmt::table(columns, rows.as_span())), "+------------+------+------+\n"
                                                                 "| task       | prio |  cpu |\n"
                                                                 "+------------+------+------+\n"
                                                                 "| idle       |    0 | 97.5 |\n"
                                                                 "| net-worker |   12 |  2.5 |\n"
                                                                 "+------------+------+------+\n");
  EXPECT_EQ(fmt("{:p}", microfmt::table(columns, rows.as_span())), "task        prio   cpu\n"
                                                                   "idle           0  97.5\n"
                                                                   "net-worker    12   2.5\n");
  EXPECT_EQ(fmt("{:pn}", microfmt::table(columns, rows.as_span())), "idle         0  97.5\n"
                                                                    "net-worker  12   2.5\n");
}

TEST(TableTest, OtherStyles) {
  const reloco::array<microfmt::string_view, 2> rows{{"a|b", "日本"}};
  const auto cell = [](const microfmt::string_view &row, std::size_t column, const microfmt::sink &out) noexcept {
    column == 0 ? out.write(row) : microfmt::format_to(out, "{}", row.size());
  };
  const reloco::array<table_column, 2> columns{{{"k"}, {"n", text_align::center}}};
  EXPECT_EQ(fmt("{:u}", microfmt::table(columns, rows.as_span(), cell)), "┌──────┬───┐\n"
                                                                         "│ k    │ n │\n"
                                                                         "├──────┼───┤\n"
                                                                         "│ a|b  │ 3 │\n"
                                                                         "│ 日本 │ 6 │\n"
                                                                         "└──────┴───┘\n");
  EXPECT_EQ(fmt("{:m}", microfmt::table(columns, rows.as_span(), cell)), "| k    |  n  |\n"
                                                                         "|------|:---:|\n"
                                                                         "| a\\|b  |  3  |\n"
                                                                         "| 日本 |  6  |\n");
}

TEST(TableTest, CutsLongCellsAndKeepsRowsTogether) {
  using row = std::tuple<const char *>;
  const reloco::array<row, 4> rows{{row{"abcdefgh"}, row{"日本語x"}, row{"a\nb"}, row{"\x1b[31mlong red\x1b[0m"}}};
  const reloco::array<table_column, 1> columns{{{"", text_align::left, 4}}};
  EXPECT_EQ(fmt("{:un}", microfmt::table(columns, rows.as_span())), "┌──────┐\n"
                                                                    "│ abc… │\n"
                                                                    "│ 日…  │\n"
                                                                    "│ a b  │\n"
                                                                    "│ \x1b[31mlon\x1b[0m… │\n"
                                                                    "└──────┘\n");
  EXPECT_EQ(fmt("{}", microfmt::table(columns, rows.as_span().first(0))), "+--+\n|  |\n+--+\n+--+\n");
}

TEST(TextDiffTest, UnifiedLikeDiff) {
  reloco::array<std::uint32_t, 512> work{};
  const auto d = microfmt::text_diff::compute("a\nb\nc\nd\ne\nf\ng\nh\ni\nj\nk\n",
                                              "a\nb\nc\nd\nE\nf\ng\nh\ni\nj\nk\nl\n", work.as_span());
  ASSERT_TRUE(d);
  EXPECT_TRUE(d->minimal());
  EXPECT_EQ(d->removed(), 1U);
  EXPECT_EQ(d->added(), 2U);
  EXPECT_EQ(fmt("{}", *d), "@@ -2,10 +2,11 @@\n b\n c\n d\n-e\n+E\n f\n g\n h\n i\n j\n k\n+l\n");
  EXPECT_EQ(fmt("{:1}", *d), "@@ -4,3 +4,3 @@\n d\n-e\n+E\n f\n@@ -11 +11,2 @@\n k\n+l\n");
  EXPECT_EQ(fmt("{:0}", *d), "@@ -5 +5 @@\n-e\n+E\n@@ -11,0 +12 @@\n+l\n");
}

TEST(TextDiffTest, EdgesOfFiles) {
  reloco::array<std::uint32_t, 128> work{};
  auto diff = [&work](microfmt::string_view a, microfmt::string_view b) {
    const auto d = microfmt::text_diff::compute(a, b, work.as_span());
    return d ? fmt("{}", *d) : std::string("error");
  };
  EXPECT_EQ(diff("", ""), "");
  EXPECT_EQ(diff("x\n", "x\n"), "");
  EXPECT_EQ(diff("", "x\n"), "@@ -0,0 +1 @@\n+x\n");
  EXPECT_EQ(diff("x\n", ""), "@@ -1 +0,0 @@\n-x\n");
  EXPECT_EQ(diff("x\ny", "x\ny\n"), "@@ -1,2 +1,2 @@\n x\n-y\n\\ No newline at end of file\n+y\n");
}

TEST(TextDiffTest, SideBySide) {
  reloco::array<std::uint32_t, 128> work{};
  const auto d = microfmt::text_diff::compute("one\ntwo\nthree\n", "one\n2\n3\nx\n", work.as_span());
  ASSERT_TRUE(d);
  EXPECT_EQ(fmt("{:s5}", *d), "one     one\ntwo   | 2\nthree | 3\n      > x\n");
}

// Every edit script must rebuild the new text from the old one, and be as short as the dynamic program finds.
TEST(TextDiffTest, AgreesWithTheTable) {
  std::uint32_t seed = 12345;
  auto next = [&seed](std::uint32_t n) {
    seed = seed * 1103515245U + 12345U;
    return (seed >> 16U) % n;
  };
  reloco::array<std::uint32_t, 4096> work{};
  for (int round = 0; round < 2000; ++round) {
    std::string a;
    std::string b;
    for (std::uint32_t i = next(14); i != 0; --i) {
      a += static_cast<char>('a' + next(3));
      a += '\n';
    }
    for (std::uint32_t i = next(14); i != 0; --i) {
      b += static_cast<char>('a' + next(3));
      b += '\n';
    }
    const std::size_t n = a.size() / 2;
    const std::size_t m = b.size() / 2;
    reloco::array<reloco::array<std::size_t, 16>, 16> lcs{};
    for (std::size_t i = n; i-- > 0;) {
      for (std::size_t j = m; j-- > 0;) {
        lcs[i][j] = a.at(2 * i) == b.at(2 * j) ? lcs[i + 1][j + 1] + 1 : std::max(lcs[i + 1][j], lcs[i][j + 1]);
      }
    }
    for (const std::size_t room : {std::size_t{4096}, n + m + 3, n + m + 12}) {
      const auto d = microfmt::text_diff::compute(a, b, work.as_span().first(room));
      ASSERT_TRUE(d);
      if (d->minimal()) {
        ASSERT_EQ(d->removed() + d->added(), n + m - 2 * lcs[0][0]) << a << "--\n" << b;
      } else {
        ASSERT_NE(room, 4096U);
      }
      std::string rebuilt;
      microfmt::text_diff::position p{};
      for (; !d->at_end(p); p = d->next(p)) {
        if (d->at(p) == microfmt::text_diff::change::added) {
          rebuilt += std::string(d->new_line(p.after).to_std());
        } else if (d->at(p) == microfmt::text_diff::change::none) {
          ASSERT_EQ(d->old_line(p.before), d->new_line(p.after));
          rebuilt += std::string(d->old_line(p.before).to_std());
        }
      }
      ASSERT_EQ(rebuilt, b);
    }
  }
}

TEST(TextDiffTest, ReportsTooLittleMemory) {
  reloco::array<std::uint32_t, 4> work{};
  const auto d = microfmt::text_diff::compute("a\nb\nc\n", "a\nb\n", work.as_span());
  ASSERT_FALSE(d);
  EXPECT_EQ(d.error(), reloco::error::capacity_exceeded);
}

TEST(TextDiffTest, WithinALine) {
  EXPECT_EQ(fmt("{}", microfmt::inline_diff("retry=3 ms", "retry=5 ms")), "retry=[-3-]{+5+} ms");
  EXPECT_EQ(fmt("{}", microfmt::inline_diff("same", "same")), "same");
  EXPECT_EQ(fmt("{}", microfmt::inline_diff("aa", "aaa")), "aa{+a+}");
  EXPECT_EQ(fmt("{}", microfmt::inline_diff("ó", "ñ")), "[-ó-]{+ñ+}"); // no half characters
  EXPECT_EQ(fmt("{:c}", microfmt::inline_diff("a1", "a2")), "a\x1b[31m1\x1b[0m\x1b[32m2\x1b[0m");
  reloco::array<char, 64> work{};
  EXPECT_EQ(fmt("{}", microfmt::value_diff(1024, 1000, work.as_span())), "10[-24-]{+00+}");
}
