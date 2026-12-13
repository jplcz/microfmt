// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file redact.hpp
 * @brief Redaction of sensitive values in formatted output: `redact(v)` prints the value, `***`, its last few
 * characters, or a short keyed hash, as the redaction policy says.
 *
 * @code
 * MICROFMT_LOG_INFO("login {} from {}", microfmt::redact(user.email), addr);
 * // policy mask (the default):  login *** from 10.0.0.7
 * // policy last, keep 4:        login ***.com from 10.0.0.7
 * // policy hash:                login #3f9a0c12 from 10.0.0.7   (same email, same hash: logs still correlate)
 * // policy show:                login jane@example.com from 10.0.0.7
 *
 * microfmt::set_redaction_policy({microfmt::redaction::hash, 0, secret_key});   // at startup
 * microfmt::redact(token, {microfmt::redaction::last, 4});                     // this value only
 * @endcode
 *
 * The policy is process-wide: a logger formats a message once and hands the same text to every sink, so a
 * value cannot be shown on one sink and hidden on another. `set_redaction_policy` may be called at any time
 * (it is atomic); messages being formatted at that moment use either the old or the new policy.
 *
 * Any type with a formatter can be redacted, and the format spec goes to that formatter (`{:x}` on a redacted
 * integer prints hex, under `show`). `last` and `hash` run the value's own formatter into a small fixed-size
 * window or a hash, never a buffer for the whole text. `last` prints `***` alone when the text is no longer than
 * `keep` characters (showing its tail would show all of it), and never splits a UTF-8 character. `hash` is
 * SipHash-2-4 of the formatted text under the policy's key, printed as 8 hex digits: set a secret key, or
 * anyone can hash guesses (email addresses, short numbers) and match them.
 *
 * `MICROFMT_REDACTION_DEFAULT` sets the policy a program starts with (default `mask`).
 */

#include "../microfmt.hpp"

#include <reloco/siphash.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#ifndef MICROFMT_REDACTION_DEFAULT
#define MICROFMT_REDACTION_DEFAULT ::microfmt::redaction::mask
#endif

namespace microfmt {

/** @brief How a redacted value is printed. */
enum class redaction : uint8_t {
  /** @brief The value itself. */
  show,
  /** @brief `***`. */
  mask,
  /** @brief `***` and the last `keep` characters. */
  last,
  /** @brief `#` and 8 hex digits of a keyed hash. */
  hash,
};

/** @brief A redaction mode and its parameters. */
struct MICROFMT_API_CLASS redaction_policy {
  static constexpr uint8_t max_keep = 16;

  redaction mode{MICROFMT_REDACTION_DEFAULT};
  /** @brief For `last`: characters shown (at most `max_keep`). */
  uint8_t keep{4};
  /** @brief For `hash`: the secret key. */
  reloco::siphash_key key{};
};

/** @brief The process-wide policy. */
MICROFMT_API redaction_policy get_redaction_policy() noexcept;
/** @brief Replaces the process-wide policy. */
MICROFMT_API void set_redaction_policy(const redaction_policy &policy) noexcept;

/** @brief A value to print redacted (see `redact`). */
template <typename T> struct redacted_view {
  /** @brief Text is held by value (it is already a view); anything else by reference. */
  using holder =
      std::conditional_t<std::is_same_v<T, microfmt::string_view>, microfmt::string_view, value_ptr<const T>>;

  holder value;
  bool has_policy{false};
  redaction_policy policy{};

  [[nodiscard]] constexpr const T &get() const noexcept RELOCO_LIFETIMEBOUND {
    if constexpr (std::is_same_v<T, microfmt::string_view>) {
      return value;
    } else {
      return *value;
    }
  }
};

/** @brief @p value, printed under the process-wide policy. */
template <typename T> [[nodiscard]] constexpr redacted_view<T> redact(const T &value RELOCO_LIFETIMEBOUND) noexcept {
  return redacted_view<T>{std::addressof(value), false, {}};
}
/** @brief @p value, printed under @p policy. */
template <typename T>
[[nodiscard]] constexpr redacted_view<T> redact(const T &value RELOCO_LIFETIMEBOUND,
                                                const redaction_policy &policy) noexcept {
  return redacted_view<T>{std::addressof(value), true, policy};
}
/** @brief Text, printed under the process-wide policy. */
[[nodiscard]] constexpr redacted_view<microfmt::string_view> redact(microfmt::string_view text) noexcept {
  return redacted_view<microfmt::string_view>{text, false, {}};
}
/** @brief Text, printed under @p policy. */
[[nodiscard]] constexpr redacted_view<microfmt::string_view> redact(microfmt::string_view text,
                                                                    const redaction_policy &policy) noexcept {
  return redacted_view<microfmt::string_view>{text, true, policy};
}
/** @brief A string literal (without its terminating NUL). */
template <std::size_t N>
[[nodiscard]] constexpr redacted_view<microfmt::string_view> redact(const char (&text)[N]) noexcept {
  return redact(microfmt::string_view(text, N - 1));
}
template <std::size_t N>
[[nodiscard]] constexpr redacted_view<microfmt::string_view> redact(const char (&text)[N],
                                                                    const redaction_policy &policy) noexcept {
  return redact(microfmt::string_view(text, N - 1), policy);
}

namespace detail::redact {

/** @brief Keeps the last `keep` bytes written to it, and counts them all. */
class tail_sink {
public:
  constexpr explicit tail_sink(uint8_t keep) noexcept
      : keep_(keep < redaction_policy::max_keep ? keep : redaction_policy::max_keep) {}

