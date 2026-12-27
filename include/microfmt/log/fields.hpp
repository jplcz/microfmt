// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file fields.hpp
 * @brief Named values and the scopes that hold them, as a log sink sees them. Programs make them with `log/scope.hpp`.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/function_ref.hpp>
#include <reloco/optional_ref.hpp>
#include <reloco/send_sync.hpp>
#include <type_traits>

namespace microfmt::log {

/** @brief A name with a value of any type, for the time of one call. */
class RELOCO_POINTER field_ref {
public:
  enum class kind : std::uint8_t { boolean, signed_integer, unsigned_integer, text };
  using print_fn = reloco::function_ref<void(const sink &)>;

  field_ref(microfmt::string_view name RELOCO_LIFETIMEBOUND, kind k, std::uint64_t bits,
            print_fn print RELOCO_LIFETIMEBOUND) noexcept
      : name_(name), print_(print), bits_(bits), kind_(k) {}

  [[nodiscard]] microfmt::string_view name() const noexcept { return name_; }
  /** @brief How a structured sink should store the value: `text` for everything but numbers and `bool`. */
  [[nodiscard]] kind type() const noexcept { return kind_; }
  [[nodiscard]] bool as_bool() const noexcept { return bits_ != 0; }
  [[nodiscard]] std::int64_t as_signed() const noexcept { return static_cast<std::int64_t>(bits_); }
  [[nodiscard]] std::uint64_t as_unsigned() const noexcept { return bits_; }
  /** @brief Prints the value as `{}` does. */
  void print(const sink &out) const noexcept { print_(out); }

private:
  microfmt::string_view name_;
  print_fn print_;
  std::uint64_t bits_;
  kind kind_;
};

/** @brief One scope as a sink sees it: a name, fields and the scope around it. */
class RELOCO_POINTER scope_node {
public:
  using visitor = reloco::function_ref<void(const field_ref &)>;

  scope_node(const scope_node &) = delete;
  scope_node &operator=(const scope_node &) = delete;

  [[nodiscard]] microfmt::string_view name() const noexcept { return name_; }
  /** @brief The scope this one is in, if any. */
  [[nodiscard]] reloco::optional_ref<const scope_node> parent() const noexcept { return parent_; }
  /** @brief Calls @p f with every field, in order. */
  void visit(visitor f) const noexcept { visit_(*this, f); }

  /** @brief How many scopes there are from the outermost to this one. */
  [[nodiscard]] MICROFMT_API std::size_t depth() const noexcept;
  /** @brief The scope at @p level, 0 for the outermost; less than `depth()`. */
  [[nodiscard]] MICROFMT_API const scope_node &at(std::size_t level) const noexcept RELOCO_LIFETIMEBOUND;

protected:
  using visit_fn = void (*)(const scope_node &self, visitor f) noexcept;
  scope_node(reloco::optional_ref<const scope_node> outer RELOCO_LIFETIMEBOUND,
             microfmt::string_view name RELOCO_LIFETIMEBOUND, visit_fn fields) noexcept
      : name_(name), parent_(outer), visit_(fields) {}
  ~scope_node() = default;

private:
  microfmt::string_view name_;
  reloco::optional_ref<const scope_node> parent_;
  visit_fn visit_;
};

namespace detail {

/** @brief `conn{id=7}:request{path=/x}`, outermost first. */
MICROFMT_API void print_scopes(const scope_node &innermost, const sink &out) noexcept;

} // namespace detail

} // namespace microfmt::log

template <>
struct RELOCO_UNSAFE("it never changes, and log::scope takes only fields that are Sync")
    reloco::is_sync<microfmt::log::scope_node> : std::true_type {};

namespace microfmt {

/** @brief The scope and those around it: `conn{id=7}:request{path=/x}`. */
template <> struct formatter<log::scope_node> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(const log::scope_node &s, const sink &out) const noexcept { log::detail::print_scopes(s, out); }
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "fields.ipp"
#endif
