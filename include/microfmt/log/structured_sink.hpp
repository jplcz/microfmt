// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file structured_sink.hpp
 * @brief Log sinks that write each record as one JSON line or one CBOR item, for host tools to parse without
 * regular expressions. Built on reloco's writers (`reloco/json.hpp`, `reloco/cbor.hpp`).
 *
 * A record is an object with these keys, in this order (absent ones are left out):
 *
 * | Key | Value |
 * |---|---|
 * | `t_us` | `msg.time`, in microseconds of the `instant` clock |
 * | `level` | `trace`, `debug`, `info`, `warn`, `error` or `critical` |
 * | `logger` | the logger name, when not empty |
 * | `msg` | the formatted message (UTF-8) |
 * | `msg_bytes` | instead of `msg`, when the message is not valid UTF-8: its bytes (CBOR bytes; in JSON, base64url) |
 * | `truncated` | `true` when the message was cut to fit the record buffer |
 * | `file`, `line` | the call site, when known |
 * | `pid`, `tid`, `cpu`, `flags` | with an `extended_log_sink`: the `log_meta` (`cpu` when known, `flags` when set) |
 *
 * @code
 * microfmt::log::json_lines_log_sink<> jsonl(uart.as_sink());
 * logger.add_sink(jsonl.as_sink());
 * // {"t_us":1532000,"level":"info","logger":"net","msg":"link up","file":"net.cpp","line":42}
 * @endcode
 *
 * Each record is built in a `Capacity`-byte buffer on the stack and written with one `write` call, so records
 * from several threads never interleave within a line. A message that does not fit is cut to the longest prefix
 * (ending on a UTF-8 character boundary) that does, found by bisection, and the record says `"truncated":true`;
 * a record that does not fit even without its message is dropped.
 */

#include "../microfmt.hpp"
#include "extended_msg.hpp"
#include "extended_sink.hpp"
#include "log_msg.hpp"
#include "sink.hpp"

#include <reloco/cbor.hpp>
#include <reloco/json.hpp>
#include <reloco/optional_ref.hpp>

#include <cstddef>
#include <cstdint>

namespace microfmt::log {

namespace detail {

template <typename W>
void write_log_record(W &w, const log_msg &msg, reloco::optional_ref<const log_meta> meta,
                      microfmt::string_view payload, bool truncated) noexcept {
  w.begin_object();
  w.key("t_us").value(msg.time.duration_since(reloco::instant()).as_micros());
  w.key("level").value(to_string_view(msg.lvl));
  if (!msg.logger_name.empty()) {
    w.key("logger").value(msg.logger_name);
  }
  if (payload.is_valid_utf8()) {
    w.key("msg").value(payload);
  } else {
    w.key("msg_bytes").value(payload.as_bytes());
  }
  if (truncated) {
    w.key("truncated").value(true);
  }
  if (msg.loc.has_value()) {
    const reloco::call_location loc = msg.loc.value();
    w.key("file").value(microfmt::string_view(loc.file));
    w.key("line").value(loc.line);
  }
  if (meta.has_value()) {
    const log_meta &m = meta.value();
    w.key("pid").value(m.pid);
    w.key("tid").value(m.tid);
    if (m.cpu != no_cpu) {
      w.key("cpu").value(m.cpu);
    }
    if (m.flags != 0) {
      w.key("flags").value(m.flags);
    }
  }
  w.end_object();
}

/** @brief The first @p n bytes of @p s or fewer, ending on a UTF-8 character boundary. */
[[nodiscard]] inline microfmt::string_view utf8_prefix(microfmt::string_view s RELOCO_LIFETIMEBOUND,
                                                       std::size_t n) noexcept {
  while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0U) == 0x80U) {
    --n;
  }
  return s.substr(0, n);
}

/** @brief Builds @p msg as one JSON line (`Json`) or one CBOR item in @p out. */
template <bool Json>
[[nodiscard]] reloco::result<void> build_log_record(reloco::buffer_sink &out, const log_msg &msg,
                                                    reloco::optional_ref<const log_meta> meta,
                                                    microfmt::string_view payload, bool truncated) noexcept {
  if constexpr (Json) {
    reloco::json_writer w(out);
    write_log_record(w, msg, meta, payload, truncated);
    if (auto r = w.finish(); !r) {
      return r;
    }
    return out(reloco::string_view("\n").as_bytes());
  } else {
    reloco::cbor_writer w(out);
    write_log_record(w, msg, meta, payload, truncated);
    return w.finish();
  }
}

