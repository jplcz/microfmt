// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file deferred.hpp
 * @brief Logging for slow links and small devices: only a number for the message and the raw arguments are sent. The
 * text is made on the host, by `microfmt-decode` or `log/deferred_decoder.hpp`, from the ELF file of the program.
 *
 * @code
 * static const microfmt::log::deferred_logger log(uart, microfmt::log::level::info);   // uart.write(string_view)
 *
 * MICROFMT_DEFER_INFO(log, "rx {} bytes from {:#x} in {} us", size, address, time);    // about 20 bytes
 * @endcode
 * @code
 * $ microfmt-decode firmware.elf < /dev/ttyUSB0
 * [    1.204518] [info] net.cpp:87: rx 1514 bytes from 0x40028000 in 12 us
 * @endcode
 *
 * The format string is checked at compile time and may have all that `format_to` knows but named arguments. Numbers,
 * characters, booleans, pointers and strings are sent as they are and formatted by the host. A value of another type is
 * formatted by the device, and sent as text. A record has at most 254 bytes: strings that do not fit are cut, and a
 * record that does not fit even so is dropped. The host sees by the numbers of the records how many are missing.
 *
 * **Removing the strings from the device.** No code reads the entries that have them. On ELF targets they are in
 * sections of their own, called `.microfmt.*`, which can stay in the ELF file for the host and out of the image:
 *     objcopy -O binary -R '.microfmt.*' firmware.elf firmware.bin
 * or, so that they take no addresses either, by a linker script, which also keeps them from `--gc-sections` with
 * compilers that lack the attribute `retain`:
 *     .microfmt 0 (INFO) : { KEEP(*(.microfmt.*)) }
 * Elsewhere they are constants like others.
 */

#include "../detail/compat.hpp"
#include "../microfmt.hpp"
#include "detail/deferred_wire.hpp"
#include "log_msg.hpp"
#include "macros.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/instant.hpp>
#include <type_traits>
#include <utility>

