// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file scope.hpp
 * @brief Context for log records: a scope has a name and fields, and every record logged through it carries them and
 * those of the scopes around it (as the spans of Rust's `tracing`).
 *
 * @code
 * namespace log = microfmt::log;
 * const log::scope conn(logger, "conn", log::field("id", 7), log::field("peer", peer));
 * conn.info("accepted");                       // conn{id=7 peer=10.0.0.2:4711}: accepted
 *
 * void handle(const log::scope<log::logger, int> &conn) {
 *   const log::scope request(conn, "request", log::field("path", path));
 *   MICROFMT_LOGGER_WARN(request, "slow: {}", t);   // conn{id=7}:request{path=/x}: slow: 1.2 s
 * }
 * @endcode
 *
 * A scope is passed on explicitly: there is no hidden per-thread state, so it works in interrupts, kernels and
 * coroutines. It lives where it is declared, usually on the stack, allocates nothing, and costs nothing until a record
 * is logged. The logger, the outer scope and texts are borrowed; other values are copied.
 *
 * Text sinks print the scopes before the message; `json_lines_log_sink` and `cbor_log_sink` write them as `scopes`,
 * `syslog5424_sink` as structured data. Your own sink finds them in `log_msg::scope`.
 */

#include "logger.hpp"

#include <reloco/call_location.hpp>
#include <reloco/send_sync.hpp>
#include <reloco/tuple.hpp>
#include <type_traits>
#include <utility>

namespace microfmt::log {

/** @brief A field of a scope; made by `field`. */
template <typename T> struct RELOCO_POINTER log_field {
  microfmt::string_view name;
  T value;
};

/** @brief The field @p name with a text, which must outlive the scope. */
[[nodiscard]] constexpr log_field<microfmt::string_view>
field(microfmt::string_view name RELOCO_LIFETIMEBOUND, microfmt::string_view value RELOCO_LIFETIMEBOUND) noexcept {
  return {name, value};
}
/** @brief The field @p name with a copy of @p value, which prints as `{}`. It must be trivially copyable: give a text
 * as a `string_view`. */
template <typename T, std::enable_if_t<!std::is_convertible_v<const T &, microfmt::string_view>, int> = 0>
[[nodiscard]] constexpr log_field<T> field(microfmt::string_view name RELOCO_LIFETIMEBOUND, const T &value) noexcept {
  static_assert(std::is_trivially_copyable_v<T>, "log::field: copied into the scope, so the value must be trivially "
                                                 "copyable; give a text as a string_view");
  return {name, value};
}

namespace detail {

/** @brief Calls @p f with the field as a sink sees it. */
template <typename U> void visit_field(const log_field<U> &one, scope_node::visitor f) noexcept {
  using kind = field_ref::kind;
  const auto print = [&one](const sink &out) noexcept { microfmt::format_to(out, "{}", one.value); };
  if constexpr (std::is_same_v<U, bool>) {
    f(field_ref(one.name, kind::boolean, one.value ? 1U : 0U, print));
  } else if constexpr (std::is_integral_v<U> && !std::is_same_v<U, char> && std::is_signed_v<U>) {
    f(field_ref(one.name, kind::signed_integer, static_cast<std::uint64_t>(std::int64_t{one.value}), print));
  } else if constexpr (std::is_integral_v<U> && !std::is_same_v<U, char>) {
    f(field_ref(one.name, kind::unsigned_integer, std::uint64_t{one.value}, print));
  } else {
    f(field_ref(one.name, kind::text, 0, print));
  }
}

/** @brief The fields of a scope, which the sinks reach through `scope_node`. */
template <typename... T> class RELOCO_POINTER scope_fields : public scope_node {
  static_assert((reloco::is_sync_v<T> && ...),
                "log::scope: a sink may read a field on another thread, so its type must "
                "be Sync; give a pointer as a number");

protected:
  scope_fields(reloco::optional_ref<const scope_node> parent RELOCO_LIFETIMEBOUND,
               microfmt::string_view name RELOCO_LIFETIMEBOUND, log_field<T>... fields RELOCO_LIFETIMEBOUND) noexcept
      : scope_node(parent, name, &visit_all), fields_(fields...) {}
  ~scope_fields() = default;

private:
  static void visit_all(const scope_node &self, scope_node::visitor f) noexcept {
    RELOCO_UNSAFE("only the constructor passes visit_all to scope_node, whose object is then a scope_fields<T...>") {
      static_cast<const scope_fields &>(self).fields_.for_each([&f](const auto &one) noexcept { visit_field(one, f); });
    }
  }
  reloco::tuple<log_field<T>...> fields_;
};

} // namespace detail

/** @brief A logger with a context (see the file comment). It has the functions of a logger, for the
 * `MICROFMT_LOGGER_*` macros too. */
template <typename Logger, typename... T> class RELOCO_POINTER scope final : public detail::scope_fields<T...> {
public:
  scope(const Logger &logger RELOCO_LIFETIMEBOUND, microfmt::string_view name RELOCO_LIFETIMEBOUND,
        log_field<T>... fields RELOCO_LIFETIMEBOUND) noexcept
      : detail::scope_fields<T...>({}, name, fields...), logger_(logger) {}
  /** @brief A scope within @p outer. */
  template <typename... U>
  scope(const scope<Logger, U...> &outer RELOCO_LIFETIMEBOUND, microfmt::string_view name RELOCO_LIFETIMEBOUND,
        log_field<T>... fields RELOCO_LIFETIMEBOUND) noexcept
      : detail::scope_fields<T...>(reloco::optional_ref<const scope_node>(outer), name, fields...),
        logger_(outer.logger()) {}
  ~scope() = default;

  [[nodiscard]] const Logger &logger() const noexcept RELOCO_LIFETIMEBOUND { return logger_; }
  [[nodiscard]] bool should_log(level l) const noexcept { return logger_.should_log(l); }

  template <typename Format, typename... Args>
  void log_loc(reloco::call_location_ref loc, level lvl, const Format &fmt, const Args &...args) const noexcept {
    RELOCO_UNSAFE("fmt is a literal, a view or a NUL-terminated string") {
      logger_.log_in(*this, loc, lvl, as_format(fmt), args...);
    }
  }
  template <typename Format, typename... Args>
  void log(level lvl, const Format &fmt, const Args &...args) const noexcept {
    log_loc(reloco::call_location_ref::current(), lvl, fmt, args...);
  }
  template <typename Format, typename... Args> void trace(const Format &fmt, const Args &...args) const noexcept {
    log(level::trace, fmt, args...);
  }
  template <typename Format, typename... Args> void debug(const Format &fmt, const Args &...args) const noexcept {
    log(level::debug, fmt, args...);
  }
  template <typename Format, typename... Args> void info(const Format &fmt, const Args &...args) const noexcept {
    log(level::info, fmt, args...);
  }
  template <typename Format, typename... Args> void warn(const Format &fmt, const Args &...args) const noexcept {
    log(level::warn, fmt, args...);
  }
  template <typename Format, typename... Args> void error(const Format &fmt, const Args &...args) const noexcept {
    log(level::err, fmt, args...);
  }
  template <typename Format, typename... Args> void critical(const Format &fmt, const Args &...args) const noexcept {
    log(level::critical, fmt, args...);
  }

private:
  template <typename Provider>
  [[nodiscard]] static constexpr compile_string_holder<Provider>
  as_format(const compile_string_holder<Provider> &fmt) noexcept {
    return fmt;
  }
  [[nodiscard]] static constexpr microfmt::string_view
  as_format(microfmt::string_view fmt RELOCO_LIFETIMEBOUND) noexcept {
    return fmt;
  }

  const Logger &logger_;
};

template <typename Logger, typename... T>
scope(const Logger &, microfmt::string_view, log_field<T>...) -> scope<Logger, T...>;
template <typename Logger, typename... U, typename... T>
scope(const scope<Logger, U...> &, microfmt::string_view, log_field<T>...) -> scope<Logger, T...>;

} // namespace microfmt::log
