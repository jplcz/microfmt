// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/log/extended_logger.hpp>
#include <microfmt/log/filter.hpp>
#include <microfmt/log/logger.hpp>
#include <microfmt/log/macros.hpp>
#include <microfmt/log/scope.hpp>
#include <microfmt/log/structured_sink.hpp>
#include <microfmt/log/syslog5424.hpp>
#include <microfmt/sinks/container_sink.hpp>

#include <string>

namespace {

using microfmt::log::level;

struct collecting_tag {};
struct collecting {
  RELOCO_UNSAFE("the tests log from one thread, and read it between records")
  mutable std::string text{};
};

} // namespace

template <> struct microfmt::log::log_sink_traits<collecting_tag> {
  using context_type = collecting;
  static void log(const collecting &ctx, const log_msg &msg) noexcept {
    ctx.text += std::string(msg.logger_name.to_std()) + ":" + std::string(msg.payload.to_std()) + ";";
  }
};

TEST(LogFilterTest, TheMostSpecificRuleWins) {
  const microfmt::log::level_filter<> f;
  EXPECT_EQ(f.level_for("any"), level::info);
  ASSERT_TRUE(f.set(" WARN , net=debug, net.arp = off, usb.*=trace, *.irq=critical, disk"));
  EXPECT_EQ(f.level_for("any"), level::warn);
  EXPECT_EQ(f.level_for(""), level::warn);
  EXPECT_EQ(f.level_for("net"), level::debug);
  EXPECT_EQ(f.level_for("net.tcp"), level::debug);
  EXPECT_EQ(f.level_for("net::tcp"), level::debug);
  EXPECT_EQ(f.level_for("network"), level::warn);
  EXPECT_EQ(f.level_for("net.arp.cache"), level::off);
  EXPECT_EQ(f.level_for("usb"), level::warn);
  EXPECT_EQ(f.level_for("usb.hid"), level::trace);
  EXPECT_EQ(f.level_for("gpio.irq"), level::critical);
  EXPECT_EQ(f.level_for("disk"), level::trace);
  EXPECT_FALSE(f.enabled("net.arp", level::critical));
  EXPECT_TRUE(f.enabled("net", level::debug));
}

TEST(LogFilterTest, AnErrorChangesNothing) {
  const microfmt::log::level_filter<2, 8> f;
  ASSERT_TRUE(f.set("a=debug"));
  EXPECT_EQ(f.set("a=loud").error(), reloco::error::invalid_argument);
  EXPECT_EQ(f.set("=info").error(), reloco::error::invalid_argument);
  EXPECT_EQ(f.set("a,b,c").error(), reloco::error::capacity_exceeded);
  EXPECT_EQ(f.set("123456789").error(), reloco::error::capacity_exceeded);
  EXPECT_EQ(f.level_for("a"), level::debug);
  ASSERT_TRUE(f.set(""));
  EXPECT_EQ(f.level_for("a"), level::info);
}

TEST(LogFilterTest, FiltersRecordsAndSetsLoggers) {
  const microfmt::log::level_filter<> f;
  const collecting out;
  RELOCO_UNSAFE("the logger stays on this thread") {
    const microfmt::log::filtered_log_sink<> filtered(
        f, microfmt::log::sync_log_sink::unsynchronized(collecting_tag{}, out));
    const microfmt::log::logger net("net", filtered.as_sink());
    net.set_level(level::trace);
    net.debug("one");
    ASSERT_TRUE(f.set("net=debug"));
    net.debug("two");
    EXPECT_EQ(out.text, "net:two;");
    f.apply_to(net);
    EXPECT_EQ(net.get_level(), level::debug);
  }
}

