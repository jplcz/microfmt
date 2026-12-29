// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file log_sealing.hpp
 * @brief Logs that only one key can read, which is not on the machine that writes them: `log_sealer` encrypts batches
 * of records for a public key, `log_opener` reads them with the secret one, as the program `microfmt-logopen` does.
 *
 * @code
 * microfmt::log::log_sealer<> sealer(public_key, random);     // 32 bytes each; the random ones new at every start
 * microfmt::log::packed_log_sink<microfmt::log::gzip_packing<>, decltype(file), microfmt::log::log_sealer<>> out(...);
 *
 * microfmt::log::log_opener<> opener(secret_key);             // elsewhere
 * std::size_t at = 0;
 * while (auto batch = opener.next(file, at, buffer)) use(batch->content);     // a buffer of the size of the file will
 * do
 * @endcode
 *
 * Whoever takes the machine finds nothing readable in its old logs, not even with everything the machine knows, except
 * for the batch that is being filled and the key of the current start, which are in memory. Batches of one start are
 * numbered, so missing, repeated and exchanged ones are noticed: `missing` says how many. Two things cannot be noticed:
 * that the end of a log is gone, and that somebody who knows the public key made a log of their own.
 *
 * A batch in a file: "MLS" and the number of the cipher (4 bytes); the size of the content (4 bytes, the lowest first,
 * as in all numbers); its number (8 bytes); the encapsulated key (32 bytes) of an HPKE context (RFC 9180, base mode,
 * X25519, HKDF-SHA256, the info "microfmt log"); the content, encrypted; the tag (16 bytes). The key of a context is
 * its export of 32 bytes for "microfmt log key", or its first bytes; the nonce is the number, with zeros before it, the
 * highest byte first; the header is authenticated too. So each batch can be read by itself.
 *
 * @warning Without a `RELOCO_CRYPTO_*` macro, reloco's own code does this. It is NOT meant for security: nobody
 * reviewed it, and it is not hardened. Whatever needs to be secure must choose a proper crypto library instead of that
 * fallback (see reloco's `digest.hpp`).
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/aead.hpp>
#include <reloco/array.hpp>
#include <reloco/expected.hpp>
#include <reloco/hpke.hpp>
#include <reloco/key_exchange.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/optional.hpp>
#include <reloco/secure_wipe.hpp>
#include <reloco/span.hpp>
#include <reloco/string_view.hpp>
#include <type_traits>

namespace microfmt::log {

namespace detail::sealing {

inline constexpr std::size_t header_size = 48;
inline constexpr std::size_t tag_size = reloco::detail::aead_tag_size;
inline constexpr std::size_t enc_at = 16;
inline constexpr reloco::string_view info = "microfmt log";
inline constexpr reloco::string_view key_purpose = "microfmt log key";

inline void store(reloco::span<std::byte> out, std::uint64_t v) noexcept {
  for (std::byte &b : out) {
    b = static_cast<std::byte>(v & 0xFFU);
    v >>= 8U;
  }
}
[[nodiscard]] inline std::uint64_t load(reloco::span<const std::byte> in) noexcept {
  std::uint64_t v = 0;
  for (std::size_t i = in.size(); i != 0; --i) {
    v = v << 8U | std::to_integer<std::uint64_t>(in[i - 1]);
  }
  return v;
}
[[nodiscard]] inline reloco::aead_nonce nonce_of(std::uint64_t number) noexcept {
  reloco::aead_nonce out{};
  for (std::size_t i = 0; i < 8; ++i) {
    out[out.size() - 1U - i] = static_cast<std::byte>(number >> (8U * i) & 0xFFU);
  }
  return out;
}

template <typename Aead>
inline constexpr unsigned char cipher_number = std::is_same_v<Aead, reloco::aes_128_gcm>   ? 1
                                               : std::is_same_v<Aead, reloco::aes_256_gcm> ? 2
                                                                                           : 3; // that of HPKE
template <typename Aead>
inline constexpr reloco::array<std::byte, 4> magic{
    {std::byte{'M'}, std::byte{'L'}, std::byte{'S'}, std::byte{cipher_number<Aead>}}};

/** @brief Takes the key of the batches out of an HPKE context. */
template <typename Aead, typename Context>
[[nodiscard]] reloco::result<void> make_cipher(const Context &context, reloco::optional<Aead> &out) noexcept {
  reloco::array<std::byte, Aead::key_size> key{};
  const auto derived = context.derive(key_purpose.as_bytes(), key.as_span());
  if (derived) {
    out.emplace(key.as_span());
  }
  reloco::secure_wipe(key.as_span());
  return derived;
}

} // namespace detail::sealing

/** @brief Encrypts batches for a public key; see the file comment. It stays where it is made. */
template <typename Aead = reloco::chacha20_poly1305> class log_sealer {
public:
  static constexpr std::size_t front = detail::sealing::header_size; ///< Bytes it adds before a batch.
  static constexpr std::size_t back = detail::sealing::tag_size;     ///< Bytes it adds after it.

  /** @brief @p random has 32 bytes, new ones each time, from a source fit for keys (`reloco/posix/entropy.hpp`, a
   * hardware generator); wipe them afterwards. If the key or the size is wrong, `error()` says so, and `seal` fails. */
  MICROFMT_NOINLINE log_sealer(const reloco::x25519_public_key &reader, reloco::span<const std::byte> random) noexcept {
    reloco::hpke_sender<Aead> context;
    reloco::hpke_options options;
    options.info = detail::sealing::info.as_bytes();
    const auto enc = context.begin(reader, random, options);
    if (!enc) {
      ready_ = reloco::unexpected(enc.error());
      return;
    }
    enc_ = *enc;
    ready_ = detail::sealing::make_cipher(context, cipher_);
  }
  log_sealer(const log_sealer &) = delete;
  log_sealer &operator=(const log_sealer &) = delete;
  ~log_sealer() = default;

  /** @brief Why it does not work, if it does not. */
  [[nodiscard]] reloco::result<void> ready() const noexcept { return ready_; }

  /** @brief Encrypts what is in @p batch in place, between `front` and `back` bytes that it fills. */
  [[nodiscard]] reloco::result<void> seal(reloco::span<std::byte> batch) noexcept {
    if (!ready_) {
      return ready_;
    }
    const std::size_t size = batch.size() - front - back;
    if (size > 0xFFFFFFFFU || number_ == ~std::uint64_t{0}) {
      return reloco::unexpected(reloco::error::message_too_large);
    }
    const auto header = batch.first(front);
    header.first(4).copy_from(detail::sealing::magic<Aead>.as_span());
    detail::sealing::store(header.subspan(4, 4), size);
    detail::sealing::store(header.subspan(8, 8), number_);
    header.subspan(detail::sealing::enc_at).copy_from(enc_.as_span());
    const auto tag = cipher_->seal(detail::sealing::nonce_of(number_), batch.subspan(front, size), header);
    if (!tag) {
      return reloco::unexpected(tag.error());
    }
    batch.last(back).copy_from(tag->as_span());
    ++number_;
    return {};
  }

private:
  reloco::optional<Aead> cipher_{};
  reloco::x25519_public_key enc_{};
  std::uint64_t number_{0};
  reloco::result<void> ready_{};
};

/** @brief Which cipher the batch at the beginning of @p data has, as far as its first four bytes tell: 1 for
 * `aes_128_gcm`, 2 for `aes_256_gcm`, 3 for `chacha20_poly1305`, 0 if it is no batch. */
[[nodiscard]] inline unsigned sealed_log_cipher(reloco::span<const std::byte> data) noexcept {
  const unsigned cipher = data.size() < 4 || !data.starts_with(reloco::string_view("MLS").as_bytes())
                              ? 0
                              : std::to_integer<unsigned>(data[3]);
  return cipher <= 3 ? cipher : 0;
}

/** @brief A batch as `log_opener` gives it. */
struct RELOCO_POINTER opened_batch {
  reloco::span<std::byte> content{}; ///< What was packed: a gzip member, an LZ4 frame, or records.
  std::uint64_t number{0};           ///< Among those of one start of the writer.
  std::uint64_t missing{0};          ///< Batches that should have come before this one.
  std::size_t skipped{0};            ///< Bytes before it that are no batch, or a damaged one.
  bool first{false};                 ///< Whether the writer had been started anew.
  bool repeated{false};              ///< Whether this one, or a later one, was there before.
};

/** @brief Reads what `log_sealer` wrote. It stays where it is made. */
template <typename Aead = reloco::chacha20_poly1305> class log_opener {
public:
  /** @brief @p secret has 32 bytes, and is copied. */
  explicit log_opener(reloco::span<const std::byte> secret) noexcept : me_(secret) {}
  log_opener(const log_opener &) = delete;
  log_opener &operator=(const log_opener &) = delete;
  ~log_opener() = default;

  /** @brief Decrypts the next batch of @p file from @p at on into @p out, and moves @p at behind it. What is damaged,
   * for another key, or larger than @p out, is left out. Nothing at the end. */
  [[nodiscard]] reloco::optional<opened_batch> next(reloco::span<const std::byte> file, std::size_t &at,
                                                    reloco::span<std::byte> out RELOCO_LIFETIMEBOUND) noexcept {
    const std::size_t start = at;
    for (; at < file.size(); ++at) {
      const auto rest = file.subspan(at);
      if (sealed_log_cipher(rest) != detail::sealing::cipher_number<Aead> ||
          rest.size() < detail::sealing::header_size + detail::sealing::tag_size) {
        continue;
      }
      const auto header = rest.first(detail::sealing::header_size);
      const std::uint64_t size = detail::sealing::load(header.subspan(4, 4));
      if (size > rest.size() - detail::sealing::header_size - detail::sealing::tag_size || size > out.size() ||
          !take_key(header)) {
        continue;
      }
      opened_batch batch;
      batch.number = detail::sealing::load(header.subspan(8, 8));
      batch.content = out.first(static_cast<std::size_t>(size));
      // Not in place: a batch that was cut short reaches into good ones behind it, and they are needed yet.
      batch.content.copy_from(rest.subspan(header.size(), batch.content.size()));
      reloco::aead_tag tag{};
      tag.as_span().copy_from(rest.subspan(header.size() + batch.content.size(), tag.size()));
      if (!cipher_->open(detail::sealing::nonce_of(batch.number), batch.content, header, tag)) {
        continue;
      }
      batch.skipped = at - start;
      batch.first = !started_ || counted_ != enc_;
      const std::uint64_t expected = batch.first ? 0 : expected_;
      batch.missing = batch.number > expected ? batch.number - expected : 0;
      batch.repeated = batch.number < expected;
      if (!batch.repeated) {
        started_ = true;
        counted_ = enc_;
        expected_ = batch.number + 1U;
      }
      at += header.size() + batch.content.size() + tag.size();
      return batch;
    }
    skipped_at_end_ = at - start;
    return reloco::nullopt;
  }
  /** @brief Bytes that the last `next` that found nothing went over. */
  [[nodiscard]] std::size_t skipped_at_end() const noexcept { return skipped_at_end_; }

private:
  /** @brief Makes the key of the batch, unless it is that of the batch before. */
  [[nodiscard]] MICROFMT_NOINLINE bool take_key(reloco::span<const std::byte> header) noexcept {
    reloco::x25519_public_key enc{};
    enc.as_span().copy_from(header.subspan(detail::sealing::enc_at));
    if (cipher_.has_value() && enc == enc_) {
      return true;
    }
    reloco::hpke_receiver<Aead> context;
    reloco::hpke_options options;
    options.info = detail::sealing::info.as_bytes();
    if (!context.begin(me_, enc, options) || !detail::sealing::make_cipher(context, cipher_)) {
      return false;
    }
    enc_ = enc;
    return true;
  }
  reloco::x25519 me_;
  reloco::optional<Aead> cipher_{};
  reloco::x25519_public_key enc_{};     // of cipher_
  reloco::x25519_public_key counted_{}; // of the last batch
  std::uint64_t expected_{0};
  std::size_t skipped_at_end_{0};
  bool started_{false};
};

} // namespace microfmt::log
