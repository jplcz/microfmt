// SPDX-FileCopyrightText: 2027 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file test.hpp
 * @brief The unit tests of `reloco/test.hpp`, whose failures print every value that microfmt can format.
 *
 * @code
 * #include <microfmt/test.hpp>
 *
 * RELOCO_TEST(registers, after_reset) {
 *   RELOCO_CHECK_EQ(read_control(), control{.on = true});              // printed by formatter<control>
 *   MICROFMT_CHECK_FMT("0x0000002a", "{:#010x}", 42);                  // what is formatted, as a text
 * }
 * @endcode
 *
 * All macros are those of reloco, and a file without this header can be in the same program. What a check prints:
 *
 * - numbers, texts, errors, pointers and enums without a formatter: as reloco does;
 * - bytes in hex, and as a hexdump if there are more than 16;
 * - what is inside of ranges, optionals, results and tuples: as it would be alone;
 * - anything else by its `reloco::Debug`, its `microfmt::formatter` or its `reloco::Display`, the first that there is;
 * - what has none of them by its size, never by its bytes.
 *
 * A file prints a type with a formatter only if it includes that. Do so in all files that compare the type: put the
 * formatter next to it. A `reloco::test::show` goes before all others, for a type that a test should print otherwise.
 *
 * `MICROFMT_TEST_MAIN()` of test_main.hpp is a `main` that prints in colours.
 */

#include "microfmt.hpp"

#include <reloco/fmt.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/span.hpp>
#include <reloco/string.hpp>
#include <reloco/string_view.hpp>
#include <reloco/test.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <tuple>
#include <type_traits>
#include <utility>

namespace microfmt::test {

/** @brief A sink that writes into the text of a failure. */
[[nodiscard]] inline sink as_sink(const reloco::test::output &out RELOCO_LIFETIMEBOUND) noexcept {
  return sink::to<&reloco::test::output::text>(out);
}

namespace detail {

/** @brief Whether there is some way to format @p T. */
template <typename T>
inline constexpr bool can_format =
    reloco::has_debug_v<T> || microfmt::detail::has_formatter_v<T> || reloco::has_display_v<T>;

/** @brief Bytes that lie one behind the other. `char` is none: that is text. */
template <typename T, typename = void> inline constexpr bool is_bytes = false;
template <typename T>
inline constexpr bool is_bytes<
    T, std::void_t<decltype(std::data(std::declval<const T &>())), decltype(std::size(std::declval<const T &>()))>> =
    std::is_same_v<std::remove_cv_t<std::remove_pointer_t<decltype(std::data(std::declval<const T &>()))>>,
                   std::byte> ||
    std::is_same_v<std::remove_cv_t<std::remove_pointer_t<decltype(std::data(std::declval<const T &>()))>>,
                   std::uint8_t>;

/** @brief `unique_ptr`, `rc` and the like: what they point to may have no formatter, and is not what is compared. */
template <typename T, typename = void> inline constexpr bool is_smart_pointer = false;
template <typename T>
inline constexpr bool is_smart_pointer<
    T, std::void_t<decltype(*std::declval<const T &>()), decltype(static_cast<bool>(std::declval<const T &>())),
                   std::enable_if_t<std::is_pointer_v<decltype(std::declval<const T &>().get())>>>> = true;

template <typename T, typename = void> inline constexpr bool is_tuple = false;
template <typename T> inline constexpr bool is_tuple<T, std::void_t<decltype(std::tuple_size<T>::value)>> = true;

/** @brief Up to 16 bytes as `[de ad]`, more as a hexdump of its own lines. */
MICROFMT_API void write_bytes(const reloco::test::output &out, reloco::span<const std::byte> bytes) noexcept;

/** @brief A text that grows, in the memory of a test. */
class RELOCO_OWNER text_collector {
public:
  explicit text_collector(reloco::allocator_ref memory RELOCO_LIFETIMEBOUND) noexcept : text_(memory) {}

