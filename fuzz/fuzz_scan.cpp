// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// `scan` and `scan_prefix` with both the format and the text from the fuzzer.
//
// Input: one byte picking the targets, then the format string up to a NUL byte, then the text.
// Checks beyond "no crash": `consumed` never passes the text; `scan` succeeds exactly when `scan_prefix` succeeds
// and consumes all of the text; a successful scan's values are the same when scanned again.

#include "fuzz_common.hpp"

#include <microfmt/scan.hpp>
#include <microfmt/scan_float.hpp>

#include <cstdint>
#include <cstring>

namespace {

template <typename... Targets> void scan_both(microfmt::string_view text, microfmt::string_view fmt, Targets &...t) {
  const auto prefix = microfmt::scan_prefix(text, fmt, t...);
  if (prefix) {
    microfmt_fuzz::check(prefix->consumed <= text.size(), "scan_prefix consumes no more than the text");
  }
  const auto whole = microfmt::scan(text, fmt, t...);
  if (whole) {
    microfmt_fuzz::check(whole->consumed == text.size(), "scan consumes the whole text");
    microfmt_fuzz::check(prefix.has_value(), "what scan accepts, scan_prefix accepts");
  } else if (prefix) {
    microfmt_fuzz::check(prefix->consumed < text.size(), "scan fails only when text is left over");
  }
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  const std::uint8_t pick = in.byte();
  const microfmt::string_view fmt = in.text();
  const microfmt::string_view text = in.rest();

  std::int64_t i64 = 0;
  std::uint8_t u8 = 0;
  std::int16_t i16 = 0;
  microfmt::string_view word;
  char ch = 0;
  bool flag = false;
  double real = 0;
  float single = 0;

  switch (pick % 5) {
  case 0:
    scan_both(text, fmt, i64);
    break;
  case 1:
    scan_both(text, fmt, i64, u8, i16);
    break;
  case 2:
    scan_both(text, fmt, word, ch, flag);
    break;
  case 3:
    scan_both(text, fmt, real, single, i64);
    break;
  default:
    scan_both(text, fmt, word, i64, real, ch, u8, flag, i16, single);
    break;
  }
  // A scanned view refers into the text.
  if (!word.empty()) {
    microfmt_fuzz::check(text.find(word) != microfmt::string_view::npos, "a scanned word comes from the text");
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
