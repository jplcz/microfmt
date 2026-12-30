// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/trace/ctf_trace.hpp>

#include <reloco/array.hpp>
#include <reloco/duration.hpp>
#include <reloco/instant.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

namespace trace = microfmt::trace;
using microfmt::string_view;

reloco::instant at(std::uint64_t ns) { return reloco::instant() + reloco::duration::from_nanos(ns); }

struct target {
  std::vector<std::string> writes{};
  void write(string_view text) noexcept {
    std::string s;
    for (const char c : text) {
      s += c;
    }
    writes.push_back(s);
  }
};

std::uint64_t number(const std::string &s, std::size_t from, std::size_t size) {
  std::uint64_t v = 0;
  for (std::size_t i = size; i-- != 0;) {
    v = v << 8U | static_cast<unsigned char>(s.at(from + i));
  }
  return v;
}

constexpr trace::ctf_event<std::uint32_t, string_view> received(7, "net_rx", "bytes", "from");
constexpr trace::ctf_event<> tick(8, "tick");
#ifdef RELOCO_ENABLE_FLOAT
using single = float;
using number_type = double;
#else // their bits
using single = std::uint32_t;
using number_type = std::uint64_t;
#endif
constexpr trace::ctf_event<bool, std::int8_t, trace::ctf_hex<std::uint64_t>, single, number_type,
                           microfmt::span<const std::byte>>
    all(9, "all \"kinds\"", "b", "i", "h", "f", "d", "data");

constexpr std::size_t header = 60;

} // namespace

TEST(CtfTrace, Packets) {
  target out;
  {
    trace::ctf_stream stream(out, 3);
    stream.event(at(1000), received, 1514U, string_view("eth0\0x", 6));
    stream.event(at(900), tick); // times do not go back
    stream.event(at(2000), tick);
    stream.flush();
    stream.flush();
    stream.event(at(3000), tick);
  }
  ASSERT_EQ(out.writes.size(), 2U);
  const std::string &p = out.writes.at(0);
  ASSERT_EQ(p.size(), header + 21 + 12 + 12);
  EXPECT_EQ(number(p, 0, 4), 0xC1FC1FC1U);
  EXPECT_EQ(number(p, 8, 8), 1000U);
  EXPECT_EQ(number(p, 16, 8), 2000U);
  EXPECT_EQ(number(p, 24, 8), p.size() * 8);
  EXPECT_EQ(number(p, 32, 8), p.size() * 8);
  EXPECT_EQ(number(p, 40, 8), 0U);
  EXPECT_EQ(number(p, 56, 4), 3U);
  EXPECT_EQ(number(p, header, 4), 7U);
  EXPECT_EQ(number(p, header + 4, 8), 1000U);
  EXPECT_EQ(number(p, header + 12, 4), 1514U);
  EXPECT_EQ(p.substr(header + 16, 5), std::string("eth0\0", 5));
  EXPECT_EQ(number(p, header + 21 + 4, 8), 1000U);
  EXPECT_EQ(number(out.writes.at(1), 40, 8), 1U); // the second packet
  EXPECT_EQ(number(out.writes.at(1), 8, 8), 3000U);
}

TEST(CtfTrace, FullPackets) {
  target out;
  {
    trace::ctf_stream<target, 128> stream(out);
    for (std::uint64_t i = 0; i < 12; ++i) {
      stream.event(at(i), tick); // five in a packet
    }
    const std::string large(100, 'x');
    stream.event(at(20), received, 1U, string_view(large));
    EXPECT_EQ(stream.discarded(), 1U);
    stream.event(at(21), received, 1U, string_view(large).substr(0, 51)); // it just fits
    EXPECT_EQ(stream.discarded(), 1U);
  }
  ASSERT_EQ(out.writes.size(), 4U);
  EXPECT_EQ(out.writes.at(0).size(), header + 60);
  EXPECT_EQ(out.writes.at(1).size(), header + 60);
  EXPECT_EQ(out.writes.at(2).size(), header + 24);
  EXPECT_EQ(out.writes.at(3).size(), 128U);
  EXPECT_EQ(number(out.writes.at(3), 48, 8), 1U);
}

TEST(CtfTrace, Metadata) {
  target out;
  trace::ctf_options o;
  o.epoch_seconds = 1'700'000'000;
  o.host = "a\"b";
  microfmt::buffer_sink<4096> text;
  trace::write_ctf_metadata(text.as_sink(), o, received, tick, all, trace::ctf_sched_switch);
  std::string s;
  for (const char c : text.view()) {
    s += c;
  }
  EXPECT_EQ(s.find("/* CTF 1.8 */\n"), 0U);
  const auto has = [&s](const std::string &what) { return s.find(what) != std::string::npos; };
  EXPECT_TRUE(has("hostname = \"a\\\"b\";"));
  EXPECT_TRUE(has("offset_s = 1700000000;"));
  EXPECT_TRUE(has("event {\n  name = \"net_rx\";\n  id = 7;\n  stream_id = 0;\n  fields := struct {\n"
                  "    integer { size = 32; align = 8; signed = 0; base = 10; } _bytes;\n"
                  "    string { encoding = UTF8; } _from;\n  };\n};\n"));
  EXPECT_TRUE(has("name = \"all \\\"kinds\\\"\";"));
  EXPECT_TRUE(has("base = 16; } _h;"));
  EXPECT_TRUE(has("integer { size = 8; align = 8; base = 16; } _data[__data_length];"));
  EXPECT_TRUE(has("encoding = UTF8; } _prev_comm[16];"));
}

TEST(CtfTrace, AllKinds) {
  target out;
  const reloco::array<std::byte, 3> data{{std::byte{1}, std::byte{2}, std::byte{0xFF}}};
#ifdef RELOCO_ENABLE_FLOAT
  const single f = 1.5F;
  const number_type d = -2.25;
#else
  const single f = 0x3FC00000U;
  const number_type d = 0xC002000000000000U;
#endif
  {
    trace::ctf_stream stream(out);
    stream.event(at(1), all, true, std::int8_t{-2}, trace::ctf_hex<std::uint64_t>{0xABC}, f, d, data.as_span());
    stream.event(at(2), trace::ctf_sched_switch, trace::ctf_task_name{"a task with a long name"}, 5, 0, 1,
                 trace::ctf_task_name{"idle"}, 0, 20);
  }
  const std::string &p = out.writes.at(0);
  std::size_t i = header + 12;
  EXPECT_EQ(number(p, i, 1), 1U);
  EXPECT_EQ(number(p, i + 1, 1), 0xFEU);
  EXPECT_EQ(number(p, i + 2, 8), 0xABCU);
  EXPECT_EQ(number(p, i + 10, 4), 0x3FC00000U);
  EXPECT_EQ(number(p, i + 14, 8), 0xC002000000000000U);
  EXPECT_EQ(number(p, i + 22, 2), 3U);
  EXPECT_EQ(p.substr(i + 24, 3), "\x01\x02\xff");
  i += 27 + 12;
  EXPECT_EQ(p.substr(i, 16), std::string("a task with a l\0", 16));
  EXPECT_EQ(number(p, i + 16, 4), 5U);
  EXPECT_EQ(p.substr(i + 32, 16), std::string("idle\0\0\0\0\0\0\0\0\0\0\0\0", 16));
  EXPECT_EQ(p.size(), i + 56);
}
