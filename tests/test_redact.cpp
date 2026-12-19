// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/redact.hpp>

#include <atomic>
#include <cstdint>
#include <reloco/scope.hpp>
#include <string>

namespace {

template <typename... Args> std::string fmt(microfmt::string_view f, const Args &...args) {
  microfmt::buffer_sink<256> out;
  microfmt::format_to(out.as_sink(), f, args...);
  return std::string(out.view().to_std());
}

// Restores the process-wide policy after each test.
class RedactTest : public ::testing::Test {
protected:
  void SetUp() override { saved_ = microfmt::get_redaction_policy(); }
  void TearDown() override { microfmt::set_redaction_policy(saved_); }

private:
  microfmt::redaction_policy saved_{};
};

} // namespace

TEST_F(RedactTest, MaskIsTheDefault) {
  EXPECT_EQ(microfmt::get_redaction_policy().mode, microfmt::redaction::mask);
  EXPECT_EQ(fmt("login {} ok", microfmt::redact("jane@example.com")), "login *** ok");
  const int pin = 1234;
  EXPECT_EQ(fmt("{}", microfmt::redact(pin)), "***");
}

TEST_F(RedactTest, ProcessWidePolicy) {
  const microfmt::string_view email = "jane@example.com";
  microfmt::set_redaction_policy({microfmt::redaction::show, 4, {}});
  EXPECT_EQ(fmt("{}", microfmt::redact(email)), "jane@example.com");
  const uint32_t word = 0xBEEF;
  EXPECT_EQ(fmt("{:#x}", microfmt::redact(word)), "0xbeef"); // the spec goes to the value's formatter

  microfmt::set_redaction_policy({microfmt::redaction::last, 4, {}});
  EXPECT_EQ(fmt("{}", microfmt::redact(email)), "***.com");
  EXPECT_EQ(fmt("{:#x}", microfmt::redact(word)), "***beef");
  EXPECT_EQ(fmt("{}", microfmt::redact("abcd")), "***"); // no longer than `keep`: its tail would be all of it
  EXPECT_EQ(fmt("{}", microfmt::redact("abcde")), "***bcde");
}

TEST_F(RedactTest, LastNeverSplitsACharacter) {
  // "zaż\xC3\xB3\xC5\x82\xC4\x87" = "zażółć": the last 4 bytes are ł and ć (2 bytes each).
  const microfmt::redaction_policy last4{microfmt::redaction::last, 4, {}};
  EXPECT_EQ(fmt("{}", microfmt::redact("za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87", last4)), "***\xC5\x82\xC4\x87");
  // 5 bytes would start inside ó: its continuation byte is dropped.
  const microfmt::redaction_policy last5{microfmt::redaction::last, 5, {}};
  EXPECT_EQ(fmt("{}", microfmt::redact("za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87", last5)), "***\xC5\x82\xC4\x87");
  // `keep` is capped.
  const microfmt::redaction_policy last99{microfmt::redaction::last, 99, {}};
  EXPECT_EQ(fmt("{}", microfmt::redact("0123456789abcdefXYZ", last99)), "***3456789abcdefXYZ");
}

TEST_F(RedactTest, HashCorrelatesWithoutRevealing) {
  const microfmt::redaction_policy keyed{microfmt::redaction::hash, 0, {0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL}};
  const std::string a = fmt("{}", microfmt::redact("jane@example.com", keyed));
  const std::string b = fmt("{}", microfmt::redact(microfmt::string_view("jane@example.com"), keyed));
  const std::string c = fmt("{}", microfmt::redact("john@example.com", keyed));
  ASSERT_EQ(a.size(), 9U);
  EXPECT_EQ(a.at(0), '#');
  EXPECT_EQ(a, b); // same value, same hash
  EXPECT_NE(a, c);

  // Another key, another hash: guesses hashed under the wrong key do not match.
  const microfmt::redaction_policy other{microfmt::redaction::hash, 0, {1, 2}};
  EXPECT_NE(a, fmt("{}", microfmt::redact("jane@example.com", other)));

  // It hashes the formatted text: 255 and "255" agree, and so do 255 and "ff" under {:x}.
  const int n = 255;
  EXPECT_EQ(fmt("{}", microfmt::redact(n, keyed)), fmt("{}", microfmt::redact("255", keyed)));
  EXPECT_EQ(fmt("{:x}", microfmt::redact(n, keyed)), fmt("{}", microfmt::redact("ff", keyed)));

  // The process-wide key is used too.
  microfmt::set_redaction_policy(keyed);
  EXPECT_EQ(fmt("{}", microfmt::redact("jane@example.com")), a);
}

TEST_F(RedactTest, PolicyChangesWhileFormatting) {
  std::atomic<bool> stop{false};
  auto threads = reloco::scope([&stop](reloco::thread_scope &s) noexcept {
    auto changer = s.spawn([&stop]() noexcept {
      bool flip = false;
      while (!stop.load()) {
        microfmt::set_redaction_policy(
            {flip ? microfmt::redaction::mask : microfmt::redaction::last, 3, {static_cast<uint64_t>(flip), 7}});
        flip = !flip;
      }
    });
    ASSERT_TRUE(changer.has_value());
    for (int i = 0; i < 2000; ++i) {
      const std::string text = fmt("{}", microfmt::redact("secret"));
      EXPECT_TRUE(text == "***" || text == "***ret") << text;
    }
    stop.store(true); // the scope joins the changer once this body returns
  });
  ASSERT_TRUE(threads.has_value());
}
