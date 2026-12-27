// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file deferred_decoder.hpp
 * @brief The host's side of log/deferred.hpp: makes text from the records of a device and the file of its program.
 * `tools/microfmt-decode` does this for a serial line; use it here to have the log in a program of one's own.
 *
 * @code
 * reloco::array<deferred_entry, 4096> index{};
 * const auto messages = deferred_messages::open(elf_bytes, index.as_span());   // result<deferred_messages>
 * deferred_stream stream;
 * stream.feed(received, [&](const deferred_frame &f) {
 *   deferred_record r;
 *   if (messages->read(f, r)) { println("{}", r); }
 * });
 * @endcode
 *
 * Neither the file nor what was received is trusted. The file may be of any format, and stripped: messages are found by
 * their bytes, but not in compressed or encrypted files.
 */

#include "../microfmt.hpp"
#include "detail/deferred_wire.hpp"
#include "log_msg.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/error.hpp>
#include <reloco/expected.hpp>

namespace microfmt::log {

/** @brief Where a message is in the file. */
struct deferred_entry {
  std::uint32_t id{0};
  std::uint32_t at{0};
};

/** @brief The bytes of a record that came intact. */
struct RELOCO_POINTER deferred_frame {
  microfmt::string_view payload{};
  /** @brief How many records before it are missing, up to 255: they were damaged, or never sent. */
  std::uint8_t missing{0};
};

/** @brief A record and its message. It points into the file and the frame. `{}` prints the text, and `{:l}` a line with
 * time, level and place before it. */
struct RELOCO_POINTER deferred_record {
  struct RELOCO_POINTER argument {
    detail::deferred::kind type{detail::deferred::kind::printed};
    std::uint64_t bits{0};
    microfmt::string_view text{};
  };

  microfmt::string_view format{};
  microfmt::string_view file{};
  int line{0};
  level severity{level::off};
  std::uint64_t microseconds{0};
  std::size_t count{0};
  reloco::array<argument, detail::deferred::max_arguments> arguments{};
};

/** @brief The messages of a program. It borrows the bytes of the file, and the index. */
class RELOCO_POINTER deferred_messages {
public:
  /** @brief How many entries the index needs, some more than there will be in it. */
  [[nodiscard]] MICROFMT_API static std::size_t count(microfmt::span<const std::byte> file) noexcept;
  /**
   * @brief Finds the messages.
   * @return `capacity_exceeded` if @p index is too small, `not_found` if there are none, `already_exists` if two that
   * differ have the same id: change one of them a little.
   */
  [[nodiscard]] MICROFMT_API static reloco::result<deferred_messages>
  open(microfmt::span<const std::byte> file RELOCO_LIFETIMEBOUND,
       microfmt::span<deferred_entry> index RELOCO_LIFETIMEBOUND) noexcept;

  [[nodiscard]] std::size_t size() const noexcept { return index_.size(); }

  /** @brief Reads a record. `not_found` if the program has no such message: is it another version? `bad_message` if the
   * arguments are not what the message has. */
  [[nodiscard]] MICROFMT_API reloco::result<void> read(const deferred_frame &frame,
                                                       deferred_record &out) const noexcept;

private:
  deferred_messages(microfmt::string_view file RELOCO_LIFETIMEBOUND,
                    microfmt::span<const deferred_entry> index RELOCO_LIFETIMEBOUND) noexcept
      : file_(file), index_(index) {}

  microfmt::string_view file_;
  microfmt::span<const deferred_entry> index_;
};

/** @brief Takes the bytes as they come, and finds the records in them. */
class deferred_stream {
public:
  /** @brief Calls @p on_frame with each `deferred_frame` that is complete now. */
  template <typename F> void feed(microfmt::string_view bytes, F &&on_frame) noexcept {
    for (const char c : bytes) {
      if (!add(c)) {
        continue;
      }
      deferred_frame f;
      if (finish(f)) {
        on_frame(f);
      }
    }
  }
  /** @brief Frames whose checksum was wrong, or that were none. One is common at the start. */
  [[nodiscard]] std::size_t damaged() const noexcept { return damaged_; }

private:
  /** @return Whether a frame ends here. */
  MICROFMT_API bool add(char c) noexcept;
  MICROFMT_API bool finish(deferred_frame &f) noexcept;

  reloco::array<char, detail::deferred::max_payload + 1> buffer_{};
  std::size_t used_{0};
  std::size_t damaged_{0};
  std::uint8_t next_{0};
  bool started_{false};
};

} // namespace microfmt::log

namespace microfmt {

template <> struct formatter<log::deferred_record> {
  bool whole_line{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.front() == 'l') {
      ctx.consume();
      whole_line = true;
    }
  }
  MICROFMT_API void format(const log::deferred_record &r, const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "deferred_decoder.ipp"
#endif
