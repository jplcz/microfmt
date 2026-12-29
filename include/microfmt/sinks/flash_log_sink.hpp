// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file flash_log_sink.hpp
 * @brief Keeps log records in flash memory, in reloco's `flash_log`: they survive a loss of power, and the newest take
 * the place of the oldest.
 *
 * @code
 * static auto flash = reloco::flash_log<my_flash>::open(my_flash(...));       // reloco/flash_log.hpp
 * static microfmt::log::flash_log_sink keep(*flash, {}, microfmt::log::level::warn);
 * microfmt::log::logger log("app", console.as_sink(), keep.as_sink());
 *
 * reloco::flash_log_position at;                                             // after a restart: what happened?
 * reloco::array<char, 256> buffer;
 * auto count = keep.print(at, uart, buffer);
 * @endcode
 *
 * Each record is one of the flash log, and there when the call of the logger returns. That takes as long as programming
 * it, and when a sector is full, as long as erasing one. A record takes 8 bytes more than its text, rounded up to what
 * the memory programs at once.
 *
 * To get more into the memory and wear it less, gather records and compress them, or encrypt them as well: a
 * `packed_log_sink` whose target is a `flash_log_writer`. Its `Batch` is at most `max_record()` of the flash log then,
 * less what `Packing::bound` and the sealer add.
 *
 * @code
 * static microfmt::log::flash_log_writer writer(*flash);
 * static microfmt::log::packed_log_sink<decltype(writer), microfmt::log::gzip_packing<11>, microfmt::log::no_sealing,
 *                                       microfmt::log::line_encoder, 3072, 256> packed(writer);
 * @endcode
 */

#include "../log/encoders.hpp"
#include "../log/sink.hpp"
#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/error.hpp>
#include <reloco/expected.hpp>
#include <reloco/flash_log.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/mutex.hpp>
#include <reloco/optional.hpp>
#include <reloco/span.hpp>
#include <utility>

namespace microfmt::log {

template <typename Sink> struct flash_log_sink_tag {};

/** @brief See the file comment. The flash log is borrowed. @p Record is the size of the longest record. */
template <typename FlashLog, typename Encoder = line_encoder, std::size_t Record = 256, typename Mutex = reloco::mutex>
class flash_log_sink {
public:
  explicit flash_log_sink(FlashLog &log RELOCO_LIFETIMEBOUND, Encoder encoder = Encoder{},
                          level lvl = level::trace) noexcept
      : state_(std::in_place, log), encoder_(encoder), level_(lvl) {}
  flash_log_sink(const flash_log_sink &) = delete;
  flash_log_sink &operator=(const flash_log_sink &) = delete;
  ~flash_log_sink() = default;

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(flash_log_sink_tag<flash_log_sink>{}, *this, level_);
  }

  /** @brief Writes a record. Any thread, if `Mutex` is for threads. */
  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl == level::off) {
      return;
    }
    auto held = state_.lock();
    held.get_mut().add(encoder_, msg);
  }

  /** @brief Writes the records from @p at on to @p out, which has `write(string_view)`, and moves @p at behind them;
   * how many. Where some are missing, a line says so. Longer ones than @p buffer are cut. */
  template <typename Out>
  [[nodiscard]] reloco::result<std::size_t> print(reloco::flash_log_position &at, Out &out,
                                                  span<char> buffer) const noexcept {
    for (std::size_t count = 0;; ++count) {
      const std::uint64_t expected = at.number;
      const auto r = next(at, buffer);
      if (!r) {
        return reloco::unexpected(r.error());
      }
      if (!r->has_value()) {
        return count;
      }
      const std::uint64_t number = (*r)->number;
      const std::size_t size = (*r)->data.size();
      if (number != expected && expected != 0) {
        say_missing(out, number - expected);
      }
      out.write(microfmt::string_view(span<const char>(buffer.first(size))));
    }
  }

  /** @brief Records that are not in the flash: too long, or because of an error. */
  [[nodiscard]] std::size_t dropped() const noexcept { return state_.lock()->dropped; }
  /** @brief The last error of the flash, if there was one. */
  [[nodiscard]] reloco::optional<reloco::error> last_error() const noexcept { return state_.lock()->error; }

private:
  struct RELOCO_POINTER state {
    explicit state(FlashLog &l RELOCO_LIFETIMEBOUND) noexcept : log(l) {}

    void add(const Encoder &encoder, const log_msg &msg) noexcept {
      const microfmt::string_view record = encoder(buffer.as_span(), msg);
      if (record.empty()) {
        ++dropped;
        return;
      }
      if (const auto r = log.append(record.as_bytes()); !r) {
        ++dropped;
        error = r.error();
      }
    }

    FlashLog &log;
    std::size_t dropped{0};
    reloco::optional<reloco::error> error{};
    reloco::array<char, Record> buffer{};
  };

  [[nodiscard]] reloco::result<reloco::optional<reloco::flash_log_entry>>
  next(reloco::flash_log_position &at, span<char> buffer RELOCO_LIFETIMEBOUND) const noexcept {
    auto held = state_.lock();
    return held.get_mut().log.next(at, buffer.as_writable_bytes());
  }
  template <typename Out> MICROFMT_NOINLINE static void say_missing(Out &out, std::uint64_t n) noexcept {
    const buffer_sink<56> text = microfmt::format<56>("--- {} records are missing ---\n", n);
    out.write(text.view());
  }

  reloco::guarded_mutex<state, Mutex> state_;
  Encoder encoder_;
  level level_;
};

template <typename FlashLog, typename Encoder, std::size_t Record, typename Mutex>
struct log_sink_traits<flash_log_sink_tag<flash_log_sink<FlashLog, Encoder, Record, Mutex>>> {
  using context_type = flash_log_sink<FlashLog, Encoder, Record, Mutex>;
  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

/** @brief A target for sinks that write in pieces (`packed_log_sink`): each piece becomes a record of the flash log. */
template <typename FlashLog> class RELOCO_POINTER flash_log_writer {
public:
  explicit flash_log_writer(FlashLog &log RELOCO_LIFETIMEBOUND) noexcept : log_(log) {}

  void write(microfmt::string_view piece) noexcept {
    if (piece.empty()) {
      return;
    }
    if (const auto r = log_.append(piece.as_bytes()); !r) {
      dropped_ += piece.size();
      error_ = r.error();
    }
  }
  /** @brief Bytes that are not in the flash. */
  [[nodiscard]] std::size_t dropped_bytes() const noexcept { return dropped_; }
  /** @brief The last error of the flash, if there was one; `message_too_large` for a piece that no record holds. */
  [[nodiscard]] reloco::optional<reloco::error> last_error() const noexcept { return error_; }

private:
  FlashLog &log_;
  std::size_t dropped_{0};
  reloco::optional<reloco::error> error_{};
};

} // namespace microfmt::log
