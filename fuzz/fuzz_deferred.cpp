// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// The records of log/deferred.hpp, as the host reads them: from a line with noise and with the file of a program.
//
// Input: two bytes for the size of the program's file, the file, then what came over the line.
// Checks beyond "no crash": the index has room for what is found; a record's text and arguments can be printed.

#include "fuzz_common.hpp"

#include <microfmt/log/deferred_decoder.hpp>

#include <vector>

namespace {

namespace log = microfmt::log;
using microfmt_fuzz::check;

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  std::size_t size = in.byte();
  size = size << 8U | in.byte();
  const microfmt::string_view rest = in.rest();
  size = size < rest.size() ? size : rest.size();
  const auto file = rest.substr(0, size).as_bytes();

  std::vector<log::deferred_entry> index(log::deferred_messages::count(file));
  const auto messages = log::deferred_messages::open(file, microfmt::span<log::deferred_entry>(index));
  check(messages.has_value() || messages.error() != reloco::error::capacity_exceeded, "there is room for all of them");
  check(!messages || messages->size() <= index.size(), "there are no more than it said");

  log::deferred_stream stream;
  stream.feed(rest.substr(size), [&](const log::deferred_frame &frame) noexcept {
    log::deferred_record record;
    if (!messages || !messages->read(frame, record)) {
      return;
    }
    check(record.count <= record.arguments.size(), "there is room for the arguments");
    microfmt_fuzz::capped_sink out;
    microfmt::format_to(out.as_sink(), "{} {:l}", record, record);
  });
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
