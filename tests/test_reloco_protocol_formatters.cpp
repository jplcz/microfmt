// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>
#include <iterator>
#include <microfmt/formatters/reloco_coap.hpp>
#include <microfmt/formatters/reloco_modbus.hpp>
#include <microfmt/formatters/reloco_mqtt.hpp>
#include <microfmt/microfmt.hpp>

#include <cstdint>
#include <string>

namespace {

namespace coap = reloco::coap;
namespace modbus = reloco::modbus;
namespace mqtt = reloco::mqtt;
using reloco::string_view;

template <typename... Args> std::string str(microfmt::string_view f, const Args &...args) {
  std::string s;
  microfmt::format_to(std::back_inserter(s), f, args...);
  return s;
}

TEST(RelocoProtocolFormatTest, CoapMessages) {
  reloco::array<std::byte, 200> room{};
  coap::message_writer w(room.as_span());
  w.begin(coap::type::confirmable, coap::code::get, 7, coap::token::of(0x01020304));
  w.uri_path("/sensors/a\nb");
  w.uri_query("unit=C&n=2");
  auto m = coap::message::parse(w.finish().value());
  ASSERT_TRUE(m);
  EXPECT_EQ(str("{}", *m), "CON GET /sensors/a.b?unit=C&n=2 id=7 token=01020304");

  w.begin(coap::type::non_confirmable, coap::code::post, 8);
  m = coap::message::parse(w.finish(string_view("x").as_bytes()).value());
  ASSERT_TRUE(m);
  EXPECT_EQ(str("{}", *m), "NON POST / id=8 1 byte");

  w.begin(coap::type::acknowledgement, coap::code::content, 7);
  w.content(coap::content_format::text);
  m = coap::message::parse(w.finish(string_view("21.5").as_bytes()).value());
  ASSERT_TRUE(m);
  EXPECT_EQ(str("{}", *m), "ACK 2.05 Content id=7 4 bytes");
  EXPECT_EQ(str("{:p}", *m), "ACK 2.05 Content id=7: \"21.5\"");

  const auto reset = coap::empty_message(coap::type::reset, 9);
  EXPECT_EQ(str("{}", coap::message::parse(reset.as_span()).value()), "RST Empty id=9");
  EXPECT_EQ(str("{}", static_cast<coap::code>(0x9D)), "4.29");
  EXPECT_EQ(str("{}", static_cast<coap::code>(0x1F)), "0.31");
}

std::string answer(std::initializer_list<int> bytes, bool hex = false) {
  reloco::array<std::byte, 32> room{};
  std::size_t n = 0;
  for (const int b : bytes) {
    room[n++] = static_cast<std::byte>(b);
  }
  const auto v = microfmt::modbus_answer(room.as_span().first(n));
  return hex ? str("{:x}", v) : str("{}", v);
}

TEST(RelocoProtocolFormatTest, ModbusRequests) {
  const auto request = [](const modbus::pdu &p) { return str("{}", microfmt::modbus_request(p.bytes())); };
  EXPECT_EQ(request(modbus::read_holding_registers(100, 2)), "read_holding_registers 100 count=2");
  EXPECT_EQ(request(modbus::write_coil(7, true)), "write_single_coil 7 = on");
  EXPECT_EQ(request(modbus::write_coil(7, false)), "write_single_coil 7 = off");
  EXPECT_EQ(request(modbus::write_register(1, 99)), "write_single_register 1 = 99");
  const reloco::array<std::uint16_t, 2> values{11, 22};
  EXPECT_EQ(request(modbus::write_registers(3, values.as_span())), "write_multiple_registers 3 count=2: 11 22");
  EXPECT_EQ(str("{:x}", microfmt::modbus_request(modbus::write_registers(3, values.as_span()).bytes())),
            "write_multiple_registers 0x3 count=2: 0xb 0x16");
  const reloco::array<bool, 9> bits{true, false, true, true, false, false, false, false, true};
  EXPECT_EQ(request(modbus::write_coils(4, bits.as_span())), "write_multiple_coils 4 count=9: 101100001");
  EXPECT_EQ(request(modbus::mask_register(4, 0xFF, 0x100)), "mask_write_register 4 keep=0x00ff set=0x0100");
  EXPECT_EQ(request(modbus::pdu()), "<>");
  const reloco::array<std::byte, 11> both{std::byte{23}, std::byte{0}, std::byte{1}, std::byte{0},
                                          std::byte{2},  std::byte{0}, std::byte{5}, std::byte{0},
                                          std::byte{1},  std::byte{2}, std::byte{0}};
  EXPECT_EQ(str("{}", microfmt::modbus_request(both.as_span())), "read_write_registers <00010002000500010200>")
      << "a byte is missing";
}

TEST(RelocoProtocolFormatTest, ModbusAnswers) {
  EXPECT_EQ(answer({3, 4, 0, 11, 0, 22}), "read_holding_registers: 11 22");
  EXPECT_EQ(answer({3, 4, 0, 11, 0, 22}, true), "read_holding_registers: 0xb 0x16");
  EXPECT_EQ(answer({1, 1, 0x0D}), "read_coils: 10110000");
  EXPECT_EQ(answer({16, 0, 3, 0, 2}), "write_multiple_registers 3 count=2");
  EXPECT_EQ(answer({6, 0, 1, 0, 99}), "write_single_register 1 = 99");
  EXPECT_EQ(answer({0x81, 2}), "read_coils refused: illegal_address");
  EXPECT_EQ(answer({0xAB, 9}), "function_43 refused: exception_9");
  EXPECT_EQ(answer({43, 14, 1}), "function_43 <0e01>");
  EXPECT_EQ(answer({3, 4, 0, 11}), "read_holding_registers <04000b>");
  EXPECT_EQ(answer({3, 3, 0, 11, 1}), "read_holding_registers <03000b01>");
  EXPECT_EQ(answer({3}), "read_holding_registers <>");
}

TEST(RelocoProtocolFormatTest, Mqtt) {
  mqtt::event e;
  e.kind = mqtt::event_kind::message;
  e.topic = "home/door";
  e.qos = mqtt::quality::at_least_once;
  e.id = 3;
  e.retained = true;
  e.data = string_view("open\n").as_bytes();
  EXPECT_EQ(str("{}", e), "message home/door id=3 qos=1 retained 5 bytes");
  EXPECT_EQ(str("{:p}", e), "message home/door id=3 qos=1 retained: \"open.\"");
  const reloco::array<std::byte, 70> zeros{};
  e.data = zeros.as_span();
  EXPECT_EQ(str("{:p}", e), "message home/door id=3 qos=1 retained: <" + std::string(128, '0') + "...>");

  mqtt::event no;
  no.kind = mqtt::event_kind::subscribed;
  no.id = 2;
  no.refused = true;
  no.reason = 0x87;
  no.text = "not allowed";
  EXPECT_EQ(str("{}", no), "subscribed id=2 refused reason=0x87 \"not allowed\"");
  EXPECT_EQ(str("{}", mqtt::event()), "pong");

  mqtt::connect_options o;
  o.client_id = "door-7";
  o.user = "ana";
  o.password = string_view("secret").as_bytes();
  o.will = mqtt::will_message{"home/lost", {}, mqtt::quality::at_most_once, false, 0};
  EXPECT_EQ(str("{}", o), "door-7 user=ana password=*** will=home/lost keep_alive=60 clean");
  EXPECT_EQ(str("{}", mqtt::connect_options()), "(any client id) keep_alive=60 clean");
}

} // namespace
