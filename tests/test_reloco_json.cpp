// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/reloco_json.hpp>
#include <microfmt/inspector/structured.hpp>
#include <microfmt/log/structured_sink.hpp>

#include <reloco/inline_string.hpp>
#include <reloco/inline_vector.hpp>
#include <reloco/optional.hpp>

#include <cstdint>
#include <string>

namespace {

struct net_cfg {
  reloco::inline_string<16> name;
  std::uint16_t mtu = 0;
  reloco::inline_vector<std::uint8_t, 4> vlans;
  reloco::optional<bool> up;
};
RELOCO_JSON_FIELDS(net_cfg, name, mtu, vlans, up)

net_cfg sample() {
  net_cfg c;
  (void)c.name.try_assign("eth0");
  c.mtu = 1500;
  (void)c.vlans.try_push_back(7);
  (void)c.vlans.try_push_back(42);
  return c;
}

template <std::size_t N> std::string str(const microfmt::buffer_sink<N> &b) { return std::string(b.view().to_std()); }

std::string str(reloco::string_view s) { return std::string(s.to_std()); }

// Lowercase hex of CBOR bytes, from reloco's own writer: what cbor_of must produce.
template <typename T> std::string reference_cbor_hex(const T &v) {
  reloco::array<std::byte, 256> buf{};
  auto n = reloco::write_cbor(v, buf.as_span());
  EXPECT_TRUE(n);
  std::string out;
  const reloco::string_view digits("0123456789abcdef");
  for (std::size_t i = 0; i < n.value(); ++i) {
    const auto b = static_cast<std::size_t>(buf[i]);
    out += std::string(1, digits[b >> 4U]) + std::string(1, digits[b & 0xFU]);
  }
  return out;
}

} // namespace

TEST(RelocoJsonFormatterTest, JsonOfDescribedStruct) {
  const net_cfg c = sample();
  microfmt::buffer_sink<256> out;
  microfmt::format_to(out.as_sink(), "cfg={}", microfmt::json_of(c));
  EXPECT_EQ(str(out), R"(cfg={"name":"eth0","mtu":1500,"vlans":[7,42],"up":null})");

  microfmt::buffer_sink<256> indented;
  microfmt::format_to(indented.as_sink(), "{:1}", microfmt::json_of(c.vlans));
  EXPECT_EQ(str(indented), "[\n 7,\n 42\n]");
}

TEST(RelocoJsonFormatterTest, CborOfDescribedStruct) {
  const net_cfg c = sample();
  microfmt::buffer_sink<256> hex;
  microfmt::format_to(hex.as_sink(), "{:x}", microfmt::cbor_of(c));
  EXPECT_EQ(str(hex), reference_cbor_hex(c));

  // Raw bytes, for a binary transport: they decode back to the same value.
  microfmt::buffer_sink<256> raw;
  microfmt::format_to(raw.as_sink(), "{}", microfmt::cbor_of(c));
  auto doc = reloco::json::from_cbor(raw.view().as_bytes());
  ASSERT_TRUE(doc);
  net_cfg back;
  ASSERT_TRUE(doc.value().get_to(back));
  EXPECT_EQ(str(back.name.view()), "eth0");
  EXPECT_EQ(back.mtu, 1500);
  EXPECT_EQ(back.vlans.size(), 2U);
}

TEST(RelocoJsonFormatterTest, JsonValuesAndDataPaths) {
  auto doc = reloco::json::parse(R"({"a":[1,{"b":null}],"s":"x\ny"})");
  ASSERT_TRUE(doc);
  microfmt::buffer_sink<256> out;
  microfmt::format_to(out.as_sink(), "{}", doc.value());
  EXPECT_EQ(str(out), R"({"a":[1,{"b":null}],"s":"x\ny"})");

  microfmt::buffer_sink<256> indented;
  microfmt::format_to(indented.as_sink(), "{:2}", doc.value()["a"]);
  EXPECT_EQ(str(indented), "[\n  1,\n  {\n    \"b\": null\n  }\n]");
  microfmt::buffer_sink<64> missing;
  microfmt::format_to(missing.as_sink(), "{} {}", doc.value()["a"][1]["b"], doc.value()["nope"]["x"]);
  EXPECT_EQ(str(missing), "null null");

  net_cfg c;
  reloco::data_path where;
  EXPECT_FALSE(reloco::read_json(R"({"vlans":[1,2,300]})", c, where));
  microfmt::buffer_sink<64> path;
  microfmt::format_to(path.as_sink(), "at {}", where);
  EXPECT_EQ(str(path), "at /vlans/2");
}

