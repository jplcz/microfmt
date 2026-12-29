// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// Encrypted logs, `log_opener`, with damaged files.
//
// Input: instructions that make a file of good batches, pieces of them, changed bytes and other bytes, one after the
// other. Checks beyond "no crash": what comes out is one of the texts that were sealed, with its number, and the reader
// ends at the end of the file.

#include "fuzz_common.hpp"

#include <microfmt/log/log_sealing.hpp>

#include <reloco/array.hpp>
#include <reloco/span.hpp>

#include <cstddef>
#include <cstdint>

namespace {

namespace log = microfmt::log;
using sealer = log::log_sealer<>;

constexpr std::size_t content = 8;
constexpr std::size_t batch_size = sealer::front + content + sealer::back;
constexpr std::size_t batches = 6; // of two starts

struct made {
  reloco::array<std::byte, 32> secret{};
  reloco::array<reloco::array<std::byte, batch_size>, batches> file{};

  made() {
    secret[0] = std::byte{77};
    reloco::x25519 me(secret);
    const auto pub = me.public_key();
    microfmt_fuzz::check(pub.has_value(), "no public key");
    for (std::size_t start = 0; start < 2; ++start) {
      reloco::array<std::byte, 32> random{};
      random[1] = static_cast<std::byte>(start + 1);
      sealer s(*pub, random);
      for (std::size_t i = 0; i < batches / 2; ++i) {
        const auto b = file[start * batches / 2 + i].as_span();
        for (std::byte &c : b.subspan(sealer::front, content)) {
          c = static_cast<std::byte>('a' + i);
        }
        microfmt_fuzz::check(s.seal(b).has_value(), "seal failed");
      }
    }
  }
};

void run(microfmt::string_view data) {
  static const made good;
  reloco::array<std::byte, 4096> file{};
  std::size_t used = 0;
  microfmt_fuzz::input in(data);
  while (!in.empty() && used < file.size()) {
    const std::uint8_t what = in.byte();
    if (what < 128) { // a batch, whole or a part of it, perhaps with a changed byte
      const auto from = good.file[what % batches].as_span();
      const std::size_t begin = (what & 16) != 0 ? in.byte() % from.size() : 0;
      std::size_t n = from.size() - begin;
      n = (what & 32) != 0 ? in.byte() % (n + 1) : n;
      n = n < file.size() - used ? n : file.size() - used;
      const auto to = file.as_span().subspan(used, n);
      to.copy_from(from.subspan(begin, n));
      if ((what & 64) != 0 && n != 0) {
        to[in.byte() % n] ^= static_cast<std::byte>(in.byte());
      }
      used += n;
    } else {
      file[used++] = static_cast<std::byte>(in.byte());
    }
  }

  log::log_opener<> opener(good.secret);
  reloco::array<std::byte, 4096> room{};
  std::size_t at = 0;
  while (const auto b = opener.next(file.as_span().first(used), at, room.as_span())) {
    microfmt_fuzz::check(b->number < batches / 2 && b->content.size() == content, "not one of ours");
    for (const std::byte c : b->content) {
      microfmt_fuzz::check(c == static_cast<std::byte>('a' + b->number), "changed text");
    }
  }
  microfmt_fuzz::check(at == used, "did not come to the end");
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
