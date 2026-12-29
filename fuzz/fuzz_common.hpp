// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// Shared helpers for the fuzz harnesses: a reader over the fuzzer's input and a failure check that aborts with a
// message (libFuzzer then saves the input as a crash reproducer).

#pragma once

#include <microfmt/microfmt.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace microfmt_fuzz {

/** Aborts with @p what when @p ok is false. */
inline void check(bool ok, const char *what) noexcept {
  if (!ok) {
    std::fprintf(stderr, "fuzz check failed: %s\n", what);
    std::abort();
  }
}

/**
 * A sink that counts every byte it receives and keeps the first `capacity` of them. A runtime format may ask for any
 * width (`{:999999999}`); keeping it all would measure the allocator, not the formatter.
 */
class capped_sink {
public:
  static constexpr std::size_t capacity = 4096;

  [[nodiscard]] microfmt::sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::sink::to<&capped_sink::append>(*this);
  }
  /** The first bytes received (all of them when `total() <= capacity`). */
  [[nodiscard]] microfmt::string_view kept() const & noexcept RELOCO_LIFETIMEBOUND { return out_.view(); }
  [[nodiscard]] std::size_t total() const noexcept { return total_; }

  void append(microfmt::string_view sv) noexcept {
    total_ += sv.size();
    out_.as_sink().write(sv);
  }

private:
  microfmt::buffer_sink<capacity> out_;
  std::size_t total_{0};
};

/** The fuzzer's input, read front to back: control bytes first, then text. */
class input {
public:
  explicit input(microfmt::string_view bytes RELOCO_LIFETIMEBOUND) noexcept : bytes_(bytes) {}

  /** The next byte, or 0 once the input is used up. */
  std::uint8_t byte() noexcept {
    if (bytes_.empty()) {
      return 0;
    }
    const auto b = static_cast<std::uint8_t>(bytes_.front());
    bytes_ = bytes_.substr(1);
    return b;
  }

  [[nodiscard]] bool empty() const noexcept { return bytes_.empty(); }

  /** Text up to the next NUL byte (consumed, not included), or the rest of the input. */
  microfmt::string_view text() noexcept {
    std::size_t n = 0;
    while (n < bytes_.size() && bytes_[n] != '\0') {
      ++n;
    }
    const microfmt::string_view piece = bytes_.substr(0, n);
    bytes_ = bytes_.substr(n < bytes_.size() ? n + 1 : n);
    return piece;
  }

  /** Everything not read yet. */
  microfmt::string_view rest() noexcept {
    const microfmt::string_view piece = bytes_;
    bytes_ = bytes_.substr(bytes_.size());
    return piece;
  }

private:
  microfmt::string_view bytes_;
};

} // namespace microfmt_fuzz

/** Defines LLVMFuzzerTestOneInput over a `void run(microfmt::string_view)`. */
#define MICROFMT_FUZZ_ENTRY(run)                                                                                     \
  extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {                                \
    RELOCO_UNSAFE("libFuzzer passes size readable bytes at data, alive for the call") {                              \
      run(microfmt::string_view(reinterpret_cast<const char *>(data), size));                                         \
    }                                                                                                                \
    return 0;                                                                                                        \
  }