TEST(RelocoJsonFormatterTest, DataTargetsForwardWriterOutput) {
  microfmt::buffer_sink<64> text;
  microfmt::sink_data_target target(text.as_sink());
  reloco::json_writer w(target);
  w.begin_array().value(1).value(reloco::string_view("two")).end_array();
  ASSERT_TRUE(w.finish());
  EXPECT_EQ(str(text), R"([1,"two"])");

  microfmt::buffer_sink<256> hex;
  microfmt::hex_data_target hex_target(hex.as_sink());
  reloco::cbor_writer c(hex_target);
  reloco::array<std::byte, 40> blob{};
  for (std::size_t i = 0; i < blob.size(); ++i) {
    blob[i] = static_cast<std::byte>(i);
  }
  c.bytes(blob.as_span()); // longer than the target's 64-character chunk
  ASSERT_TRUE(c.finish());
  EXPECT_EQ(str(hex), "5828000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627");
}

namespace {

microfmt::log::log_msg record(microfmt::string_view text RELOCO_LIFETIMEBOUND) {
  microfmt::log::log_msg m;
  m.logger_name = "net";
  m.lvl = microfmt::log::level::warn;
  m.payload = text;
  m.time = reloco::instant() + reloco::duration::from_micros(1500);
  return m;
}

} // namespace

TEST(StructuredLogSinkTest, JsonLines) {
  microfmt::buffer_sink<1024> out;
  microfmt::log::json_lines_log_sink<> jsonl(out.as_sink());
  auto sink = jsonl.as_sink();
  sink.log(record("link \"up\""));
  auto m = record("with location");
  m.lvl = microfmt::log::level::err;
  m.logger_name = {};
  m.loc = reloco::call_location_ref(reloco::call_location{"net.cpp", 42});
  sink.log(m);
  m.lvl = microfmt::log::level::off; // never written
  sink.log(m);
  EXPECT_EQ(str(out),
            "{\"t_us\":1500,\"level\":\"warn\",\"logger\":\"net\",\"msg\":\"link \\\"up\\\"\"}\n"
            "{\"t_us\":1500,\"level\":\"error\",\"msg\":\"with location\",\"file\":\"net.cpp\",\"line\":42}\n");
}

TEST(StructuredLogSinkTest, ExtendedRecordsCarryTheirMetadata) {
  microfmt::buffer_sink<512> out;
  microfmt::log::json_lines_log_sink<> jsonl(out.as_sink());
  // The JSON sink writes a plain, single-thread sink, so its extended handle stays on this thread.
  microfmt::log::extended_log_sink sink;
  RELOCO_UNSAFE("the handle is used only on this test's thread") { sink = jsonl.as_extended_sink(); }
  microfmt::log::extended_log_msg m(record("irq"));
  m.meta.pid = 7;
  m.meta.tid = 9;
  sink.log(m);
  m.meta.cpu = 2;
  m.meta.set(microfmt::log::log_flag::can_wait);
  sink.log(m);
  EXPECT_EQ(str(out),
            "{\"t_us\":1500,\"level\":\"warn\",\"logger\":\"net\",\"msg\":\"irq\",\"pid\":7,\"tid\":9}\n"
            "{\"t_us\":1500,\"level\":\"warn\",\"logger\":\"net\",\"msg\":\"irq\",\"pid\":7,\"tid\":9,\"cpu\":2,"
            "\"flags\":1}\n");
}

