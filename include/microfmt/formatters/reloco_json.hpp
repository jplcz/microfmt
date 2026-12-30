// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file reloco_json.hpp
 * @brief Streams reloco's JSON and CBOR (`reloco/json.hpp`, `reloco/cbor.hpp`) into microfmt sinks.
 *
 * - `sink_data_target` / `hex_data_target`: `reloco::data_sink` targets that forward a reloco writer's output to a
 *   microfmt `sink` (as is, or as lowercase hex), so `reloco::json_writer` and `reloco::cbor_writer` can write to
 *   a UART, a log ring or a `buffer_sink` without building a `reloco::string`.
 * - `json_of(v)` / `cbor_of(v)`: format arguments that write a value reloco can serialize (a struct described with
 *   `RELOCO_JSON_FIELDS`, a container, a `reloco::json`, ...) as JSON text or CBOR. Nothing is allocated, except a
 *   temporary `json` for a type with only `to_json` hooks, from the `work` allocator.
 * - Formatters for `reloco::json` and `reloco::json_cref` (compact, or `{:N}` to indent by N) and
 *   `reloco::data_path`.
 *
 * @code
 * struct net_cfg { reloco::inline_string<16> name; std::uint16_t mtu; };
 * RELOCO_JSON_FIELDS(net_cfg, name, mtu)
 *
 * microfmt::format_to(out, "cfg={}", microfmt::json_of(cfg));      // cfg={"name":"eth0","mtu":1500}
 * microfmt::format_to(out, "{:2}", microfmt::json_of(cfg));        // indented by two spaces
 * microfmt::format_to(out, "cbor={:x}", microfmt::cbor_of(cfg));   // cbor=a2646e616d65...
 * microfmt::format_to(out, "{}", doc);                             // a reloco::json value
 * @endcode
 *
 * A microfmt sink cannot fail, so a value that fails to serialize part way (a hook that fails, an allocation for
 * a hooked type) leaves what was written so far. Use `reloco::write_json` or `reloco::write_cbor` where the error
 * matters.
 */

#include <microfmt/microfmt.hpp>
#include <reloco/cbor.hpp>
#include <reloco/json.hpp>

#include <cstddef>
#include <cstdint>

namespace microfmt {

/** @brief A `reloco::data_sink` target writing a reloco writer's bytes to a microfmt `sink`, unchanged. */
class MICROFMT_API_CLASS RELOCO_POINTER sink_data_target {
public:
  explicit constexpr sink_data_target(const sink &out) noexcept : out_(out) {}

  reloco::result<void> operator()(reloco::span<const std::byte> piece) const noexcept {
    reloco::data_event e;
    e.raw = piece;
    out_.write(e.text());
    return {};
  }

private:
  sink out_;
};

/** @brief A `reloco::data_sink` target writing a reloco writer's bytes to a microfmt `sink` as lowercase hex. */
class MICROFMT_API_CLASS RELOCO_POINTER hex_data_target {
public:
  explicit constexpr hex_data_target(const sink &out) noexcept : out_(out) {}

  reloco::result<void> operator()(reloco::span<const std::byte> piece) const noexcept {
    reloco::array<char, 64> buf{};
    std::size_t n = 0;
    for (const std::byte b : piece) {
      const auto v = static_cast<unsigned>(b);
      buf[n++] = digit(v >> 4U);
      buf[n++] = digit(v & 0xFU);
      if (n == buf.size()) {
        out_.write(reloco::string_view(reloco::span<const char>(buf).first(n)));
        n = 0;
      }
    }
    out_.write(reloco::string_view(reloco::span<const char>(buf).first(n)));
    return {};
  }

private:
  [[nodiscard]] static constexpr char digit(unsigned nibble) noexcept {
    return static_cast<char>(nibble < 10U ? '0' + nibble : 'a' + (nibble - 10U));
  }

