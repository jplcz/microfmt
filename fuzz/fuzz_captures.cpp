// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// Packets in a line of text (capture/packet_summary.hpp) and translations in a file (i18n/messages.hpp).
//
// Input: one byte that picks which, then the packet or the file.
// Checks beyond "no crash": a summary is short, and in one line; what a file of translations is asked for lies in it.

#include "fuzz_common.hpp"

#include <microfmt/capture/packet_summary.hpp>
#include <microfmt/i18n/messages.hpp>

namespace {

using microfmt_fuzz::check;

template <typename View> void summary(const View &view) {
  microfmt_fuzz::capped_sink out;
  microfmt::format_to(out.as_sink(), "{}", view);
  check(out.total() < 256, "a summary is short");
  for (const char c : out.kept()) {
    check(static_cast<unsigned char>(c) >= 0x20, "a summary is one line of text");
  }
}

void translations(microfmt::span<const std::byte> bytes) {
  const auto file = microfmt::i18n::mo_file::open(bytes);
  if (!file) {
    return;
  }
  const auto all = microfmt::string_view::from_bytes(bytes);
  const auto inside = [&all](microfmt::string_view s) { check(s.size() <= all.size(), "a text lies in the file"); };
  inside(file->header("Language"));
  inside(file->header("Plural-Forms"));
  for (const microfmt::string_view source : {"", "{} files", "Open", "a", "zzz"}) {
    for (unsigned form = 0; form < 7; ++form) {
      if (const auto found = file->find(source, form)) {
        inside(*found);
        microfmt_fuzz::capped_sink out;
        out.append(*found);
        (void)microfmt::i18n::fits(source, *found);
      }
    }
  }
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  const std::uint8_t which = in.byte();
  const auto data = in.rest().as_bytes();
  switch (which % 4) {
  case 0:
    summary(microfmt::capture::ethernet_summary(data));
    break;
  case 1:
    summary(microfmt::capture::ip_summary(data));
    break;
  case 2:
    summary(microfmt::capture::usb_setup_summary(data));
    break;
  default:
    translations(data);
    break;
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
