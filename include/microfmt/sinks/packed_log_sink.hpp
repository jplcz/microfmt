// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file packed_log_sink.hpp
 * @brief Compresses log records, and encrypts them if wanted, on their way into a file or flash memory.
 *
 * @code
 * static microfmt::rotating_file_sink<> file("app.log.gz", 1 << 20, 5);        // a target has write(string_view)
 * static microfmt::log::packed_log_sink out(file);
 * microfmt::log::logger log("app", out.as_sink());
 * log.info("started");                                                  // zcat app.log.gz
 *
 * static microfmt::log::log_sealer<> sealer(public_key, random);         // log_sealing.hpp
 * static microfmt::log::packed_log_sink secret(file, sealer);
 * @endcode
 *
 * Records gather in a batch of `Batch` bytes. It is packed and written when it is full, on `flush()`, and at once with
 * a record of the level `flush_at` or above, `err` unless told otherwise. Call `flush()` now and then, such as every
 * ten seconds: if the machine stops, the batch in memory is lost. Small batches compress badly: some 32 KiB are good.
 *
 * Each batch goes to the target with one `write`, and can be read without the others. So a file may begin with any of
 * them, be cut off anywhere, and be continued after a restart; `rotating_file_sink` never divides one.
 *
 * All memory is part of the sink: two batches, and what the compressor needs (`log_packing.hpp`). That is too much for
 * a stack. The record that fills a batch waits until it is packed and written, and records of other threads wait as
 * well. Where nobody may wait, put an `async_queue_sink` in front.
 */

#include "../log/encoders.hpp"
#include "../log/log_packing.hpp"
#include "../log/sink.hpp"
#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/mutex.hpp>
#include <reloco/optional_ref.hpp>
#include <reloco/span.hpp>
#include <type_traits>
#include <utility>

namespace microfmt::log {

/** @brief What `packed_log_sink` does without a `log_sealer`. */
struct no_sealing {
  static constexpr std::size_t front = 0;
  static constexpr std::size_t back = 0;
  [[nodiscard]] static reloco::result<void> seal(reloco::span<std::byte>) noexcept { return {}; }
};

template <typename Aead> class log_sealer; // log_sealing.hpp

struct packed_log_totals {
  std::uint64_t records{0}; ///< Bytes of records that were packed.
  std::uint64_t written{0}; ///< Bytes that were written for them.
};

template <typename Sink> struct packed_log_sink_tag {};

/**
 * @brief See the file comment. The target and the sealer are borrowed.
 *
 * @tparam Packing One of `log_packing.hpp`.
 * @tparam Sealing `log_sealer` or `no_sealing`.
 * @tparam Encoder Makes the bytes of a record (`log/encoders.hpp`).
 * @tparam Batch Bytes of records that are packed together.
 * @tparam Record The longest record. A batch counts as full when less than that is left.
 * @tparam Mutex Guards all of it.
 */
template <typename Target, typename Packing = gzip_packing<>, typename Sealing = no_sealing,
          typename Encoder = line_encoder, std::size_t Batch = 32768, std::size_t Record = 512,
          typename Mutex = reloco::mutex>
class packed_log_sink {
  static_assert(Record <= Batch, "packed_log_sink: a record must fit into a batch");

public:
  explicit packed_log_sink(Target &target RELOCO_LIFETIMEBOUND, Encoder encoder = Encoder{},
                           level flush_at = level::err) noexcept
      : state_(std::in_place, target, reloco::nullopt), encoder_(encoder), flush_at_(flush_at) {
    static_assert(std::is_same_v<Sealing, no_sealing>, "packed_log_sink: give it the sealer");
  }
  packed_log_sink(Target &target RELOCO_LIFETIMEBOUND, Sealing &sealer RELOCO_LIFETIMEBOUND,
                  Encoder encoder = Encoder{}, level flush_at = level::err) noexcept
      : state_(std::in_place, target, reloco::optional<Sealing &>(sealer)), encoder_(encoder), flush_at_(flush_at) {}
  packed_log_sink(const packed_log_sink &) = delete;
  packed_log_sink &operator=(const packed_log_sink &) = delete;
  /** @brief Writes what is left. */
  ~packed_log_sink() { flush(); }