TEST(StructuredLogSinkTest, LongAndBinaryMessages) {
  microfmt::buffer_sink<2048> out;
  microfmt::log::json_lines_log_sink<128> jsonl(out.as_sink());
  auto sink = jsonl.as_sink();
  // Too long: cut to the longest prefix that fits, on a character boundary (here inside the two-byte e-acute).
  std::string text(200, 'a');
  text.at(60) = '\xc3';
  text.at(61) = '\xa9';
  sink.log(record(microfmt::string_view(text.data(), text.size())));
  const std::string first = str(out);
  ASSERT_FALSE(first.empty());
  EXPECT_LE(first.size(), 128U);
  EXPECT_NE(first.find("\"truncated\":true"), std::string::npos);
  auto parsed = reloco::json::parse(reloco::string_view(reloco::span<const char>(first).first(first.size() - 1)));
  ASSERT_TRUE(parsed);
  const auto msg = parsed.value()["msg"].get<reloco::string_view>();
  ASSERT_TRUE(msg);
  EXPECT_TRUE(msg.value().is_valid_utf8());
  EXPECT_GT(first.size(), 100U); // the buffer is used, not halved

  // Not UTF-8: written as bytes.
  microfmt::buffer_sink<256> bin;
  microfmt::log::json_lines_log_sink<> bin_sink(bin.as_sink());
  bin_sink.as_sink().log(record("\xff\xfe"));
  EXPECT_EQ(str(bin), "{\"t_us\":1500,\"level\":\"warn\",\"logger\":\"net\",\"msg_bytes\":\"__4\"}\n");

  // Not even the fixed fields fit: the record is dropped.
  microfmt::buffer_sink<256> none;
  microfmt::log::json_lines_log_sink<64> tiny(none.as_sink());
  auto big = record("x");
  big.logger_name = "a-logger-name-long-enough-that-nothing-fits-in-sixty-four-bytes";
  tiny.as_sink().log(big);
  EXPECT_TRUE(none.view().empty());
}

TEST(StructuredLogSinkTest, CborRecords) {
  microfmt::buffer_sink<512> out;
  microfmt::log::cbor_log_sink<> cbor(out.as_sink());
  cbor.as_sink().log(record("hi"));
  auto doc = reloco::json::from_cbor(out.view().as_bytes());
  ASSERT_TRUE(doc);
  microfmt::buffer_sink<256> text;
  microfmt::format_to(text.as_sink(), "{}", doc.value());
  EXPECT_EQ(str(text), R"({"t_us":1500,"level":"warn","logger":"net","msg":"hi"})");
}

namespace {

struct thread_gen {
  int n = 0;
};

bool next_thread(thread_gen &g, microfmt::thread_info &out) noexcept {
  if (g.n >= 2) {
    return false;
  }
  ++g.n;
  out.thread_id = static_cast<std::uint64_t>(g.n);
  out.name = g.n == 1 ? "main" : "worker";
  out.state = microfmt::thread_state::sleeping;
  out.stack_size = 8192;
  out.stack_usage = 1000;
  return true;
}

// Extended metadata whose printers print text of every kind.
struct extra_state {
  int step = 0;
};

// Printers that ignore the value and print fixed text of each kind.
template <typename Text> void print_text(const int &, const microfmt::sink &o) noexcept { o.write(Text::value); }
struct ratio_text {
  static constexpr microfmt::string_view value = "1.5";
};
struct ok_text {
  static constexpr microfmt::string_view value = "true";
};
struct escaped_text {
  static constexpr microfmt::string_view value = R"("a\nb")";
};
struct list_text {
  static constexpr microfmt::string_view value = "[1]";
};
struct neg_text {
  static constexpr microfmt::string_view value = "-3";
};

bool next_extra(extra_state &s, microfmt::property_entry &out) noexcept {
  switch (s.step++) {
  case 0:
    out = microfmt::property_entry::with<&print_text<ratio_text>>("ratio", s.step);
    return true;
  case 1:
    out = microfmt::property_entry::with<&print_text<ok_text>>("ok", s.step);
    return true;
  case 2:
    out = microfmt::property_entry::with<&print_text<escaped_text>>("escaped", s.step);
    return true;
  case 3:
    out = microfmt::property_entry::with<&print_text<list_text>>("list", s.step);
    return true;
  case 4:
    out = microfmt::property_entry::with<&print_text<neg_text>>("neg", s.step);
    return true;
  case 5:
    out = microfmt::property_entry{};
    out.key = "missing";
    return true;
  default:
    return false;
  }
}

} // namespace

