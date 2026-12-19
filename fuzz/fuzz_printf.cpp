// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// Runtime printf format strings: `printf_to` and `snprintf` with a format string the fuzzer writes and typed
// arguments, where a mismatch must be an error code, never undefined behaviour.
//
// Input: one byte picking the argument list, one byte picking the snprintf buffer size, then the format string.
// Checks beyond "no crash": `written` is the number of bytes the sink received; an error's offset points at a '%'
// in the format (except `too_many_args`, whose output is complete); snprintf reports the same result and writes a NUL-terminated prefix of printf_to's output.

#include "fuzz_common.hpp"

#include <microfmt/printf.hpp>
#include <microfmt/formatters/floating.hpp>

#include <reloco/array.hpp>

#include <cstdint>

namespace {

template <typename... Args> void print_both(microfmt::string_view fmt, std::size_t cap, const Args &...args) {
  microfmt_fuzz::capped_sink full;
  const microfmt::printf_result r = microfmt::printf_to(full.as_sink(), fmt, args...);
  if (r || r.error == microfmt::printf_errc::too_many_args) {
    // Leftover arguments: the output is complete (documented), so it is counted like a success.
    microfmt_fuzz::check(r.written == full.total(), "written counts the bytes produced");
  } else {
    microfmt_fuzz::check(r.offset < fmt.size(), "an error points inside the format");
    microfmt_fuzz::check(fmt[r.offset] == '%', "an error points at a conversion");
  }

  reloco::array<char, 64> storage{};
  const reloco::span<char> buf = storage.as_span().first(cap);
  const microfmt::printf_result s = microfmt::snprintf(buf, fmt, args...);
  microfmt_fuzz::check(s.error == r.error && s.offset == r.offset, "snprintf fails as printf_to does");
  if (!r) {
    return;
  }
  microfmt_fuzz::check(s.written == r.written, "snprintf reports the full length");
  if (cap == 0) {
    return;
  }
  const std::size_t kept = r.written < cap - 1 ? r.written : cap - 1;
  microfmt_fuzz::check(microfmt::string_view(buf.first(kept)) == full.kept().substr(0, kept),
                       "snprintf keeps a prefix of the output");
  microfmt_fuzz::check(buf[kept] == '\0', "snprintf terminates the text");
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  const std::uint8_t pick = in.byte();
  const std::size_t cap = in.byte() % 65;
  const microfmt::string_view fmt = in.rest();

  const int i = -42;
  const unsigned u = 4000000000U;
  const long long ll = -9000000000000000000LL;
  const unsigned char uc = 255;
  const microfmt::string_view text = "fuzz";
  const char ch = 'z';
  const double real = 6.02214076e23;

  switch (pick % 5) {
  case 0:
    print_both(fmt, cap);
    break;
  case 1:
    print_both(fmt, cap, i, u, ll);
    break;
  case 2:
    print_both(fmt, cap, text, ch, uc);
    break;
  case 3:
    print_both(fmt, cap, real, i, text);
    break;
  default:
    // `*` width and precision from arguments, including negative and huge ones.
    print_both(fmt, cap, static_cast<int>(pick) - 128, 1000000, i, real, text, ch, ll, u);
    break;
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