  void append(reloco::string_view piece) noexcept { complete_ = complete_ && text_.try_append(piece).has_value(); }
  /** @brief False if there was no memory for some of it. */
  [[nodiscard]] bool complete() const noexcept { return complete_; }
  [[nodiscard]] reloco::string_view view() const noexcept RELOCO_LIFETIMEBOUND { return text_.view(); }
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&text_collector::append>(*this); }

private:
  reloco::string text_;
  bool complete_{true};
};

} // namespace detail

/** @brief How the checks of a file with this header print values; see the file comment. */
struct printer : reloco::test::basic_printer<printer> {
  template <typename T> static void print(const reloco::test::output &out, const T &value) noexcept {
    using base = reloco::test::basic_printer<printer>;
    using plain = std::remove_cv_t<T>;
    namespace kind = reloco::test::detail;
    if constexpr (kind::has_show<plain> || kind::is_text<plain> || kind::is_number<plain> ||
                  std::is_same_v<plain, bool> || std::is_same_v<plain, std::byte> || std::is_same_v<plain, error> ||
                  std::is_pointer_v<plain> || std::is_null_pointer_v<plain> || kind::is_result<plain> ||
                  kind::is_optional<plain>) {
      base::print(out, value);
    } else if constexpr (detail::is_bytes<plain>) {
      RELOCO_UNSAFE("data() and size() of a container belong together") {
        detail::write_bytes(out, reloco::span(std::data(value), std::size(value)).as_bytes());
      }
    } else if constexpr (kind::is_range<plain>) {
      base::print(out, value);
    } else if constexpr (detail::is_tuple<plain>) {
      print_tuple(out, value, std::make_index_sequence<std::tuple_size_v<plain>>());
    } else if constexpr (detail::is_smart_pointer<plain>) {
      base::print(out, value.get());
    } else if constexpr (detail::can_format<plain>) {
      microfmt::format_to(as_sink(out), "{}", microfmt::as_debug(value));
    } else {
      base::print(out, value);
    }
  }

private:
  using error = reloco::error;

  template <typename T, std::size_t... I>
  static void print_tuple(const reloco::test::output &out, const T &value, std::index_sequence<I...>) noexcept {
    using std::get;
    out.text("(");
    ((out.text(I == 0 ? reloco::string_view() : reloco::string_view(", ")), print(out, get<I>(value))), ...);
    out.text(")");
  }
};

/** @brief What `MICROFMT_CHECK_FMT` does. */
template <typename... Args>
bool check_format(const reloco::test::context &t, reloco::test::place where, reloco::string_view expected,
                  reloco::string_view format, const Args &...args) noexcept {
  detail::text_collector got(t.calm_allocator());
  microfmt::format_to(got.as_sink(), format, args...);
  if (!got.complete()) {
    const auto why = [](const reloco::test::output &out) noexcept { out.text("there is no memory for the text"); };
    t.fail_with(where, " cannot be compared: ", why);
    return false;
  }
  return t.compare<printer, reloco::test::op::equal>(where, expected, got.view());
}

} // namespace microfmt::test

#undef RELOCO_TEST_PRINTER
#define RELOCO_TEST_PRINTER ::microfmt::test::printer

/** @def MICROFMT_CHECK_FMT(expected, format, ...)
 * @brief `MICROFMT_CHECK_FMT("0x2a", "{:#x}", 42)`: what the values are formatted to. Texts of several lines that
 * differ are printed as a patch. It gives a `bool`. */
#define MICROFMT_CHECK_FMT(expected, ...)                                                                              \
  ::microfmt::test::check_format(t, {__FILE__, __LINE__, #expected ", format(" #__VA_ARGS__ ")"}, expected, __VA_ARGS__)
/** @brief The same, and ends the function if it fails. */
#define MICROFMT_REQUIRE_FMT(...) RELOCO_DETAIL_REQUIRE(MICROFMT_CHECK_FMT(__VA_ARGS__))

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "test.ipp"
#endif
