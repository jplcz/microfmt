// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file live_log_sink.hpp
 * @brief Prints log records above the lines of a `live_area`.
 *
 * @code
 * microfmt::log::live_log_sink above(area);
 * microfmt::log::logger log("app", above.as_sink());
 * @endcode
 */

#include "../log/encoders.hpp"
#include "../log/sink.hpp"
#include "../microfmt.hpp"

#include <cstddef>
#include <reloco/array.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/mutex.hpp>

namespace microfmt::log {

template <typename Sink> struct live_log_sink_tag {};

/** @brief See the file comment. The area is borrowed. @p Record is the size of the longest line. */
template <typename Area, typename Encoder = line_encoder, std::size_t Record = 512, typename Mutex = reloco::mutex>
class live_log_sink {
public:
  explicit live_log_sink(const Area &area RELOCO_LIFETIMEBOUND, Encoder encoder = Encoder{},
                         level lvl = level::trace) noexcept
      : area_(area), encoder_(encoder), level_(lvl) {}
  live_log_sink(const live_log_sink &) = delete;
  live_log_sink &operator=(const live_log_sink &) = delete;
  ~live_log_sink() = default;

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(live_log_sink_tag<live_log_sink>{}, *this, level_);
  }
  void log_impl(const log_msg &msg) const noexcept {
    if (msg.lvl != level::off) {
      auto buffer = buffer_.lock();
      area_.write(encoder_(buffer.get_mut().as_span(), msg));
    }
  }

private:
  const Area &area_;
  Encoder encoder_;
  level level_;
  reloco::guarded_mutex<reloco::array<char, Record>, Mutex> buffer_{};
};

template <typename Area, typename Encoder, std::size_t Record, typename Mutex>
struct log_sink_traits<live_log_sink_tag<live_log_sink<Area, Encoder, Record, Mutex>>> {
  using context_type = live_log_sink<Area, Encoder, Record, Mutex>;
  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

} // namespace microfmt::log
