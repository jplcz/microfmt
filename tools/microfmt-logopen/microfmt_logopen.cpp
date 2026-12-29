// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// microfmt-logopen KEY LOG...: prints logs that microfmt/log/log_sealing.hpp encrypted, with what is packed in them
// unpacked. microfmt-logopen --new-key: makes a key for that.

#include <microfmt/log/log_sealing.hpp>
#include <microfmt/sinks/stdio.hpp>
#include <reloco/array.hpp>
#include <reloco/c_file.hpp>
#include <reloco/error_std.hpp>
#include <reloco/hex.hpp>
#include <reloco/inflate.hpp>
#include <reloco/key_exchange.hpp>
#include <reloco/lz4.hpp>
#include <reloco/posix/entropy.hpp>
#include <reloco/secure_wipe.hpp>
#include <reloco/span.hpp>
#include <reloco/string.hpp>
#include <reloco/vector.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace {

namespace log = microfmt::log;
using bytes = reloco::vector<std::byte>;
using key_bytes = reloco::array<std::byte, 32>;
using hex_key = reloco::array<char, 64>;

constexpr std::size_t most_unpacked = std::size_t{1} << 30U;

microfmt::sink errors() { return microfmt::stderr_sink(); }

void warn_without_library() {
#if !defined(RELOCO_CRYPTO_OPENSSL)
  microfmt::println(errors(), "microfmt-logopen: warning: built without a crypto library (see the CMake option\n"
                              "JPLCZ_MICROFMT_TOOLS_USE_OPENSSL): not meant for security");
#endif
}

reloco::result<bytes> read_file(microfmt::string_view path) {
  const auto name = reloco::string::try_create(path);
  if (!name) {
    return reloco::unexpected(name.error());
  }
  const auto file = reloco::owned_c_file::open(*name, reloco::c_file_mode::read);
  if (!file) {
    return reloco::unexpected(file.error());
  }
  bytes out;
  if (const auto r = file->borrow().read_to_end(out); !r) {
    return reloco::unexpected(r.error());
  }
  return out;
}

int new_key() {
#if RELOCO_HAS_POSIX_OS
  warn_without_library();
  key_bytes secret{};
  if (!reloco::posix::fill_random(secret.as_span())) {
    microfmt::println(errors(), "microfmt-logopen: no random bytes");
    return 1;
  }
  reloco::x25519 pair(secret);
  const auto pub = pair.public_key();
  hex_key secret_text{};
  hex_key public_text{};
  if (!pub || !reloco::hex_encode(secret, secret_text.as_span()) || !reloco::hex_encode(*pub, public_text.as_span())) {
    microfmt::println(errors(), "microfmt-logopen: cannot make a key");
    return 1;
  }
  const microfmt::string_view shown{reloco::span<const char>(public_text)};
  microfmt::println(microfmt::stdout_sink(), "# public key, for the program that logs: {}\n{}", shown,
                    microfmt::string_view(reloco::span<const char>(secret_text)));
  microfmt::println(errors(), "public key: {}", shown);
  reloco::secure_wipe(secret_text.as_span().as_writable_bytes());
  reloco::secure_wipe(secret.as_span());
  return 0;
#else
  microfmt::println(errors(), "microfmt-logopen: this system has no source of random bytes that it knows: write 64\n"
                              "random hexadecimal digits into a file");
  return 1;
#endif
}

/** The first line that is no comment, as hexadecimal digits. */
bool parse_key(const bytes &file, key_bytes &out) {
  hex_key digits{};
  std::size_t n = 0;
  bool comment = false;
  for (const std::byte b : file) {
    const char c = static_cast<char>(b);
    if (c == '\n' || c == '\r') {
      comment = false;
    } else if (c == '#') {
      comment = true;
    } else if (!comment && c != ' ' && c != '\t') {
      if (n == digits.size()) {
        return false;
      }
      digits[n++] = c;
    }
  }
  const bool good =
      n == digits.size() &&
      reloco::hex_decode(microfmt::string_view(reloco::span<const char>(digits)), out.as_span()).has_value();
  reloco::secure_wipe(digits.as_span().as_writable_bytes());
  return good;
}

reloco::span<std::byte> span_of(bytes &v RELOCO_LIFETIMEBOUND) { return {v}; }

bool write(reloco::span<const std::byte> data) { return reloco::c_file::out().write(data).has_value(); }

struct unpacker {
  reloco::inflate_workspace work{};
  bytes room{};

