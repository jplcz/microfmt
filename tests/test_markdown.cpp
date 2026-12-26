// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>
#include <microfmt/markdown.hpp>
#include <microfmt/microfmt.hpp>
#include <utility>

TEST(MarkdownDetailsGuard, ClosesTheBlockOnce) {
  microfmt::buffer_sink<128> out;
  microfmt::md::writer w(out.as_sink());
  {
    microfmt::md::details_guard guard(w, "more", true);
    guard.out().write("body"); // the guard holds w: write through it
  }
  EXPECT_EQ(out.view(), "<details open>\n<summary>more</summary>\n\nbody\n</details>\n\n");
}

TEST(MarkdownDetailsGuard, AMovedGuardClosesOnlyFromItsNewOwner) {
  microfmt::buffer_sink<128> out;
  microfmt::md::writer w(out.as_sink());
  {
    microfmt::md::details_guard first(w, "x");
    microfmt::md::details_guard second(std::move(first));
    second.out().write("b");
  }
  EXPECT_EQ(out.view(), "<details>\n<summary>x</summary>\n\nb\n</details>\n\n");
}
