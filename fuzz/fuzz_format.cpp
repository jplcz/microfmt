// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// Runtime format strings: `format_to(sink, fmt, args...)` with a format string the fuzzer writes.
//
// Input: one byte picking the argument list, then the format string (the rest of the input).
// Checks beyond "no crash": a fixed-size buffer_sink receives exactly a prefix of what a counting sink
// receives (output is the same however it is collected), and formatting the same input twice gives the same text.

#include "fuzz_common.hpp"

#include <microfmt/formatters/floating.hpp>

#include <cstdint>

namespace {

template <typename... Args> void format_both(microfmt::string_view fmt, const Args &...args) {
  microfmt_fuzz::capped_sink full;
  microfmt::format_to(full.as_sink(), fmt, args...);
  microfmt_fuzz::capped_sink again;
  microfmt::format_to(again.as_sink(), fmt, args...);
  microfmt_fuzz::check(full.total() == again.total() && full.kept() == again.kept(), "formatting is deterministic");

  microfmt::buffer_sink<24> small;
  microfmt::format_to(small.as_sink(), fmt, args...);
  const microfmt::string_view prefix = small.view();
  microfmt_fuzz::check(prefix.size() <= full.total(), "a truncated sink holds no more than the full output");
  microfmt_fuzz::check(prefix == full.kept().substr(0, prefix.size()), "a truncated sink holds a prefix of the output");
  microfmt_fuzz::check(prefix.size() == full.total() || prefix.size() == 24, "truncation fills the buffer");
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  const std::uint8_t pick = in.byte();
  const microfmt::string_view fmt = in.rest();

  const std::int64_t negative = -1234567890123LL;
  const std::uint64_t big = 0xfedcba9876543210ULL;
  const std::uint8_t small_int = 200;
  const microfmt::string_view text = "fuzz text";
  const char ch = 'Q';
  const bool flag = true;
  const double real = -3.0625e-7;
  const float single = 1.5e10F;

  switch (pick % 6) {
  case 0:
    format_both(fmt);
    break;
  case 1:
    format_both(fmt, negative, big, small_int);
    break;
  case 2:
    format_both(fmt, text, ch, flag);
    break;
  case 3:
    format_both(fmt, real, single, negative);
    break;
  case 4:
    format_both(fmt, negative, text, real, ch, big, flag, small_int, single);
    break;
  default:
    // Width and precision taken from arguments ({:{}}, {:.{}}): small and huge values.
    format_both(fmt, static_cast<int>(pick), negative, 0, -1, 100000, text, real);
    break;
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