namespace microfmt::log {

namespace detail::deferred {

template <typename... Args> struct type_list {};
/** @brief The types of the arguments after the format string. */
template <std::size_t N, typename... Args> type_list<Args...> types_of(const char (&)[N], const Args &...) noexcept;

template <typename T> [[nodiscard]] constexpr kind kind_of() noexcept {
  using D = std::decay_t<T>;
  if constexpr (std::is_same_v<D, bool>) {
    return kind::boolean;
  } else if constexpr (std::is_same_v<D, char>) {
    return kind::character;
  } else if constexpr (std::is_integral_v<D> && sizeof(D) <= sizeof(std::uint64_t)) {
    return std::is_signed_v<D> ? kind::signed_integer : kind::unsigned_integer;
#ifdef RELOCO_ENABLE_FLOAT
  } else if constexpr (std::is_same_v<D, float>) {
    return kind::single;
  } else if constexpr (std::is_same_v<D, double>) {
    return kind::number;
#endif
  } else if constexpr (std::is_same_v<D, char *> || std::is_same_v<D, const char *> ||
                       std::is_same_v<D, microfmt::string_view>) {
    return kind::text;
  } else if constexpr (std::is_same_v<microfmt::detail::fix_type_t<D>, const void *>) {
    return kind::pointer;
  } else {
    return kind::printed;
  }
}

/** @brief All that is known of a call at compile time. @tparam Meta Has `format()`, `file()`, `line()`, `severity()`.
 */
template <typename Meta, typename Types> struct site;
template <typename Meta, typename... Args> struct site<Meta, type_list<Args...>> {
  static constexpr microfmt::string_view format = Meta::format();
  static constexpr auto compiled = microfmt::detail::compile_format_string<format.size() + 1>(format);
  static constexpr std::size_t text_size = sizeof...(Args) + 1 + format.size() + 1 + Meta::file().size() + 1;

  /** @brief The spec of the placeholder that prints argument @p index. */
  [[nodiscard]] static constexpr microfmt::string_view spec_of(std::size_t index) noexcept {
    for (std::size_t i = 0; i < compiled.count; ++i) {
      if (compiled.pieces[i].is_arg && compiled.pieces[i].arg_index == index) {
        return compiled.pieces[i].spec;
      }
    }
    return {};
  }
  [[nodiscard]] static constexpr bool arguments_exist() noexcept {
    for (std::size_t i = 0; i < compiled.count; ++i) {
      if (compiled.pieces[i].is_arg && compiled.pieces[i].arg_index >= sizeof...(Args)) {
        return false;
      }
    }
    return true;
  }
  [[nodiscard]] static constexpr bool has_zero() noexcept { return format.find('\0') != microfmt::string_view::npos; }

  [[nodiscard]] static constexpr reloco::array<char, entry_fixed + text_size> make() noexcept {
    static_assert(arguments_exist(), "MICROFMT_DEFER: the format string has a placeholder without an argument");
    static_assert(sizeof...(Args) <= max_arguments, "MICROFMT_DEFER: too many arguments");
    static_assert(!has_zero() && text_size <= 0xFFFF, "MICROFMT_DEFER: the format string has a zero or is too long");
    reloco::array<char, entry_fixed + text_size> e{};
    e[0] = magic_head;
    for (std::size_t i = 0; i < magic_tail.size(); ++i) {
      e[1 + i] = magic_tail[i];
    }
    put(e, 12, text_size, 2);
    put(e, 14, static_cast<std::uint32_t>(Meta::severity()), 1);
    put(e, 15, static_cast<std::uint32_t>(Meta::line()), 4);
    std::size_t at = entry_fixed;
    ((e[at++] = static_cast<char>(kind_of<Args>())), ...);
    ++at;
    for (const char c : format) {
      e[at++] = c;
    }
    ++at;
    for (const char c : Meta::file()) {
      e[at++] = c;
    }
    const std::uint32_t id = id_of(microfmt::string_view(e.data(), e.size()).substr(12));
    put(e, 8, id, 4);
    return e;
  }

private:
  template <std::size_t N>
  static constexpr void put(reloco::array<char, N> &e, std::size_t at, std::size_t v, std::size_t bytes) noexcept {
    for (std::size_t i = 0; i < bytes; ++i) {
      e[at + i] = static_cast<char>(static_cast<unsigned char>(v >> (8U * i) & 0xFFU));
    }
  }
};
template <typename Site>
inline constexpr std::uint32_t id_v = [] {
  constexpr auto e = Site::make();
  return id_of(microfmt::string_view(e.data(), e.size()).substr(12));
}();

/** @brief Writes a record into 256 bytes: one is free before it for COBS, and one after it for the zero. */
class RELOCO_POINTER record_writer {
public:
  explicit record_writer(reloco::array<char, max_payload + 2> &out RELOCO_LIFETIMEBOUND) noexcept : out_(out) {}

  MICROFMT_API void bytes(std::uint64_t v, unsigned count) noexcept;
  MICROFMT_API void uleb(std::uint64_t v) noexcept;
  void sleb(std::int64_t v) noexcept {
    uleb(static_cast<std::uint64_t>(v) << 1U ^ (v < 0 ? ~std::uint64_t{0} : std::uint64_t{0}));
  }
#ifdef RELOCO_ENABLE_FLOAT
  template <typename T> void real(T v) noexcept {
    std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t> bits = 0;
    reloco::from_ref(bits).as_writable_bytes().copy_from(reloco::from_ref(v).as_bytes());
    bytes(bits, sizeof(T));
  }
#endif

  /** @brief Between these, `write` adds to a text, which is cut when the record is full. */
  MICROFMT_API void begin_text() noexcept;
  MICROFMT_API void write(microfmt::string_view s) noexcept;
  MICROFMT_API void end_text() noexcept;
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&record_writer::write>(*this); }

