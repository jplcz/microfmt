// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/i18n/messages.hpp>
#include <microfmt/sinks/container_sink.hpp>

#include <string>
#include <utility>
#include <vector>

namespace {

namespace i18n = microfmt::i18n;

constexpr reloco::array<i18n::message, 3> s_polish{{
    i18n::translated("Cannot open {}: {}", "{1}: nie można otworzyć {0}"),
    i18n::translated_plural("{} file", "{} files", "{} plik", "{} pliki", "{} plików"),
    i18n::translated("bad {}", "zły {:x}"),
}};
static_assert(i18n::all_fit(s_polish.as_span().first(2)));
static_assert(!i18n::all_fit(s_polish.as_span()));
static_assert(i18n::fits("{} {:x}", "{1:x}"));
static_assert(!i18n::fits("{}", "{1}"));
static_assert(!i18n::fits("{a}", "{b}"));
static_assert(i18n::fits("{a} {{x}}", "{{y}} {a}"));

template <typename F> std::string print(const F &f) {
  std::string s;
  microfmt::container_sink<std::string> out(s);
  f(out.as_sink());
  return s;
}
template <typename C> std::string files(const C &catalog, unsigned n) {
  return print([&](const microfmt::sink &out) {
    i18n::translate_plural_to(out, catalog, n, MICROFMT_PLURAL("{} file", "{} files"), n);
  });
}

/** A `.mo` file of sorted pairs. */
std::string mo(const std::vector<std::pair<std::string, std::string>> &entries, bool big = false) {
  std::string out;
  auto u32 = [&out, big](std::size_t v) {
    for (unsigned i = 0; i < 4; ++i) {
      out += static_cast<char>(v >> (8U * (big ? 3 - i : i)) & 0xFFU);
    }
  };
  const std::size_t n = entries.size();
  u32(0x950412DE);
  u32(0);
  u32(n);
  u32(28);
  u32(28 + n * 8);
  u32(0);
  u32(28 + n * 16);
  std::size_t at = 28 + n * 16;
  for (const auto &e : entries) {
    u32(e.first.size());
    u32(at);
    at += e.first.size() + 1;
  }
  for (const auto &e : entries) {
    u32(e.second.size());
    u32(at);
    at += e.second.size() + 1;
  }
  for (const auto &e : entries) {
    out += e.first + '\0';
  }
  for (const auto &e : entries) {
    out += e.second + '\0';
  }
  return out;
}
reloco::span<const std::byte> bytes(const std::string &s) {
  return reloco::span<const char>(s.data(), s.size()).as_bytes();
}
const std::vector<std::pair<std::string, std::string>> entries{
    {"", "Project-Id-Version: x\nLanguage: pl_PL\n"},
    {"Cannot open {}: {}", "{1}: nie można otworzyć {0}"},
    {"bad {}", "zły {:x} {7}"},
    {std::string("{} file\0{} files", 16), std::string("{} plik\0{} pliki\0{} plików", 28)},
};

} // namespace

TEST(I18nTest, TableOfMessages) {
  const i18n::message_table polish(s_polish.as_span(), i18n::plural_rule_for("pl"));
  EXPECT_EQ(print([&](const microfmt::sink &out) {
              i18n::translate_to(out, polish, MICROFMT_STRING("Cannot open {}: {}"), "a.txt", 5);
            }),
            "5: nie można otworzyć a.txt");
  EXPECT_EQ(files(polish, 1), "1 plik");
  EXPECT_EQ(files(polish, 22), "22 pliki");
  EXPECT_EQ(files(polish, 12), "12 plików");
  // Not there, and one that does not fit: the source text.
  EXPECT_EQ(print([&](const microfmt::sink &out) { i18n::translate_to(out, polish, MICROFMT_STRING("Save {}"), 1); }),
            "Save 1");
  EXPECT_EQ(print([&](const microfmt::sink &out) { i18n::translate_to(out, polish, MICROFMT_STRING("bad {}"), 17); }),
            "bad 17");
  const i18n::message_table none({});
  EXPECT_EQ(files(none, 1), "1 file");
  EXPECT_EQ(files(none, 2), "2 files");
}

TEST(I18nTest, PluralRules) {
  const auto rule = [](reloco::string_view language, std::uint64_t n) { return i18n::plural_rule_for(language)(n); };
  EXPECT_EQ(rule("en", 0), 1U);
  EXPECT_EQ(rule("fr_FR", 0), 0U);
  EXPECT_EQ(rule("pt-BR", 0), 0U);
  EXPECT_EQ(rule("pt_PT", 0), 1U);
  EXPECT_EQ(rule("ja", 5), 0U);
  EXPECT_EQ(rule("ru", 21), 0U);
  EXPECT_EQ(rule("ru", 11), 2U);
  EXPECT_EQ(rule("pl", 21), 2U);
  EXPECT_EQ(rule("cs", 3), 1U);
  EXPECT_EQ(rule("ar", 103), 3U);
  EXPECT_EQ(rule("ar", 100), 5U);
  EXPECT_EQ(rule("ar", 11), 4U);
  EXPECT_EQ(rule("sl", 104), 2U);
  EXPECT_EQ(rule("xx", 1), 0U);
}

TEST(I18nTest, MoFile) {
  for (const bool big : {false, true}) {
    const std::string file = mo(entries, big);
    const auto polish = i18n::mo_file::open(bytes(file));
    ASSERT_TRUE(polish);
    EXPECT_EQ(polish->header("Language"), "pl_PL");
    EXPECT_EQ(polish->header("Nothing"), "");
    EXPECT_EQ(files(*polish, 1), "1 plik");
    EXPECT_EQ(files(*polish, 3), "3 pliki");
    EXPECT_EQ(files(*polish, 5), "5 plików");
    EXPECT_EQ(print([&](const microfmt::sink &out) {
                i18n::translate_to(out, *polish, MICROFMT_STRING("Cannot open {}: {}"), "a", "b");
              }),
              "b: nie można otworzyć a");
    EXPECT_EQ(print([&](const microfmt::sink &out) { i18n::translate_to(out, *polish, MICROFMT_STRING("bad {}"), 1); }),
              "bad 1");
    EXPECT_FALSE(polish->find("Cannot", 0));
    EXPECT_FALSE(polish->find("{} file", 3));
  }
}

TEST(I18nTest, DamagedMoFilesDoNoHarm) {
  const std::string file = mo(entries);
  for (std::size_t n = 0; n < file.size(); ++n) {
    const std::string cut = file.substr(0, n);
    if (const auto f = i18n::mo_file::open(bytes(cut))) {
      (void)files(*f, 5);
    }
  }
  for (std::size_t i = 0; i < 28 + entries.size() * 16; ++i) {
    for (const char c : {'\0', '\x7F', '\xFF'}) {
      std::string bad = file;
      bad.at(i) = c;
      if (const auto f = i18n::mo_file::open(bytes(bad))) {
        (void)files(*f, 5);
        (void)f->find("bad {}", 0);
      }
    }
  }
  EXPECT_FALSE(i18n::mo_file::open(bytes("not a file with translations, not at all")));
}