namespace {

reloco::optional<microfmt::log::wall_time> fixed_clock() noexcept {
  return microfmt::log::wall_time{1'700'000'000, 120'000'000};
}

microfmt::log::log_msg message(microfmt::string_view text RELOCO_LIFETIMEBOUND) {
  microfmt::log::log_msg m;
  m.logger_name = "net io";
  m.lvl = level::warn;
  m.payload = text;
  m.loc = {};
  return m;
}

} // namespace

TEST(Syslog5424Test, Records) {
  microfmt::log::syslog_identity me;
  reloco::array<char, 600> buffer{};
  auto encode = [&buffer](const microfmt::log::syslog_identity &from, const microfmt::log::log_msg &m,
                          microfmt::log::syslog_framing f) {
    return std::string(microfmt::log::encode_syslog5424(buffer.as_span(), from, m, f).to_std());
  };
  using microfmt::log::syslog_framing;
  EXPECT_EQ(encode(me, message("hi"), syslog_framing::datagram), "<12>1 - - - - net_io - hi");
  me.hostname = "gw";
  me.app = "router";
  me.process = "77";
  me.facility = microfmt::log::syslog_facility::local7;
  me.clock = &fixed_clock;
  const std::string head = "<188>1 2023-11-14T22:13:20.120Z gw router 77 net_io - ";
  EXPECT_EQ(encode(me, message("a\nb"), syslog_framing::datagram), head + "a\nb");
  EXPECT_EQ(encode(me, message("a\nb"), syslog_framing::newline), head + "a b\n");
  EXPECT_EQ(encode(me, message("a\nb"), syslog_framing::octet_counted),
            std::to_string(head.size() + 3) + " " + head + "a\nb");
  microfmt::log::log_msg m = message("x");
  m.loc = reloco::call_location_ref::current();
  const std::string with_site = encode(me, m, syslog_framing::datagram);
  EXPECT_NE(with_site.find(" net_io [src@32473 file=\""), std::string::npos) << with_site;
  EXPECT_NE(with_site.find("\"] x"), std::string::npos) << with_site;
}

TEST(Syslog5424Test, CutsMessagesAtCharacters) {
  const microfmt::log::syslog_identity me;
  const std::string head = "<12>1 - - - - net_io - ";
  std::string text;
  for (int i = 0; i < 100; ++i) {
    text += "ż";
  }
  for (std::size_t room = head.size(); room < head.size() + 8; ++room) {
    reloco::array<char, 600> buffer{};
    const auto got = microfmt::log::encode_syslog5424(buffer.as_span().first(room + 6), me, message(text));
    if (room == head.size()) {
      EXPECT_TRUE(got.empty());
      continue;
    }
    EXPECT_EQ(std::string(got.to_std()), head + text.substr(0, (room - head.size()) / 2 * 2));
  }
}

TEST(Syslog5424Test, AsASink) {
  std::string out;
  microfmt::container_sink<std::string> target(out);
  microfmt::log::syslog_identity me;
  me.sd_id = "";
  microfmt::log::syslog5424_sink<> sink(target.as_sink(), me, microfmt::log::syslog_framing::newline);
  const microfmt::log::local_logger log("m", sink.as_sink());
  log.error("disk {} failed", 2);
  EXPECT_EQ(out, "<11>1 - - - - m - disk 2 failed\n");
}

TEST(LogScopeTest, RecordsCarryTheirScopes) {
  namespace log = microfmt::log;
  std::string text;
  microfmt::container_sink<std::string> target(text);
  log::json_lines_log_sink<> json(target.as_sink());
  const log::local_logger logger("net", json.as_sink());
  const log::scope conn(logger, "conn", log::field("id", 7), log::field("up", true), log::field("peer", "a\"b"));
  const log::scope request(conn, "request", log::field("path", microfmt::string_view("/x")), log::field("n", 3U));
  const log::scope empty(request, "empty");
  request.info("took {} ms", 5);
  EXPECT_NE(text.find("\"msg\":\"took 5 ms\""), std::string::npos) << text;
  EXPECT_NE(text.find("\"scopes\":[{\"scope\":\"conn\",\"id\":7,\"up\":true,\"peer\":\"a\\\"b\"},"
                      "{\"scope\":\"request\",\"path\":\"/x\",\"n\":3}]"),
            std::string::npos)
      << text;
  const std::size_t before = text.size();
  empty.debug("below the logger's level");
  EXPECT_EQ(text.size(), before);
  MICROFMT_LOGGER_WARN(empty, MICROFMT_STRING("compiled {}"), 1);
  EXPECT_NE(text.find("compiled 1"), std::string::npos);
  microfmt::buffer_sink<128> out;
  microfmt::format_to(out.as_sink(), "{}", static_cast<const log::scope_node &>(empty));
  EXPECT_EQ(std::string(out.view().to_std()), "conn{id=7 up=true peer=a\"b}:request{path=/x n=3}:empty");
}

TEST(LogScopeTest, SyslogHasFieldsAsData) {
  namespace log = microfmt::log;
  std::string text;
  microfmt::container_sink<std::string> target(text);
  log::syslog5424_sink<> sink(target.as_sink());
  const log::local_logger logger("m", sink.as_sink());
  const log::scope conn(logger, "conn", log::field("peer", "a\"]"));
  conn.log_loc({}, log::level::info, "x");
  EXPECT_EQ(text, "<14>1 - - - - m [src@32473 conn.peer=\"a\\\"\\]\"] x");
}

TEST(LogScopeTest, LongFieldsEndWithAWholeCharacter) {
  namespace log = microfmt::log;
  std::string text;
  microfmt::container_sink<std::string> target(text);
  log::json_lines_log_sink<> json(target.as_sink());
  const log::local_logger logger("net", json.as_sink());
  const std::string value = std::string(79, 'x') + "\xC3\xB3zzz"; // the character at 79 and 80
  const log::scope s(logger, "s", log::field("v", microfmt::string_view(value.data(), value.size())));
  s.info("m");
  EXPECT_NE(text.find("\"v\":\"" + std::string(79, 'x') + "\"}"), std::string::npos) << text;
}
