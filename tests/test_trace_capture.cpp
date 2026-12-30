// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/capture/packet_summary.hpp>
#include <microfmt/capture/pcapng.hpp>
#include <microfmt/sinks/container_sink.hpp>
#include <microfmt/trace/chrome_trace.hpp>

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

namespace capture = microfmt::capture;
namespace trace = microfmt::trace;
using microfmt::log::field;
using reloco::duration;

/** Bytes from hexadecimal digits, spaces ignored. */
std::vector<std::byte> hex(const std::string &text) {
  std::vector<std::byte> out;
  std::string digits;
  for (const char c : text) {
    if (c != ' ') {
      digits += c;
    }
  }
  for (std::size_t i = 0; i + 1 < digits.size(); i += 2) {
    out.push_back(static_cast<std::byte>(std::stoi(digits.substr(i, 2), nullptr, 16)));
  }
  return out;
}
reloco::span<const std::byte> view(const std::vector<std::byte> &v RELOCO_LIFETIMEBOUND) {
  return {v.data(), v.size()};
}

template <typename V> std::string text(const V &v) {
  std::string s;
  microfmt::container_sink<std::string> out(s);
  microfmt::format_to(out.as_sink(), "{}", v);
  return s;
}
std::string ethernet(const std::string &h) {
  const auto bytes = hex(h);
  return text(capture::ethernet_summary(view(bytes)));
}
std::string usb(const std::string &h) {
  const auto bytes = hex(h);
  return text(capture::usb_setup_summary(view(bytes)));
}

const std::string macs = "020000000002 020000000001 ";
const std::string ip4 = "4500 0028 0001 0000 40 06 0000 0a000001 0a000002 ";
const std::string tcp = "1267 0050 00000001 00000002 50 12 0400 0000 0000";

} // namespace

TEST(ChromeTraceTest, WritesEvents) {
  std::string file;
  microfmt::container_sink<std::string> out(file);
  const reloco::instant start = reloco::instant() + duration::from_nanos(1'002'003);
  {
    trace::chrome_trace<> t(out.as_sink());
    t.name_track({1, 7}, "net \"rx\"");
    t.begin(start, {1, 7}, "parse", field("bytes", 12), field("who", "x"));
    t.end(start + duration::from_micros(5), {1, 7});
    t.complete(start, duration::from_nanos(1500), {1, 7}, "send\xFF");
    t.instant(start, {1, 7}, "mark");
    t.counter(start, {1, 0}, "queue", field("used", 3U));
    t.task_switch(start, 2, 0, 9, "net");
    t.task_switch(start, 2, 9, 0, "");
    t.begin(start, {1, 7}, std::string(90, 'n').c_str(), field("long", reloco::string_view("0123456789")));
    {
      const auto s = t.span({1, 8}, "scoped", field("n", 1));
    }
    EXPECT_EQ(t.lost(), 0U);
    t.finish();
  }
  const auto j = nlohmann::json::parse(file);
  ASSERT_EQ(j.size(), 10U);
  EXPECT_EQ(j[0]["ph"], "M");
  EXPECT_EQ(j[0]["args"]["name"], "net \"rx\"");
  EXPECT_EQ(j[1]["ph"], "B");
  EXPECT_NE(file.find("\"ts\":1002.003"), std::string::npos) << file;
  EXPECT_EQ(j[1]["args"]["bytes"], 12);
  EXPECT_EQ(j[1]["args"]["who"], "x");
  EXPECT_NE(file.find("\"dur\":1.500"), std::string::npos) << file;
  EXPECT_EQ(j[3]["name"], "send?");
  EXPECT_EQ(j[5]["args"]["used"], 3);
  EXPECT_EQ(j[6]["tid"], 2);
  EXPECT_EQ(j[6]["name"], "net");
  EXPECT_EQ(j[7]["ph"], "E");
  EXPECT_EQ(j[9]["name"], "scoped");
  EXPECT_EQ(j[9]["ph"], "X");
}

TEST(ChromeTraceTest, CountsWhatDoesNotFit) {
  std::string file;
  microfmt::container_sink<std::string> out(file);
  trace::chrome_trace<64> t(out.as_sink());
  t.finish();
  EXPECT_EQ(file, "[]\n");
  t.begin({}, {}, "a name that is far too long for this buffer of 64 bytes");
  EXPECT_EQ(t.lost(), 1U);
}

