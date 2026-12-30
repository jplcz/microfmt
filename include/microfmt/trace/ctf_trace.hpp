// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file ctf_trace.hpp
 * @brief Writes events in the Common Trace Format (CTF 1.8), for Trace Compass and `babeltrace2`: binary, a few bytes
 * and some 20 ns for each event, so much more fits than into the JSON of `chrome_trace.hpp`.
 *
 * @code
 * inline constexpr microfmt::trace::ctf_event<std::uint32_t, microfmt::string_view> received(1, "net_rx", "bytes",
 * "from");
 *
 * microfmt::trace::write_ctf_metadata(metadata_file, {}, received, ...);   // the file `metadata` of a directory
 *
 * static microfmt::trace::ctf_stream stream(file, cpu);                    // another file in it, for each CPU
 * stream.event(now, received, n, peer);
 * stream.flush();                                                          // at the end
 * @endcode
 *
 * An event has a number, unique in the trace, a name, and up to 12 arguments: integers, `bool`, `float`, `double`,
 * `string_view` (up to its first zero), `ctf_hex<T>` for integers that are shown in hexadecimal, and
 * `span<const std::byte>` for up to 64 KiB of data.
 *
 * Events gather in a packet of `Packet` bytes, which goes to the target with one `write(string_view)`. A file that was
 * cut off is good up to the last whole packet. One that does not fit into an empty packet is counted in the trace, and
 * the reader reports it.
 *
 * A stream belongs to one CPU, or one thread: it has no lock, and its times must not go back; one that does is written
 * as the time before it. The readers merge the streams of a directory by time.
 *
 * `ctf_sched_switch`, `ctf_sched_wakeup`, `ctf_irq_entry` and `ctf_irq_exit` are what a Linux kernel traced by LTTng
 * writes. With them, and `kernel` in the options, Trace Compass shows its views of the CPUs, tasks and interrupts of
 * your own kernel.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <reloco/array.hpp>
#include <reloco/instant.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/span.hpp>
#include <type_traits>

namespace microfmt::trace {

/** @brief An integer that readers show in hexadecimal. */
template <typename T> struct ctf_hex {
  static_assert(std::is_integral_v<T>, "ctf_hex: an integer");
  T value{};
};
/** @brief A name of 16 bytes, filled up with zeros, as Linux has it for tasks; longer ones are cut. */
struct RELOCO_POINTER ctf_task_name {
  microfmt::string_view name{};
};

namespace detail::ctf {

inline constexpr std::uint32_t magic = 0xC1FC1FC1U;
inline constexpr std::size_t header_size = 4 + 4 + 6 * 8 + 4; // packet header and context, as the metadata has them

/** @brief Writes into a packet; `ok` is false from the first thing on that did not fit. */
struct RELOCO_POINTER packet_writer {
  span<char> room;
  std::size_t used{0};
  bool ok{true};