  /** @brief Adds the checksum. @return The frame; nothing if the record was too long. */
  [[nodiscard]] MICROFMT_API microfmt::string_view finish() noexcept RELOCO_LIFETIMEBOUND;

private:
  static constexpr std::size_t limit = 1 + max_payload - 2; // before the checksum

  reloco::array<char, max_payload + 2> &out_;
  std::size_t used_{1};
  std::size_t text_{0};
  std::size_t reserved_{0};
  bool full_{false};

public:
  /** @brief So many bytes stay free when a text is cut, for the arguments after it. */
  void reserve(std::size_t bytes) noexcept { reserved_ = bytes; }
};

/** @brief The most bytes that an argument needs; for a text, those without its characters. */
[[nodiscard]] constexpr std::size_t room_of(kind k) noexcept {
  switch (k) {
  case kind::boolean:
  case kind::character:
    return 1;
  case kind::single:
    return 4;
  case kind::number:
    return 8;
  case kind::text:
  case kind::printed:
    return 2;
  default:
    return 10;
  }
}

template <typename Site, std::size_t Index, typename T>
MICROFMT_NOINLINE void write_text(record_writer &w, const T &value) noexcept {
  using D = std::decay_t<T>;
  w.begin_text();
  if constexpr (std::is_same_v<D, microfmt::string_view>) {
    w.write(value);
  } else if constexpr (kind_of<T>() == kind::printed && microfmt::detail::has_formatter_v<D>) {
    formatter<D> f{};
    format_parse_context spec(Site::spec_of(Index));
    f.parse(spec);
    f.format(value, w.as_sink());
  } else {
    microfmt::format_to(w.as_sink(), "{}", value);
  }
  w.end_text();
}
template <typename Site, std::size_t Index, typename T> void write_argument(record_writer &w, const T &value) noexcept {
  constexpr kind k = kind_of<T>();
  if constexpr (k == kind::boolean) {
    w.bytes(value ? 1U : 0U, 1);
  } else if constexpr (k == kind::character) {
    w.bytes(static_cast<unsigned char>(value), 1);
  } else if constexpr (k == kind::signed_integer) {
    w.sleb(static_cast<std::int64_t>(value));
  } else if constexpr (k == kind::unsigned_integer) {
    w.uleb(static_cast<std::uint64_t>(value));
#ifdef RELOCO_ENABLE_FLOAT
  } else if constexpr (k == kind::single || k == kind::number) {
    w.real(value);
#endif
  } else if constexpr (k == kind::pointer) {
    w.uleb(reinterpret_cast<std::uintptr_t>(static_cast<const volatile void *>(value)));
  } else {
    write_text<Site, Index>(w, value);
  }
}
template <typename Site, std::size_t... Is, typename... Args>
void write_arguments(record_writer &w, std::index_sequence<Is...>, const Args &...args) noexcept {
  [[maybe_unused]] std::size_t rest = (std::size_t{0} + ... + room_of(kind_of<Args>()));
  ((rest -= room_of(kind_of<Args>()), w.reserve(rest), write_argument<Site, Is>(w, args)), ...);
}

/** @brief Reads one byte of an entry in a way that keeps the entry, for compilers that cannot be told to. */
template <std::size_t N> void keep(const reloco::array<char, N> &entry) noexcept {
  const volatile char &first = entry[0];
  const char read = first;
  static_cast<void>(read);
}

} // namespace detail::deferred

/**
 * @brief Sends what `MICROFMT_DEFER` is given (see the file comment).
 *
 * @tparam Output Has `write(string_view)`; it gets each frame in one call. A microfmt `sink` is one.
 * @tparam Mutex Guards the output and the buffer for a record, which is here and not on the stack. A spin lock that
 * disables interrupts where they log.
 */
