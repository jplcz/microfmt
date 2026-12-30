// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file syslog5424.hpp
 * @brief Log records in the format of RFC 5424, to send to a syslog server over UDP, TCP or TLS. For the local daemon
 * through the C library use `syslog_sink.hpp`.
 *
 * @code
 * microfmt::log::syslog_identity me;
 * me.hostname = "gateway-7";
 * me.app = "router";
 * me.clock = &microfmt::log::system_wall_clock;
 * microfmt::socket_sink udp(fd.borrow());                         // connected to port 514
 * microfmt::log::syslog5424_sink<> syslog(udp.as_sink(), me);
 * microfmt::log::local_logger log("net", syslog.as_sink());
 * log.warn("link {} down", 3);
 * // <12>1 2026-12-27T09:14:02.120Z gateway-7 router - net [src@32473 file="net.cpp" line="42"] link 3 down
 * @endcode
 *
 * The logger's name is the MSGID. The call site, the fields of scopes (`scope.hpp`) and, with an `extended_log_sink`,
 * the CPU and thread are structured data under `sd_id`. RFC 5424 wants a number registered with IANA after the `@`;
 * 32473 is the one for examples, so set your organization's, or an empty `sd_id` for none.
 *
 * | `syslog_framing` | For |
 * |---|---|
 * | `datagram` | UDP (RFC 5426): a record is one `write` |
 * | `octet_counted` | TCP and TLS (RFC 5425, RFC 6587): the length comes first |
 * | `newline` | TCP servers that split at line breaks; those in a message become spaces |
 *
 * A record is built in a buffer of the sink and written with one `write`. A message that does not fit is cut at a
 * character.
 */

#include "../formatters/rfc3339.hpp"
#include "../microfmt.hpp"
#include "extended_msg.hpp"
#include "extended_sink.hpp"
#include "log_msg.hpp"
#include "sink.hpp"
#include "wall_clock.hpp"

#include <reloco/int_ops.hpp>
#include <reloco/optional.hpp>
#include <reloco/optional_ref.hpp>

#include <cstddef>
#include <cstdint>

namespace microfmt::log {

/** @brief What part of a system a message comes from (RFC 5424, table 1). */
enum class syslog_facility : std::uint8_t {
  kernel = 0,
  user = 1,
  mail = 2,
  daemon = 3,
  auth = 4,
  syslog = 5,
  printer = 6,
  news = 7,
  uucp = 8,
  cron = 9,
  auth_private = 10,
  ftp = 11,
  ntp = 12,
  audit = 13,
  alert = 14,
  clock = 15,
  local0 = 16,
  local1 = 17,
  local2 = 18,
  local3 = 19,
  local4 = 20,
  local5 = 21,
  local6 = 22,
  local7 = 23
};

/** @brief How the records are told apart in the connection. */
enum class syslog_framing : std::uint8_t { datagram, octet_counted, newline };

/** @brief What every record says about its sender. An empty field is sent as `-`. */
struct RELOCO_POINTER syslog_identity {
  microfmt::string_view hostname{};
  microfmt::string_view app{};
  microfmt::string_view process{};          ///< A process id or name.
  microfmt::string_view sd_id{"src@32473"}; ///< See the file comment.
  syslog_facility facility{syslog_facility::user};
  wall_clock clock{nullptr}; ///< Without one the records have no time, and the server adds its own.
};

/** @brief The severity of RFC 5424 for a level: 2 (critical) to 7 (debug). */
[[nodiscard]] constexpr unsigned syslog_severity(level lvl) noexcept {
  switch (lvl) {
  case level::critical:
    return 2;
  case level::err:
    return 3;
  case level::warn:
    return 4;
  case level::info:
    return 6;
  default:
    return 7;
  }
}

namespace detail::syslog5424 {

/** @brief Room for `65535 `, before the record it counts. */
inline constexpr std::size_t count_room = 6;

} // namespace detail::syslog5424

/**
 * @brief Writes @p msg into @p buffer as one record, framing included, and returns it. Nothing if not even the header
 * fits. The buffer needs 6 bytes more than the record, and records are at most 65535 bytes.
 */
[[nodiscard]] MICROFMT_API microfmt::string_view
encode_syslog5424(span<char> buffer RELOCO_LIFETIMEBOUND, const syslog_identity &from, const log_msg &msg,
                  syslog_framing framing = syslog_framing::datagram,
                  reloco::optional_ref<const log_meta> meta = {}) noexcept;

template <std::size_t Capacity> struct syslog5424_sink_tag {};

/**
 * @brief Writes each record to a microfmt `sink` in the format of RFC 5424 (see the file comment). Usable as a
 * `log_sink` and as an `extended_log_sink`, which adds the `log_meta`. The buffer for a record, of @p Capacity bytes,
 * is part of it.
 */
template <std::size_t Capacity = 1024> class RELOCO_POINTER syslog5424_sink {
  static_assert(Capacity >= 480 && Capacity <= 65535, "RFC 5424: every server takes records of 480 bytes");

public:
  explicit syslog5424_sink(sink target RELOCO_LIFETIMEBOUND, syslog_identity from RELOCO_LIFETIMEBOUND = {},
                           syslog_framing framing = syslog_framing::datagram) noexcept
      : target_(target), from_(from), framing_(framing) {}

  [[nodiscard]] log_sink as_sink(level lvl = level::trace) & noexcept RELOCO_LIFETIMEBOUND {
    return log_sink(syslog5424_sink_tag<Capacity>{}, *this, lvl);
  }
  /** @brief Unsafe: the target `sink` is not Sync, so the caller keeps the handle on one thread at a time. */
  RELOCO_UNSAFE("callers keep the handle and its copies on one thread at a time: the target sink is not Sync")
  [[nodiscard]] extended_log_sink as_extended_sink(level lvl = level::trace) const & noexcept RELOCO_LIFETIMEBOUND {
    RELOCO_UNSAFE("this function is itself unsafe, with the same contract") {
      return extended_log_sink::unsynchronized(syslog5424_sink_tag<Capacity>{}, *this, lvl);
    }
  }

  void log_impl(const log_msg &msg, reloco::optional_ref<const log_meta> meta = {}) const noexcept {
    if (msg.lvl != level::off) {
      target_.write(encode_syslog5424(buffer_.as_span(), from_, msg, framing_, meta));
    }
  }

private:
  sink target_;
  syslog_identity from_;
  syslog_framing framing_;
  RELOCO_UNSAFE("one thread at a time uses the sink: log_sink is not Send, and as_extended_sink asks for it")
  mutable reloco::array<char, Capacity + detail::syslog5424::count_room + 1> buffer_{};
};

template <std::size_t Capacity> struct log_sink_traits<syslog5424_sink_tag<Capacity>> {
  using context_type = syslog5424_sink<Capacity>;
  static void log(context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};
template <std::size_t Capacity> struct extended_log_sink_traits<syslog5424_sink_tag<Capacity>> {
  using context_type = syslog5424_sink<Capacity>;
  static void log(const context_type &ctx, const extended_log_msg &msg) noexcept { ctx.log_impl(msg, msg.meta); }
};

} // namespace microfmt::log

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "syslog5424.ipp"
#endif
