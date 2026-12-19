// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// Number parsing, `parse<T>`, differential against `std::from_chars`.
//
// Input: one byte picking the type, one picking the radix (2..36) and options, then the text.
// Checks beyond "no crash":
//  * integers: with no prefix or separator, `parse` accepts exactly what `std::from_chars` accepts in full (after an
//    allowed leading '+'), with the same value.
//  * floats (decimal, no specials): an accepted text is accepted by `std::from_chars` with the same bits, except an
//    underflow, which parse rounds to zero or a subnormal (as Rust does) and from_chars reports as out of range.

#include "fuzz_common.hpp"

#include <microfmt/parsing/number_parse.hpp>
#include <microfmt/parsing/number_parse_float.hpp>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <system_error>

namespace {

template <typename T> void check_int(microfmt::string_view text, std::uint8_t radix, bool allow_plus) {
  microfmt::integer_options opts;
  opts.radix = radix;
  opts.allow_plus = allow_plus;
  const auto ours = microfmt::parse<T>(text, opts);

  // std::from_chars takes no '+'; strip one where parse allows it (and only before a digit, not a sign).
  microfmt::string_view ref = text;
  bool plus = false;
  if (allow_plus && !ref.empty() && ref.front() == '+' && (ref.size() == 1 || ref[1] != '-')) {
    ref = ref.substr(1);
    plus = true;
  }
  T theirs{};
  const char *first = ref.data();
  const char *last = first;
  RELOCO_UNSAFE("ref views size() readable bytes") { last = first + ref.size(); }
  const std::from_chars_result fc = std::from_chars(first, last, theirs, radix);
  const bool full = fc.ec == std::errc{} && fc.ptr == last && !(plus && ref.empty());

  if (ours) {
    microfmt_fuzz::check(full, "parse accepts only what from_chars accepts");
    microfmt_fuzz::check(*ours == theirs, "parse gives from_chars's value");
  } else if (full) {
    // "-0" for an unsigned type is the one spelling from_chars rejects; nothing parse rejects may parse in full.
    microfmt_fuzz::check(false, "parse accepts what from_chars accepts");
  }
}

template <typename T> void check_float(microfmt::string_view text) {
  microfmt::float_options opts;
  opts.allow_plus = false; // std::from_chars takes no '+'
  const auto ours = microfmt::parse<T>(text, opts);
  if (!ours) {
    return;
  }
  T theirs{};
  const char *first = text.data();
  const char *last = first;
  RELOCO_UNSAFE("text views size() readable bytes") { last = first + text.size(); }
  const std::from_chars_result fc = std::from_chars(first, last, theirs);
  microfmt_fuzz::check(fc.ptr == last, "from_chars reads the whole of a parsed float");
  if (fc.ec == std::errc::result_out_of_range) {
    // Underflow: parse rounds to zero or a subnormal (Rust does too); from_chars reports it instead.
    // Overflow is an error for parse by default, so it never gets here.
    microfmt_fuzz::check(std::fabs(*ours) < std::numeric_limits<T>::min(), "only an underflow is out of range");
    return;
  }
  microfmt_fuzz::check(fc.ec == std::errc{}, "a parsed float parses with from_chars");
  microfmt_fuzz::check(std::memcmp(&*ours, &theirs, sizeof(T)) == 0, "the same float as from_chars");
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  const std::uint8_t pick = in.byte();
  const std::uint8_t options = in.byte();
  const auto radix = static_cast<std::uint8_t>(2 + options % 35);
  const bool allow_plus = (options & 0x80) != 0;
  const microfmt::string_view text = in.rest();
  if (text.size() > 256) {
    return; // longer texts only repeat digits
  }

  switch (pick % 10) {
  case 0:
    check_int<std::int8_t>(text, radix, allow_plus);
    break;
  case 1:
    check_int<std::uint8_t>(text, radix, allow_plus);
    break;
  case 2:
    check_int<std::int16_t>(text, radix, allow_plus);
    break;
  case 3:
    check_int<std::uint16_t>(text, radix, allow_plus);
    break;
  case 4:
    check_int<std::int32_t>(text, radix, allow_plus);
    break;
  case 5:
    check_int<std::uint32_t>(text, radix, allow_plus);
    break;
  case 6:
    check_int<std::int64_t>(text, radix, allow_plus);
    break;
  case 7:
    check_int<std::uint64_t>(text, radix, allow_plus);
    break;
  case 8:
    check_float<double>(text);
    break;
  default:
    check_float<float>(text);
    break;
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