template <typename Output, typename Mutex = reloco::mutex> class deferred_logger {
public:
  using clock = instant (*)() noexcept;

  /** @param now The time that is sent with the records, as microseconds. */
  explicit deferred_logger(
      Output out, level lvl = level::trace, clock now = []() noexcept { return instant::now(); }) noexcept
      : state_(state{std::move(out)}), level_(lvl), now_(now) {}

  [[nodiscard]] bool should_log(level lvl) const noexcept {
    return lvl != level::off && lvl >= level_.load(std::memory_order_relaxed);
  }
  void set_level(level lvl) const noexcept { level_.store(lvl, std::memory_order_relaxed); }
  /** @brief Records that did not fit. */
  [[nodiscard]] std::size_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }

  /** @brief For `MICROFMT_DEFER`. The format string is known by @p Site already. */
  template <typename Site, std::size_t N, typename... Args>
  void record(Site, const char (&)[N], const Args &...args) const noexcept {
    const std::uint64_t at = microseconds();
    auto held = state_.lock();
    state &s = held.get_mut();
    detail::deferred::record_writer w(s.buffer);
    w.bytes(s.sequence++, 1);
    w.bytes(detail::deferred::id_v<Site>, 4);
    w.uleb(at);
    detail::deferred::write_arguments<Site>(w, std::index_sequence_for<Args...>{}, args...);
    const microfmt::string_view frame = w.finish();
    if (frame.empty()) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    s.out.write(frame);
  }

private:
  struct state {
    explicit state(Output o) noexcept : out(std::move(o)) {}
    Output out;
    std::uint8_t sequence{0};
    reloco::array<char, detail::deferred::max_payload + 2> buffer{};
  };
  [[nodiscard]] std::uint64_t microseconds() const noexcept {
    const reloco::duration t = now_().duration_since(instant());
    return t.as_secs() * 1000000U + t.subsec_nanos() / 1000U;
  }

  reloco::guarded_mutex<state, Mutex> state_;
  mutable std::atomic<level> level_;
  mutable std::atomic<std::size_t> dropped_{0};
  clock now_;
};

} // namespace microfmt::log

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "deferred.ipp"
#endif

#define MICROFMT_DETAIL_EXPAND(x) x
#define MICROFMT_DETAIL_FIRST_OF(first, ...) first
#define MICROFMT_DETAIL_FIRST(...) MICROFMT_DETAIL_EXPAND(MICROFMT_DETAIL_FIRST_OF(__VA_ARGS__, 0))
#define MICROFMT_DETAIL_TEXT_OF(x) #x
#define MICROFMT_DETAIL_TEXT(x) MICROFMT_DETAIL_TEXT_OF(x)

// GCC does not allow entries of inline and of other functions in one section, so each has its own. Clang does, and
// calls
// __COUNTER__ an extension.
#if defined(__clang__)
#define MICROFMT_DETAIL_ENTRY_SECTION ".microfmt.log"
#else
#define MICROFMT_DETAIL_ENTRY_SECTION ".microfmt." MICROFMT_DETAIL_TEXT(__COUNTER__)
#endif
#if RELOCO_HAS_ATTRIBUTE(section) && defined(__ELF__)
#if RELOCO_HAS_ATTRIBUTE(retain)
#define MICROFMT_DETAIL_DEFERRED_ENTRY __attribute__((used, retain, section(MICROFMT_DETAIL_ENTRY_SECTION)))
#else
#define MICROFMT_DETAIL_DEFERRED_ENTRY __attribute__((used, section(MICROFMT_DETAIL_ENTRY_SECTION)))
#endif
#define MICROFMT_DETAIL_KEEP(entry) static_cast<void>(entry)
#else
#define MICROFMT_DETAIL_DEFERRED_ENTRY
#define MICROFMT_DETAIL_KEEP(entry) ::microfmt::log::detail::deferred::keep(entry)
#endif

/** @brief `MICROFMT_DEFER(logger, level, "format", args...)`; the level is a constant. The arguments are evaluated only
 * if the logger takes the level. */