// A task whose threads and extra metadata come from @p gen and @p extra, which it borrows.
microfmt::task_info make_task(thread_gen &gen RELOCO_LIFETIMEBOUND, extra_state &extra RELOCO_LIFETIMEBOUND) {
  microfmt::task_info task;
  task.team_id = 7;
  task.name = "in\"it";
  task.state = microfmt::task_state::running;
  task.priority = 3;
  task.cpu_ticks = 99;
  task.memory_usage = 4096;
  task.threads = microfmt::thread_source::of<&next_thread>(gen);
  task.extended_metadata = microfmt::metadata_map::of<&next_extra>(extra);
  return task;
}

TEST(InspectorStructuredTest, TaskWithThreadsAsJsonAndCbor) {
  thread_gen gen;
  extra_state extra;
  const microfmt::task_info task = make_task(gen, extra);

  reloco::array<char, 128> scratch{};
  microfmt::buffer_sink<2048> out;
  microfmt::sink_data_target target(out.as_sink());
  reloco::json_writer w(target);
  microfmt::write_task_data(w, task, scratch.as_span());
  ASSERT_TRUE(w.finish());
  const std::string thread = R"("priority":0,"state":"SLEEPING","cpu_ticks":0,"stack_size_bytes":8192,)"
                             R"("stack_usage_bytes":1000})";
  EXPECT_EQ(str(out), R"({"team_id":7,"name":"in\"it","state":"RUNNING","priority":3,"cpu_ticks":99,)"
                      R"("memory_usage":4096,"ratio":1.5,"ok":true,"escaped":"a\nb","list":"[1]","neg":-3,)"
                      R"("missing":null,"threads":[{"thread_id":1,"name":"main",)" +
                          thread + R"(,{"thread_id":2,"name":"worker",)" + thread + "]}");

  // The same through CBOR, from fresh sources: the number that is not an integer stays a string there.
  thread_gen cbor_gen;
  extra_state cbor_extra;
  const microfmt::task_info cbor_task = make_task(cbor_gen, cbor_extra);
  microfmt::buffer_sink<1024> raw;
  microfmt::sink_data_target raw_target(raw.as_sink());
  reloco::cbor_writer c(raw_target);
  microfmt::write_task_data(c, cbor_task, scratch.as_span());
  ASSERT_TRUE(c.finish());
  auto doc = reloco::json::from_cbor(raw.view().as_bytes());
  ASSERT_TRUE(doc);
  EXPECT_EQ(str(doc.value()["ratio"].get<reloco::string_view>().value()), "1.5");
  EXPECT_EQ(doc.value()["neg"].get<int>().value(), -3);
  EXPECT_EQ(str(doc.value()["threads"][1]["name"].get<reloco::string_view>().value()), "worker");
}

TEST(InspectorStructuredTest, ValuesLongerThanScratchAreText) {
  extra_state extra;
  extra.step = 2; // "escaped": "a\nb" printed as 6 characters
  const auto map = microfmt::metadata_map::of<&next_extra>(extra);
  reloco::array<char, 6> scratch{}; // fits the text but leaves no room to decode it
  microfmt::buffer_sink<256> out;
  microfmt::sink_data_target target(out.as_sink());
  reloco::json_writer w(target);
  microfmt::write_metadata_data(w, map, scratch.as_span());
  ASSERT_TRUE(w.finish());
  EXPECT_EQ(str(out), R"({"escaped":"\"a\\nb\"","list":"[1]","neg":-3,"missing":null})");
}