TEST(PcapngTest, WritesBlocks) {
  std::string file;
  microfmt::container_sink<std::string> out(file);
  capture::pcapng_writer w(out.as_sink(), "app");
  const auto eth = w.add_interface("eth0", capture::link_type::ethernet);
  EXPECT_EQ(eth, 0U);
  const auto data = hex("0102030405");
  w.packet(eth, duration::from_secs(1) + duration::from_nanos(5), view(data), 60, capture::direction::outbound);
  const auto u32 = [&file](std::size_t at) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
      v |= static_cast<std::uint32_t>(static_cast<unsigned char>(file.at(at + i))) << (8U * i);
    }
    return v;
  };
  // Every block says its length at both ends.
  std::vector<std::uint32_t> types;
  std::size_t at = 0;
  std::size_t last = 0;
  while (at < file.size()) {
    const std::uint32_t size = u32(at + 4);
    ASSERT_EQ(size % 4, 0U);
    ASSERT_LE(at + size, file.size());
    EXPECT_EQ(u32(at + size - 4), size);
    types.push_back(u32(at));
    last = at;
    at += size;
  }
  EXPECT_EQ(types, (std::vector<std::uint32_t>{0x0A0D0D0A, 1, 6}));
  EXPECT_EQ((std::uint64_t{u32(last + 12)} << 32U | u32(last + 16)), 1'000'000'005U);
  EXPECT_EQ(u32(last + 20), 5U);
  EXPECT_EQ(u32(last + 24), 60U);
  EXPECT_EQ(file.substr(last + 28, 5), std::string("\x01\x02\x03\x04\x05"));
}

TEST(PacketSummaryTest, Ethernet) {
  EXPECT_EQ(ethernet(macs + "0800" + ip4 + tcp), "10.0.0.1:4711 > 10.0.0.2:80 TCP [S.] seq 1 ack 2 win 1024 len 0");
  EXPECT_EQ(ethernet(macs + "8100 0005 0806 0001 0800 06 04 0001 020000000001 0a000001 000000000000 0a000002"),
            "vlan 5 arp who has 10.0.0.2? tell 10.0.0.1");
  EXPECT_EQ(ethernet(macs + "0806 0001 0800 06 04 0002 020000000001 0a000001 000000000000 0a000002"),
            "arp 10.0.0.1 is at 02:00:00:00:00:01");
  EXPECT_EQ(ethernet(macs + "88a8 0001 8100 0002 8100 0003 8100 0004 8100 0005 0800"),
            "vlan 1 vlan 2 vlan 3 vlan 4 02:00:00:00:00:01 > 02:00:00:00:00:02 type 0x8100 len 4");
  EXPECT_EQ(ethernet(macs + "88cc 0102"), "02:00:00:00:00:01 > 02:00:00:00:00:02 type 0x88cc len 2");
  EXPECT_EQ(ethernet(macs + "0800 4500 0024 0001 2003 40 11 0000 0a000001 0a000002"),
            "10.0.0.1 > 10.0.0.2 protocol 17 fragment at 24 len 16");
}

TEST(PacketSummaryTest, Ipv6) {
  const std::string from = "fe800000000000000000000000000001";
  const std::string to = "ff020000000000000000000000010002";
  EXPECT_EQ(ethernet(macs + "86dd 60000000 000c 11 01" + from + to + "0222 0223 000c 0000 01020304"),
            "[fe80::1]:546 > [ff02::1:2]:547 UDP len 4");
  // A hop-by-hop header before ICMPv6.
  EXPECT_EQ(ethernet(macs + "86dd 60000000 0010 00 01" + from + to + "3a00 0502 0000 0100 80 00 0000 0007 0009"),
            "fe80::1 > ff02::1:2 ICMPv6 echo request id 7 seq 9");
}

TEST(PacketSummaryTest, NeverReadsBeyondTheEnd) {
  const auto whole = hex(macs + "0800" + ip4 + tcp);
  for (std::size_t n = 0; n < whole.size(); ++n) {
    std::vector<std::byte> part(n); // of its own, so that ASan sees a read beyond its end
    reloco::span<std::byte>(part).first(n).copy_from(view(whole).first(n));
    const std::string s = text(capture::ethernet_summary(view(part)));
    if (n < 50) {
      EXPECT_NE(s.find("[cut short]"), std::string::npos) << n << ": " << s;
    }
  }
}

TEST(PacketSummaryTest, UsbSetup) {
  EXPECT_EQ(usb("80 06 0001 0000 1200"), "GET_DESCRIPTOR device len 18");
  EXPECT_EQ(usb("80 06 0203 0904 ff00"), "GET_DESCRIPTOR string 2 index 0x0409 len 255");
  EXPECT_EQ(usb("00 05 0700 0000 0000"), "SET_ADDRESS 7");
  EXPECT_EQ(usb("02 01 0000 8100 0000"), "CLEAR_FEATURE 0 endpoint 0x81");
  EXPECT_EQ(usb("21 0a 0000 0100 0000"), "class request 0x0a value 0x0000 interface 1");
  EXPECT_EQ(usb("21 0a"), "USB setup [cut short]");
}