#define MICROFMT_DEFER(logger, lvl, ...)                                                                               \
  do {                                                                                                                 \
    struct microfmt_deferred_meta {                                                                                    \
      static constexpr ::microfmt::string_view format() noexcept {                                                     \
        return {MICROFMT_DETAIL_FIRST(__VA_ARGS__), sizeof(MICROFMT_DETAIL_FIRST(__VA_ARGS__)) - 1};                   \
      }                                                                                                                \
      static constexpr ::microfmt::string_view file() noexcept { return {__FILE__, sizeof(__FILE__) - 1}; }            \
      static constexpr int line() noexcept { return __LINE__; }                                                        \
      static constexpr ::microfmt::log::level severity() noexcept { return lvl; }                                      \
    };                                                                                                                 \
    using microfmt_deferred_site =                                                                                     \
        ::microfmt::log::detail::deferred::site<microfmt_deferred_meta,                                                \
                                                decltype(::microfmt::log::detail::deferred::types_of(__VA_ARGS__))>;   \
    RELOCO_UNSAFE_ATTR("its section holds nothing but entries, which no code reads")                                   \
    MICROFMT_DETAIL_DEFERRED_ENTRY static constexpr auto microfmt_deferred_entry = microfmt_deferred_site::make();     \
    if ((logger).should_log(lvl)) {                                                                                    \
      MICROFMT_DETAIL_KEEP(microfmt_deferred_entry);                                                                   \
      (logger).record(microfmt_deferred_site{}, __VA_ARGS__);                                                          \
    }                                                                                                                  \
  } while (0)

// As the MICROFMT_LOGGER_ macros, these leave nothing in the program below MICROFMT_ACTIVE_LEVEL.
#if MICROFMT_ACTIVE_LEVEL <= MICROFMT_LEVEL_TRACE
#define MICROFMT_DEFER_TRACE(logger, ...) MICROFMT_DEFER(logger, ::microfmt::log::level::trace, __VA_ARGS__)
#else
#define MICROFMT_DEFER_TRACE(logger, ...) ((void)0)
#endif
#if MICROFMT_ACTIVE_LEVEL <= MICROFMT_LEVEL_DEBUG
#define MICROFMT_DEFER_DEBUG(logger, ...) MICROFMT_DEFER(logger, ::microfmt::log::level::debug, __VA_ARGS__)
#else
#define MICROFMT_DEFER_DEBUG(logger, ...) ((void)0)
#endif
#if MICROFMT_ACTIVE_LEVEL <= MICROFMT_LEVEL_INFO
#define MICROFMT_DEFER_INFO(logger, ...) MICROFMT_DEFER(logger, ::microfmt::log::level::info, __VA_ARGS__)
#else
#define MICROFMT_DEFER_INFO(logger, ...) ((void)0)
#endif
#if MICROFMT_ACTIVE_LEVEL <= MICROFMT_LEVEL_WARN
#define MICROFMT_DEFER_WARN(logger, ...) MICROFMT_DEFER(logger, ::microfmt::log::level::warn, __VA_ARGS__)
#else
#define MICROFMT_DEFER_WARN(logger, ...) ((void)0)
#endif
#if MICROFMT_ACTIVE_LEVEL <= MICROFMT_LEVEL_ERROR
#define MICROFMT_DEFER_ERROR(logger, ...) MICROFMT_DEFER(logger, ::microfmt::log::level::err, __VA_ARGS__)
#else
#define MICROFMT_DEFER_ERROR(logger, ...) ((void)0)
#endif
#if MICROFMT_ACTIVE_LEVEL <= MICROFMT_LEVEL_CRITICAL
#define MICROFMT_DEFER_CRITICAL(logger, ...) MICROFMT_DEFER(logger, ::microfmt::log::level::critical, __VA_ARGS__)
#else
#define MICROFMT_DEFER_CRITICAL(logger, ...) ((void)0)
#endif