/** @brief Writes @p msg as one JSON line (`Json`) or one CBOR item to @p target, in a single `write`. */
template <bool Json, std::size_t Capacity>
void emit_log_record(const sink &target, const log_msg &msg, reloco::optional_ref<const log_meta> meta) noexcept {
  reloco::array<std::byte, Capacity> buf{};
  const microfmt::string_view payload = msg.payload;
  {
    reloco::buffer_sink out(buf.as_span());
    const reloco::result<void> r = build_log_record<Json>(out, msg, meta, payload, false);
    if (r) {
      target.write(out.text());
      return;
    }
    if (r.error() != reloco::error::capacity_exceeded) {
      return;
    }
  }
  // Too long: find the longest message prefix that fits, between `fits` (fits) and `fails` (does not).
  std::size_t fits = 0;
  std::size_t fails = payload.size();
  {
    reloco::buffer_sink out(buf.as_span());
    if (!build_log_record<Json>(out, msg, meta, microfmt::string_view(), true)) {
      return; // does not fit even without the message
    }
  }
  while (fails - fits > 1) {
    const std::size_t mid = fits + (fails - fits) / 2;
    reloco::buffer_sink out(buf.as_span());
    if (build_log_record<Json>(out, msg, meta, utf8_prefix(payload, mid), true)) {
      fits = mid;
    } else {
      fails = mid;
    }
  }
  reloco::buffer_sink out(buf.as_span());
  if (build_log_record<Json>(out, msg, meta, utf8_prefix(payload, fits), true)) {
    target.write(out.text());
  }
}

} // namespace detail

template <std::size_t Capacity> struct json_lines_log_sink_tag {};
template <std::size_t Capacity> struct cbor_log_sink_tag {};

/**
 * @brief Writes each record to a microfmt `sink` as one line of JSON (see the file comment). Usable as a
 * `log_sink` and as an `extended_log_sink` (which adds the `log_meta`).
 */
template <std::size_t Capacity = 512> class json_lines_log_sink {
  static_assert(Capacity >= 64, "Capacity must hold a record's fixed fields");

public:
  explicit json_lines_log_sink(sink target RELOCO_LIFETIMEBOUND) noexcept : target_(target) {}

  [[nodiscard]] log_sink as_sink(level lvl = level::trace) & noexcept RELOCO_LIFETIMEBOUND {
    return log_sink(json_lines_log_sink_tag<Capacity>{}, *this, lvl);
  }
  /** @brief Unsafe: the target `sink` is not Sync, so the caller keeps the handle on one thread at a time. */
  RELOCO_UNSAFE("callers keep the handle and its copies on one thread at a time: the target sink is not Sync")
  [[nodiscard]] extended_log_sink as_extended_sink(level lvl = level::trace) const & noexcept RELOCO_LIFETIMEBOUND {
    RELOCO_UNSAFE("this function is itself unsafe, with the same contract") {
      return extended_log_sink::unsynchronized(json_lines_log_sink_tag<Capacity>{}, *this, lvl);
    }
  }

  void log_impl(const log_msg &msg, reloco::optional_ref<const log_meta> meta = {}) const noexcept {
    if (msg.lvl != level::off) {
      detail::emit_log_record<true, Capacity>(target_, msg, meta);
    }
  }

private:
  sink target_;
};

/**
 * @brief Writes each record to a microfmt `sink` as one CBOR map (see the file comment), for a binary transport.
 * Records follow each other as a CBOR sequence (RFC 8742). Usable as a `log_sink` and as an `extended_log_sink`.
 */
template <std::size_t Capacity = 512> class cbor_log_sink {
  static_assert(Capacity >= 64, "Capacity must hold a record's fixed fields");

public:
  explicit cbor_log_sink(sink target RELOCO_LIFETIMEBOUND) noexcept : target_(target) {}

  [[nodiscard]] log_sink as_sink(level lvl = level::trace) & noexcept RELOCO_LIFETIMEBOUND {
    return log_sink(cbor_log_sink_tag<Capacity>{}, *this, lvl);
  }
  /** @brief Unsafe: the target `sink` is not Sync, so the caller keeps the handle on one thread at a time. */
  RELOCO_UNSAFE("callers keep the handle and its copies on one thread at a time: the target sink is not Sync")
  [[nodiscard]] extended_log_sink as_extended_sink(level lvl = level::trace) const & noexcept RELOCO_LIFETIMEBOUND {
    RELOCO_UNSAFE("this function is itself unsafe, with the same contract") {
      return extended_log_sink::unsynchronized(cbor_log_sink_tag<Capacity>{}, *this, lvl);
    }
  }

  void log_impl(const log_msg &msg, reloco::optional_ref<const log_meta> meta = {}) const noexcept {
    if (msg.lvl != level::off) {
      detail::emit_log_record<false, Capacity>(target_, msg, meta);
    }
  }

private:
  sink target_;
};

template <std::size_t Capacity> struct log_sink_traits<json_lines_log_sink_tag<Capacity>> {
  using context_type = json_lines_log_sink<Capacity>;
  static void log(context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

template <std::size_t Capacity> struct extended_log_sink_traits<json_lines_log_sink_tag<Capacity>> {
  using context_type = json_lines_log_sink<Capacity>;
  static void log(const context_type &ctx, const extended_log_msg &msg) noexcept { ctx.log_impl(msg, msg.meta); }
};

template <std::size_t Capacity> struct log_sink_traits<cbor_log_sink_tag<Capacity>> {
  using context_type = cbor_log_sink<Capacity>;
  static void log(context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

template <std::size_t Capacity> struct extended_log_sink_traits<cbor_log_sink_tag<Capacity>> {
  using context_type = cbor_log_sink<Capacity>;
  static void log(const context_type &ctx, const extended_log_msg &msg) noexcept { ctx.log_impl(msg, msg.meta); }
};

} // namespace microfmt::log