  [[nodiscard]] sync_log_sink as_sink(level lvl = level::trace) const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(packed_log_sink_tag<packed_log_sink>{}, *this, lvl);
  }

  /** @brief Adds a record. Any thread, if `Mutex` is for threads. */
  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl == level::off) {
      return;
    }
    auto held = state_.lock();
    state &s = held.get_mut();
    if (!s.add(encoder_, msg)) {
      ++s.dropped;
    }
    if (msg.lvl >= flush_at_ || Batch - s.used < Record) {
      s.write();
    }
  }

  /** @brief Packs and writes the records so far. */
  void flush() const noexcept {
    auto held = state_.lock();
    held.get_mut().write();
  }

  /** @brief Records that were not written: too long, or in a batch that could not be packed or encrypted. What the
   * target loses, it has to count itself. */
  [[nodiscard]] std::size_t dropped() const noexcept { return state_.lock()->dropped; }
  /** @brief Bytes of records so far, and what became of them, for the ratio. */
  [[nodiscard]] packed_log_totals totals() const noexcept { return state_.lock()->totals; }

private:
  struct RELOCO_POINTER state {
    state(Target &t RELOCO_LIFETIMEBOUND, reloco::optional<Sealing &> s) noexcept : target(t), sealer(s) {}

    [[nodiscard]] bool add(const Encoder &encoder, const log_msg &msg) noexcept {
      const span<char> room = batch.as_span().subspan(used, Record);
      std::size_t begin = 0;
      std::size_t size = 0;
      {
        const microfmt::string_view record = encoder(room, msg);
        size = record.size();
        if (size == 0) {
          return false;
        }
        RELOCO_UNSAFE("an encoder returns a part of the room") {
          begin = static_cast<std::size_t>(record.unsafe_data() - room.data());
        }
      }
      if (begin != 0) { // room for a length was left before it: down to the start
        for (std::size_t i = 0; i < size; ++i) {
          room[i] = room[begin + i];
        }
      }
      used += size;
      ++records;
      return true;
    }

    MICROFMT_NOINLINE void write() noexcept {
      if (used == 0) {
        return;
      }
      const auto in = batch.as_span().first(used);
      const auto packed =
          packing.pack(in.as_bytes(), out.as_span().subspan(Sealing::front, Packing::bound(Batch)).as_writable_bytes());
      bool good = packed.has_value();
      std::size_t size = 0;
      if (good) {
        size = Sealing::front + *packed + Sealing::back;
        if (sealer.has_value()) {
          good = sealer->seal(out.as_span().first(size).as_writable_bytes()).has_value();
        }
      }
      if (good) {
        target.write(microfmt::string_view(span<const char>(out.as_span().first(size))));
        totals.records += used;
        totals.written += size;
      } else {
        dropped += records;
      }
      used = 0;
      records = 0;
    }

    Target &target;
    reloco::optional<Sealing &> sealer;
    Packing packing{};
    std::size_t used{0};
    std::size_t records{0}; // in the batch
    std::size_t dropped{0};
    packed_log_totals totals{};
    reloco::array<char, Batch> batch{};
    reloco::array<char, Sealing::front + Packing::bound(Batch) + Sealing::back> out{};
  };

  reloco::guarded_mutex<state, Mutex> state_;
  Encoder encoder_;
  level flush_at_;
};

template <typename Target> packed_log_sink(Target &) -> packed_log_sink<Target>;
template <typename Target, typename Aead>
packed_log_sink(Target &, log_sealer<Aead> &) -> packed_log_sink<Target, gzip_packing<>, log_sealer<Aead>>;

template <typename Target, typename Packing, typename Sealing, typename Encoder, std::size_t Batch, std::size_t Record,
          typename Mutex>
struct log_sink_traits<packed_log_sink_tag<packed_log_sink<Target, Packing, Sealing, Encoder, Batch, Record, Mutex>>> {
  using context_type = packed_log_sink<Target, Packing, Sealing, Encoder, Batch, Record, Mutex>;
  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

} // namespace microfmt::log