  void put(microfmt::string_view bytes) noexcept {
    if (!ok || room.size() - used < bytes.size()) {
      ok = false;
      return;
    }
    room.subspan(used, bytes.size()).copy_from(bytes.as_span());
    used += bytes.size();
  }
  void number(std::uint64_t v, std::size_t size) noexcept {
    if (!ok || room.size() - used < size) {
      ok = false;
      return;
    }
    for (char &c : room.subspan(used, size)) {
      c = static_cast<char>(v & 0xFFU);
      v >>= 8U;
    }
    used += size;
  }
};

template <typename T> struct always_false : std::false_type {};

/** @brief How a type is written, and described. */
template <typename T, typename = void> struct field {
  static_assert(always_false<T>::value, "ctf_event: not one of the types that ctf_trace.hpp lists");
};
template <typename T> struct field<T, std::enable_if_t<std::is_integral_v<T>>> {
  using type = T; // also keeps `event` from deducing T from its arguments
  static void write(packet_writer &w, T v) noexcept { w.number(static_cast<std::uint64_t>(v), sizeof(T)); }
  static void describe(const sink &out, microfmt::string_view name, unsigned base = 10) noexcept {
    microfmt::format_to(out, "integer {{ size = {}; align = 8; signed = {}; base = {}; }} _{};", sizeof(T) * 8,
                        std::is_signed_v<T> ? 1 : 0, base, name);
  }
};
template <typename T> struct field<ctf_hex<T>> {
  using type = ctf_hex<T>;
  static void write(packet_writer &w, ctf_hex<T> v) noexcept { field<T>::write(w, v.value); }
  static void describe(const sink &out, microfmt::string_view name) noexcept { field<T>::describe(out, name, 16); }
};
#ifdef RELOCO_ENABLE_FLOAT
template <typename T> struct field<T, std::enable_if_t<std::is_same_v<T, float> || std::is_same_v<T, double>>> {
  using type = T;
  static_assert(sizeof(float) == 4 && sizeof(double) == 8, "ctf_event: IEEE 754 numbers");
  static void write(packet_writer &w, T v) noexcept {
    std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t> bits = 0;
    RELOCO_UNSAFE("both have the same size, and any bits are a number") { std::memcpy(&bits, &v, sizeof(v)); }
    w.number(bits, sizeof(v));
  }
  static void describe(const sink &out, microfmt::string_view name) noexcept {
    microfmt::format_to(out, "floating_point {{ exp_dig = {}; mant_dig = {}; align = 8; }} _{};",
                        sizeof(T) == 4 ? 8 : 11, sizeof(T) == 4 ? 24 : 53, name);
  }
};
#endif
template <> struct field<microfmt::string_view> {
  using type = microfmt::string_view;
  static void write(packet_writer &w, microfmt::string_view v) noexcept {
    std::size_t n = 0;
    while (n < v.size() && v[n] != '\0') {
      ++n;
    }
    w.put(v.substr(0, n));
    w.number(0, 1);
  }
  static void describe(const sink &out, microfmt::string_view name) noexcept {
    microfmt::format_to(out, "string {{ encoding = UTF8; }} _{};", name);
  }
};
template <> struct field<ctf_task_name> {
  using type = ctf_task_name;
  static void write(packet_writer &w, ctf_task_name v) noexcept {
    const microfmt::string_view part = v.name.substr(0, 15);
    w.put(part);
    for (std::size_t i = part.size(); i < 16; ++i) {
      w.number(0, 1);
    }
  }
  static void describe(const sink &out, microfmt::string_view name) noexcept {
    microfmt::format_to(out, "integer {{ size = 8; align = 8; signed = 1; encoding = UTF8; }} _{}[16];", name);
  }
};
template <> struct field<span<const std::byte>> {
  using type = span<const std::byte>;
  static void write(packet_writer &w, span<const std::byte> v) noexcept {
    const auto part = v.first(v.size() < 0xFFFFU ? v.size() : 0xFFFFU);
    w.number(part.size(), 2);
    w.put(microfmt::string_view::from_bytes(part));
  }
  static void describe(const sink &out, microfmt::string_view name) noexcept {
    microfmt::format_to(out,
                        "integer {{ size = 16; align = 8; }} __{0}_length;\n"
                        "    integer {{ size = 8; align = 8; base = 16; }} _{0}[__{0}_length];",
                        name);
  }
};

/** @brief A string of the metadata. */
inline void quoted(const sink &out, microfmt::string_view text) noexcept {
  out.put('"');
  for (const char c : text) {
    if (c == '"' || c == '\\') {
      out.put('\\');
      out.put(c);
    } else {
      out.put(static_cast<unsigned char>(c) < 0x20U ? ' ' : c);
    }
  }
  out.put('"');
}

} // namespace detail::ctf

/** @brief A kind of event: its number, its name, and those of its arguments, which are identifiers of C. Meant to be
 * `constexpr`; the texts are borrowed. */
template <typename... T> class RELOCO_POINTER ctf_event {
  static_assert(sizeof...(T) <= 12, "ctf_event: at most 12 arguments");

public:
  template <typename... Names>
  constexpr ctf_event(std::uint32_t id, microfmt::string_view name RELOCO_LIFETIMEBOUND,
                      Names... names RELOCO_LIFETIMEBOUND) noexcept
      : id_(id), name_(name), names_{{microfmt::detail::text_arg(names)...}} {
    static_assert(sizeof...(Names) == sizeof...(T), "ctf_event: a name for each argument");
  }
  [[nodiscard]] constexpr std::uint32_t id() const noexcept { return id_; }

  /** @brief Its part of the metadata. */
  void describe(const sink &out) const noexcept {
    out.write("event {\n  name = ");
    detail::ctf::quoted(out, name_);
    microfmt::format_to(out, ";\n  id = {};\n  stream_id = 0;\n  fields := struct {{\n", id_);
    std::size_t i = 0;
    (describe_one<T>(out, i++), ...);
    out.write("  };\n};\n\n");
  }

private:
  template <typename Field> MICROFMT_NOINLINE void describe_one(const sink &out, std::size_t i) const noexcept {
    out.write("    ");
    detail::ctf::field<Field>::describe(out, names_[i]);
    out.put('\n');
  }

  std::uint32_t id_;
  microfmt::string_view name_;
  reloco::array<microfmt::string_view, sizeof...(T) == 0 ? 1 : sizeof...(T)> names_;
};

/** @brief What `write_ctf_metadata` says about the trace as a whole. */
struct RELOCO_POINTER ctf_options {
  /** @brief Seconds and nanoseconds from 1970 to the zero of the times of events, for readers to show the date. */
  std::uint64_t epoch_seconds{0};
  std::uint32_t epoch_nanoseconds{0};
  microfmt::string_view host{};
  /** @brief Says that the trace is one of a Linux kernel by LTTng, for the views of Trace Compass. */
  bool kernel{false};
};

/** @brief Writes the file `metadata`, which must have all events that streams use. */
template <typename... Events>
void write_ctf_metadata(const sink &out, const ctf_options &options, const Events &...events) noexcept {
  out.write("/* CTF 1.8 */\n\n"
            "typealias integer { size = 32; align = 8; signed = 0; } := u32;\n"
            "typealias integer { size = 64; align = 8; signed = 0; } := u64;\n\n"
            "trace {\n  major = 1;\n  minor = 8;\n  byte_order = le;\n"
            "  packet.header := struct { u32 magic; u32 stream_id; };\n};\n\n"
            "env {\n");
  if (!options.host.empty()) {
    out.write("  hostname = ");
    detail::ctf::quoted(out, options.host);
    out.write(";\n");
  }
  out.write(options.kernel ? "  domain = \"kernel\";\n  tracer_name = \"lttng-modules\";\n  tracer_major = 2;\n"
                             "  tracer_minor = 13;\n  tracer_patchlevel = 0;\n"
                           : "  tracer_name = \"microfmt\";\n");
  microfmt::format_to(out,
                      "}};\n\nclock {{\n  name = \"monotonic\";\n  freq = 1000000000;\n  offset_s = {};\n"
                      "  offset = {};\n}};\n\n",
                      options.epoch_seconds, options.epoch_nanoseconds);
  out.write("typealias integer { size = 64; align = 8; signed = 0; map = clock.monotonic.value; } := time_ns;\n\n"
            "stream {\n  id = 0;\n  event.header := struct { u32 id; time_ns timestamp; };\n"
            "  packet.context := struct {\n    time_ns timestamp_begin;\n    time_ns timestamp_end;\n"
            "    u64 content_size;\n    u64 packet_size;\n    u64 packet_seq_num;\n    u64 events_discarded;\n"
            "    u32 cpu_id;\n  };\n};\n\n");
  (events.describe(out), ...);
}

/** @brief See the file comment. The target, with `write(string_view)`, is borrowed. */
template <typename Target, std::size_t Packet = 4096> class RELOCO_POINTER ctf_stream {
  static_assert(Packet >= 128, "ctf_stream: packets of 128 bytes at least");

public:
  explicit ctf_stream(Target &target RELOCO_LIFETIMEBOUND, std::uint32_t cpu = 0) noexcept
      : target_(target), cpu_(cpu) {}
  ctf_stream(const ctf_stream &) = delete;
  ctf_stream &operator=(const ctf_stream &) = delete;
  ~ctf_stream() { flush(); }

  template <typename... T>
  void event(reloco::instant at, const ctf_event<T...> &what,
             const typename detail::ctf::field<T>::type &...args) noexcept {
    const auto since = static_cast<std::uint64_t>(at.duration_since(reloco::instant()).as_nanos());
    last_ = since > last_ ? since : last_;
    for (int attempt = 0; attempt < 2; ++attempt) {
      detail::ctf::packet_writer w{buffer_.as_span().subspan(used_)};
      w.number(what.id(), 4);
      w.number(last_, 8);
      (detail::ctf::field<T>::write(w, args), ...);
      if (w.ok) {
        if (used_ == detail::ctf::header_size) {
          first_ = last_;
        }
        used_ += w.used;
        return;
      }
      if (used_ == detail::ctf::header_size) {
        break; // more than a whole packet
      }
      flush();
    }
    ++discarded_;
  }

  /** @brief Writes the packet that has been begun. */
  void flush() noexcept {
    if (used_ == detail::ctf::header_size) {
      return;
    }
    detail::ctf::packet_writer w{buffer_.as_span().first(detail::ctf::header_size)};
    w.number(detail::ctf::magic, 4);
    w.number(0, 4);
    w.number(first_, 8);
    w.number(last_, 8);
    w.number(std::uint64_t{used_} * 8U, 8);
    w.number(std::uint64_t{used_} * 8U, 8);
    w.number(packets_++, 8);
    w.number(discarded_, 8);
    w.number(cpu_, 4);
    target_.write(microfmt::string_view(span<const char>(buffer_.as_span().first(used_))));
    used_ = detail::ctf::header_size;
  }

  /** @brief Events that did not fit into a packet. */
  [[nodiscard]] std::uint64_t discarded() const noexcept { return discarded_; }

private:
  Target &target_;
  std::uint64_t first_{0}; // the time of the first event of the packet
  std::uint64_t last_{0};
  std::uint64_t packets_{0};
  std::uint64_t discarded_{0};
  std::size_t used_{detail::ctf::header_size};
  std::uint32_t cpu_;
  reloco::array<char, Packet> buffer_{};
};

/** @name What LTTng writes of a Linux kernel
 * Numbers from 0xFFFFFF00 on; the events of yours have others.
 * @{ */
/** @brief The state of the task that is left is 0 if it could go on, 1 if it waits, 64 if it has ended. The task 0 is
 * what runs when there is nothing to do. */
inline constexpr ctf_event<ctf_task_name, std::int32_t, std::int32_t, std::int64_t, ctf_task_name, std::int32_t,
                           std::int32_t>
    ctf_sched_switch(0xFFFFFF00U, "sched_switch", "prev_comm", "prev_tid", "prev_prio", "prev_state", "next_comm",
                     "next_tid", "next_prio");
inline constexpr ctf_event<ctf_task_name, std::int32_t, std::int32_t, std::int32_t>
    ctf_sched_wakeup(0xFFFFFF01U, "sched_wakeup", "comm", "tid", "prio", "target_cpu");
inline constexpr ctf_event<std::int32_t, microfmt::string_view> ctf_irq_entry(0xFFFFFF02U, "irq_handler_entry", "irq",
                                                                              "name");
inline constexpr ctf_event<std::int32_t, std::int32_t> ctf_irq_exit(0xFFFFFF03U, "irq_handler_exit", "irq", "ret");
/** @} */

} // namespace microfmt::trace