  sink out_;
};

/** @brief Format argument from `json_of`: @p value as JSON text. */
template <typename T> struct RELOCO_POINTER json_data_view {
  const T &value;
  reloco::allocator_ref work;
};

/** @brief Format argument from `cbor_of`: @p value as CBOR, raw bytes or (`{:x}`) hex. */
template <typename T> struct RELOCO_POINTER cbor_data_view {
  const T &value;
  reloco::allocator_ref work;
};

/**
 * @brief Formats @p value as JSON: compact, or `{:N}` to indent by N spaces. @p work is for the temporary `json`
 * of a type with only `to_json`/`from_json` hooks (see `reloco::write_data`).
 */
template <typename T>
[[nodiscard]] constexpr json_data_view<T>
json_of(const T &value RELOCO_LIFETIMEBOUND,
        reloco::allocator_ref work RELOCO_LIFETIMEBOUND = reloco::default_allocator()) noexcept {
  return json_data_view<T>{value, work};
}
template <typename T> json_data_view<T> json_of(const T &&, reloco::allocator_ref = {}) = delete;

/**
 * @brief Formats @p value as CBOR: the raw bytes (for a binary transport), or `{:x}` for lowercase hex. @p work as
 * for `json_of`.
 */
template <typename T>
[[nodiscard]] constexpr cbor_data_view<T>
cbor_of(const T &value RELOCO_LIFETIMEBOUND,
        reloco::allocator_ref work RELOCO_LIFETIMEBOUND = reloco::default_allocator()) noexcept {
  return cbor_data_view<T>{value, work};
}
template <typename T> cbor_data_view<T> cbor_of(const T &&, reloco::allocator_ref = {}) = delete;

namespace detail {

/** @brief Parses a `{:N}` indent (digits; empty is compact). */
constexpr int parse_json_indent(format_parse_context &ctx) noexcept {
  int indent = -1;
  while (ctx.front() >= '0' && ctx.front() <= '9') {
    const int d = ctx.consume() - '0';
    indent = indent < 0 ? d : (indent < 100 ? indent * 10 + d : indent);
  }
  return indent;
}

} // namespace detail

template <typename T> struct formatter<json_data_view<T>> {
  int indent = -1;

  constexpr void parse(format_parse_context &ctx) noexcept { indent = detail::parse_json_indent(ctx); }

  void format(const json_data_view<T> &v, const sink &out) const noexcept {
    sink_data_target target(out);
    reloco::json_writer w(target, indent);
    (void)reloco::write_data(w, v.value, v.work);
  }
};

template <typename T> struct formatter<cbor_data_view<T>> {
  bool hex = false;

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.starts_with('x')) {
      ctx.consume();
      hex = true;
    }
  }

  void format(const cbor_data_view<T> &v, const sink &out) const noexcept {
    if (hex) {
      hex_data_target target(out);
      reloco::cbor_writer w(target);
      (void)reloco::write_data(w, v.value, v.work);
    } else {
      sink_data_target target(out);
      reloco::cbor_writer w(target);
      (void)reloco::write_data(w, v.value, v.work);
    }
  }
};

/** @brief Formats a `reloco::json` value as JSON text: compact, or `{:N}` to indent by N spaces. */
template <> struct formatter<reloco::json> {
  int indent = -1;

  constexpr void parse(format_parse_context &ctx) noexcept { indent = detail::parse_json_indent(ctx); }

  void format(const reloco::json &v, const sink &out) const noexcept {
    sink_data_target target(out);
    reloco::json_writer w(target, indent);
    (void)v.write(w);
  }
};

/**
 * @brief Formats a `reloco::json_cref` (what `doc["key"]` returns) like the value it refers to; a missing value
 * prints as `null`, as its `type()` reports.
 */
template <> struct formatter<reloco::json_cref> {
  formatter<reloco::json> value_formatter;

  constexpr void parse(format_parse_context &ctx) noexcept { value_formatter.parse(ctx); }

  void format(const reloco::json_cref &v, const sink &out) const noexcept {
    if (const auto j = v.try_get()) {
      value_formatter.format(j.value(), out);
    } else {
      out.write("null");
    }
  }
};

/** @brief Formats a `reloco::data_path` (a JSON Pointer such as `/addrs/1/prefix`); `...` marks a truncated one. */
template <> struct formatter<reloco::data_path> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const reloco::data_path &p, const sink &out) const noexcept {
    if (p.truncated()) {
      out.write("...");
    }
    out.write(p.view());
  }
};

} // namespace microfmt