  /** Writes the records of a batch. */
  bool print(reloco::span<const std::byte> batch) {
    constexpr reloco::array<std::byte, 2> gzip{{std::byte{0x1F}, std::byte{0x8B}}};
    constexpr reloco::array<std::byte, 4> lz4{{std::byte{0x04}, std::byte{0x22}, std::byte{0x4D}, std::byte{0x18}}};
    if (batch.starts_with(gzip.as_span())) {
      const auto size = reloco::gzip_uncompressed_size(batch); // one member
      if (!size || *size > most_unpacked || !room.try_resize(*size)) {
        return false;
      }
      const auto r = reloco::gzip_decompress(batch, span_of(room), work);
      return r && write(span_of(room).first(r->produced));
    }
    if (batch.starts_with(lz4.as_span())) {
      for (std::size_t size = batch.size() * 4;; size *= 4) {
        if (size > most_unpacked || !room.try_resize(size)) {
          return false;
        }
        const auto r = reloco::lz4_decompress_frame(batch, span_of(room));
        if (r) {
          return write(span_of(room).first(r->produced));
        }
        if (r.error() != reloco::error::capacity_exceeded) {
          return false;
        }
      }
    }
    return write(batch);
  }
};

template <typename Aead> bool print_log(const bytes &file, microfmt::string_view path, const key_bytes &secret) {
  log::log_opener<Aead> opener(secret);
  unpacker unpack;
  bytes room;
  if (!room.try_resize(file.size())) {
    microfmt::println(errors(), "microfmt-logopen: {}: not enough memory", path);
    return false;
  }
  bool good = true;
  bool any = false;
  std::size_t at = 0;
  while (const auto batch = opener.next(file, at, span_of(room))) {
    if (batch->skipped != 0) {
      microfmt::println(errors(), "--- {}: {} bytes are damaged ---", path, batch->skipped);
      good = false;
    }
    if (batch->repeated) {
      microfmt::println(errors(), "--- {}: batch {} again, or in the wrong place ---", path, batch->number);
      good = false;
    }
    if (batch->missing != 0 && (any || !batch->first)) {
      microfmt::println(errors(), "--- {}: {} batches are missing ---", path, batch->missing);
      good = false;
    }
    if (!unpack.print(batch->content)) {
      microfmt::println(errors(), "--- {}: batch {} cannot be unpacked or written ---", path, batch->number);
      good = false;
    }
    any = true;
  }
  if (!any) {
    microfmt::println(errors(), "microfmt-logopen: {}: nothing that this key opens", path);
    return false;
  }
  if (opener.skipped_at_end() != 0) {
    microfmt::println(errors(), "--- {}: the last {} bytes are damaged ---", path, opener.skipped_at_end());
    good = false;
  }
  return good;
}

bool print_file(microfmt::string_view path, const key_bytes &secret) {
  const auto file = read_file(path);
  if (!file) {
    microfmt::println(errors(), "microfmt-logopen: cannot read {}", path);
    return false;
  }
  const unsigned cipher = log::sealed_log_cipher(*file);
  if (cipher == 1 || cipher == 2) {
#if defined(RELOCO_CRYPTO_OPENSSL)
    return cipher == 1 ? print_log<reloco::aes_128_gcm>(*file, path, secret)
                       : print_log<reloco::aes_256_gcm>(*file, path, secret);
#else
    microfmt::println(errors(),
                      "microfmt-logopen: {} is encrypted with AES, for which this program would need a crypto library",
                      path);
    return false;
#endif
  }
  return print_log<reloco::chacha20_poly1305>(*file, path, secret);
}

} // namespace

int main(int argc, char **argv) {
  RELOCO_UNSAFE("argv has argc strings") {
    if (argc == 2 && microfmt::string_view(argv[1]) == "--new-key") {
      return new_key();
    }
    if (argc < 3) {
      microfmt::println(errors(), "usage: microfmt-logopen --new-key > KEY\n"
                                  "       microfmt-logopen KEY LOG...\n"
                                  "Prints logs that microfmt/log/log_sealing.hpp encrypted, the oldest first if they\n"
                                  "are given in that order. The first form makes a key: keep the file away from the\n"
                                  "machines that log, which only need the public key.");
      return 2;
    }
    key_bytes secret{};
    {
      const auto file = read_file(argv[1]);
      if (!file || !parse_key(*file, secret)) {
        microfmt::println(errors(), "microfmt-logopen: {} is no key", argv[1]);
        return 2;
      }
    }
    warn_without_library();
    bool good = true;
    for (int i = 2; i < argc; ++i) {
      good = print_file(argv[i], secret) && good;
    }
    reloco::secure_wipe(secret.as_span());
    return good ? 0 : 1;
  }
}
