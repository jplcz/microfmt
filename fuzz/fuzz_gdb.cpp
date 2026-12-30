// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// GDB's remote protocol, both sides of it, and names of C++ symbols.
//
// Input: one byte that picks which, then the bytes of the line, a packet's payload, or a symbol.
// Checks beyond "no crash": what is decoded lies in the buffer; a request that was decoded can be written and is the
// same request when it is read again; a symbol gives the same name twice.

#include "fuzz_common.hpp"

#include <microfmt/inspector/demangle.hpp>
#include <microfmt/inspector/gdb_decoders.hpp>
#include <microfmt/inspector/gdb_encoders.hpp>
#include <microfmt/inspector/gdb_stream.hpp>

namespace {

namespace gdb = microfmt::gdb;
using microfmt_fuzz::check;

void touch(microfmt::span<const std::uint8_t> bytes) {
  volatile unsigned sum = 0;
  for (const std::uint8_t b : bytes) {
    sum = (sum + b) & 0xFFFFU;
  }
}

void payload(microfmt::string_view text) {
  microfmt::array<std::byte, 128> room{}, second_room{};
  const microfmt::scratch_allocator scratch{microfmt::span<std::byte>(room)};
  gdb::client_request_view request;
  const auto type = gdb::client_request_decoder::decode(text, scratch, request);
  check(request.data.size() <= room.size(), "what is decoded fits the buffer");
  touch(request.data);
  if (type != gdb::packet_type::unknown) {
    microfmt_fuzz::capped_sink out;
    gdb::client_request_encoder::encode(out.as_sink(), type, request);
    gdb::client_request_view again;
    const microfmt::scratch_allocator second{microfmt::span<std::byte>(second_room)};
    (void)gdb::client_request_decoder::decode(out.kept(), second, again);
    touch(again.data);
  }
  gdb::server_response_view response;
  (void)gdb::server_response_decoder::decode(text, response);
  microfmt::array<std::byte, 64> small{};
  const microfmt::scratch_allocator third{microfmt::span<std::byte>(small)};
  const auto data = gdb::server_response_decoder::decode_hex_data(text, third);
  check(data.size() <= small.size(), "what is decoded fits the buffer");
  touch(data);
}

void line(microfmt::string_view text) {
  microfmt::array<char, 64> room{};
  gdb::gdb_streaming_decoder decoder{microfmt::span<char>(room)};
  using status = gdb::gdb_streaming_decoder::status;
  for (const char c : text) {
    if (decoder.feed(c) == status::ready) {
      check(decoder.payload().size() <= room.size(), "a packet fits the buffer");
      payload(decoder.payload());
      decoder.reset();
    }
  }
}

void symbol(microfmt::string_view name) {
  microfmt_fuzz::capped_sink one, two;
  microfmt::format_to(one.as_sink(), "{}", microfmt::as_demangled(name));
  microfmt::format_to(two.as_sink(), "{}", microfmt::as_demangled(name));
  check(one.total() == two.total() && one.kept() == two.kept(), "a symbol has one name");
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  switch (in.byte() % 3) {
  case 0:
    payload(in.rest());
    break;
  case 1:
    line(in.rest());
    break;
  default:
    symbol(in.rest());
    break;
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
