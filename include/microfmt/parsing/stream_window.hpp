// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file stream_window.hpp
 * @brief A fixed-size window over input that arrives in pieces, for parsing text that does not fit in memory.
 *
 * Why: `token_stream` normally needs the whole text in one contiguous buffer. `stream_window<N>` keeps only `N`
 * bytes, refills them from a reader (a file, a socket, a UART) and lets the parser drop what it has finished with.
 * `window_ref` is the non-template handle the stream stores, so every parser helper keeps taking `token_stream &`.
 * See `docs/token-stream.md` ("Streaming input").
 */

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/function_ref.hpp>
#include <reloco/span.hpp>
#include <reloco/string_view.hpp>
#include <reloco/cell.hpp>
#include <functional>

namespace microfmt {

/** Fills `out` with new input and returns the number of bytes written; 0 means the end of the input. */
using window_reader = reloco::function_ref<size_t(reloco::span<char>)>;

/** Smallest window: four times the largest lookahead margin the stream ever asks for (64 bytes). */
inline constexpr size_t kMinStreamWindow = 256;

/**
 * The shared state behind a window. Copies of a `token_stream` all refer to one of these, read-only: what changes
 * (the fill level, the base offset, the flags) sits in cells, as Rust shares a `&WindowState` whose counters are
 * `Cell`s, and the bytes are written through the span the window owns.
 */
class RELOCO_POINTER window_state {
public:
  window_state(reloco::span<char> storage RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS,
               window_reader source RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : buffer_(storage), reader_(source) {}

  /** The input currently held. */
  [[nodiscard]] reloco::string_view text() const noexcept RELOCO_LIFETIMEBOUND {
    return reloco::string_view::from_bytes(buffer_.first(used_.get()));
  }
  /** Bytes of the window holding input. */
  [[nodiscard]] size_t used() const noexcept { return used_.get(); }
  /** Size of the window. */
  [[nodiscard]] size_t capacity() const noexcept { return buffer_.size(); }
  /** Absolute offset (bytes since the start of the input) of the first byte held. */
  [[nodiscard]] size_t base() const noexcept { return base_.get(); }
  /** Bumped by every discard; stream copies made earlier are stale. */
  [[nodiscard]] uint32_t generation() const noexcept { return generation_.get(); }
  /** The reader returned 0. */
  [[nodiscard]] bool eof() const noexcept { return eof_.get(); }
  /** A token did not fit since the last discard; the window is too small for this input. */
  [[nodiscard]] bool overflowed() const noexcept { return overflowed_.get(); }
  void mark_overflowed() const noexcept { overflowed_.set(true); }

  /** Reads until `used() >= want`, the window is full or the input ends. */
  void fill(size_t want) const noexcept {
    while (!eof_.get() && used_.get() < want && used_.get() < buffer_.size()) {
      const size_t used = used_.get();
      const size_t room = buffer_.size() - used;
      const size_t got = reader_(buffer_.subspan(used));
      if (got == 0) {
        eof_.set(true);
      } else {
        used_.set(used + (got < room ? got : room));
      }
    }
  }

  /** Drops the first `count` bytes: the rest moves to the front and the base grows. */
  void discard(size_t count) const noexcept {
    const size_t used = used_.get();
    if (count == 0 || count > used) {
      return;
    }
    const reloco::span<char> kept = buffer_.subspan(count, used - count);
    size_t to = 0;
    for (const char c : kept) {
      buffer_[to++] = c;
    }
    used_.set(used - count);
    base_.set(base_.get() + count);
    generation_.set(generation_.get() + 1);
    overflowed_.set(false);
  }

private:
  reloco::span<char> buffer_;
  window_reader reader_;
  reloco::cell<size_t> used_{0};
  reloco::cell<size_t> base_{0};
  reloco::cell<uint32_t> generation_{0};
  reloco::cell<bool> eof_{false};
  reloco::cell<bool> overflowed_{false};
};

/** Non-template handle to a `stream_window`; what `token_stream` takes. */
class RELOCO_POINTER window_ref {
public:
  explicit window_ref(const window_state &state RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : state_(state) {}

  [[nodiscard]] const window_state &state() const noexcept { return state_.get(); }

  /** True when a token did not fit in the window since the last discard (the window is too small). */
  [[nodiscard]] bool overflowed() const noexcept { return state().overflowed(); }
  /** Absolute offset of the first byte currently in the window. */
  [[nodiscard]] size_t base() const noexcept { return state().base(); }
  /** Bytes currently in the window. */
  [[nodiscard]] size_t used() const noexcept { return state().used(); }

private:
  std::reference_wrapper<const window_state> state_;
};

/**
 * @brief `N` bytes of storage plus the bookkeeping for refilling it from a reader. No heap.
 *
 * The window must outlive every `token_stream` built on it and must not move, so it is neither copyable nor
 * movable. Choose `N` for your largest statement: a statement is parsed inside one window, and only
 * `token_stream::discard_consumed()` (usually via `end_statement`) makes room.
 */
template <size_t N> class RELOCO_OWNER stream_window {
  static_assert(N >= kMinStreamWindow, "a stream window needs at least 256 bytes (4 x the largest lookahead margin)");

public:
  /** @param reader `size_t(span<char>)`: fill the span, return the byte count, 0 at the end of the input. */
  explicit stream_window(window_reader reader RELOCO_LIFETIMEBOUND) noexcept
      : state_(buffer_.as_span(), reader) {}

  stream_window(const stream_window &) = delete;
  stream_window &operator=(const stream_window &) = delete;

  /** A shared handle: the state behind it changes only through cells (Rust's `&self`). */
  [[nodiscard]] window_ref ref() const & noexcept RELOCO_LIFETIMEBOUND { return window_ref(state_); }
  window_ref ref() const && = delete;

private:
  reloco::array<char, N> buffer_{};
  window_state state_;
};

} // namespace microfmt