  RELOCO_BEGIN_UNSAFE_CODE
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return sink{this, [](void *ctx, microfmt::string_view sv) noexcept {
                  auto *self = static_cast<tail_sink *>(ctx);
                  for (const char c : sv) {
                    self->ring_[self->total_ % redaction_policy::max_keep] = c;
                    ++self->total_;
                  }
                }};
  }
  RELOCO_END_UNSAFE_CODE

  /** @brief `***` and the kept tail, which starts at a character boundary; `***` alone for a short text. */
  void write_to(const sink &out) const noexcept {
    out.write("***");
    if (total_ <= keep_) {
      return;
    }
    bool started = false;
    for (std::size_t i = total_ - keep_; i < total_; ++i) {
      const char c = ring_[i % redaction_policy::max_keep];
      // Skip UTF-8 continuation bytes (10xxxxxx) until the first character starts.
      if (!started && (static_cast<unsigned char>(c) & 0xC0U) == 0x80U) {
        continue;
      }
      started = true;
      out.put(c);
    }
  }

private:
  reloco::array<char, redaction_policy::max_keep> ring_{};
  std::size_t total_{0};
  std::size_t keep_;
};

/** @brief Hashes everything written to it. */
class hash_sink {
public:
  constexpr explicit hash_sink(const reloco::siphash_key &key) noexcept : hasher_(key) {}

  RELOCO_BEGIN_UNSAFE_CODE
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return sink{this, [](void *ctx, microfmt::string_view sv) noexcept {
                  static_cast<hash_sink *>(ctx)->hasher_.write(sv.as_bytes());
                }};
  }
  RELOCO_END_UNSAFE_CODE

  void write_to(const sink &out) const noexcept {
    microfmt::format_to(out, "#{:08x}", static_cast<uint32_t>(hasher_.finish()));
  }

private:
  reloco::siphash24_hasher hasher_;
};

} // namespace detail::redact

/** @brief Formats a `redacted_view` (see the file comment). The spec goes to the value's own formatter. */
template <typename T> struct formatter<redacted_view<T>> {
  formatter<T> inner{};

  constexpr void parse(format_parse_context &ctx) noexcept { inner.parse(ctx); }

  void format(const redacted_view<T> &v, const sink &out) const noexcept {
    const redaction_policy policy = v.has_policy ? v.policy : get_redaction_policy();
    switch (policy.mode) {
    case redaction::show:
      inner.format(v.get(), out);
      return;
    case redaction::last: {
      detail::redact::tail_sink tail(policy.keep);
      inner.format(v.get(), tail.as_sink());
      tail.write_to(out);
      return;
    }
    case redaction::hash: {
      detail::redact::hash_sink hash(policy.key);
      inner.format(v.get(), hash.as_sink());
      hash.write_to(out);
      return;
    }
    case redaction::mask:
      break;
    }
    out.write("***");
  }
};

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "redact.ipp"
#endif

} // namespace microfmt
