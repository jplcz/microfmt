// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/**
 * @file printf.hpp
 * @brief Type-safe `printf` family: C `%` format strings, variadic templates instead of `va_list`.
 *
 * `printf_to(out, "%-8s|%5.2f|%#x", name, ratio, mask)` writes into any `microfmt::sink`. Every argument keeps its
 * real type, so `%d` works for any integer width and a wrong category (say `%d` with a string) is reported in the
 * result instead of being undefined behaviour. `%n` is rejected. Floating-point conversions appear when
 * `formatters/floating.hpp` is included (using a `double` argument without it fails to compile, exactly as with
 * `format_to`). Built on top: `snprintf`, `printf_as<Container>`; `printf_stdio.hpp` adds `printf`/`fprintf`.
 * Guide: docs/printf.md.
 */

#include "microfmt.hpp"
#include "sinks/c_string_span_sink.hpp"
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <reloco/int_ops.hpp>
#include <reloco/span.hpp>
#include <reloco/static_ref.hpp>
#include <reloco/value_ptr.hpp>
#include <type_traits>

namespace microfmt {

/** @brief Why a printf call stopped or complained. */
enum class printf_errc : std::uint8_t {
  ok,            ///< Everything was formatted.
  bad_spec,      ///< Malformed `%` specification (unknown conversion, truncated format, mixed positional/sequential).
  too_few_args,  ///< A conversion (or `*`) needed an argument that was not supplied.
  too_many_args, ///< Sequential mode only: arguments were left over. Output is complete.
  type_mismatch, ///< The argument's type cannot be printed by that conversion (for example `%d` with a string).
  unsupported,   ///< `%n`: writing through a pointer is deliberately not available.
};

/** @brief Outcome of a printf call. */
struct printf_result {
  std::size_t written{0};             ///< Bytes produced for the sink (the full length, even if a buffer truncated it).
  printf_errc error{printf_errc::ok}; ///< `ok`, or the first problem found.
  std::size_t offset{0};              ///< Byte offset of the offending `%` in the format string when @ref error is set.

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return error == printf_errc::ok; }
};

namespace detail {

/** @brief Which printf conversions an argument type can satisfy (bit mask). */
enum printf_kind : std::uint8_t {
  pk_none = 0,
  pk_int = 1,   ///< integers, `bool`, characters, enums: `d i u x X o b B c` (and `*`)
  pk_text = 2,  ///< `char` pointers/arrays and string-like classes: `s`
  pk_ptr = 4,   ///< pointers and `nullptr`: `p`
  pk_float = 8, ///< `float`/`double`/`long double`: `f F e E g G a A`
};

/** @brief An integer argument widened to 64 bits, remembering its original width and signedness. */
struct printf_int_value {
  std::uint64_t raw{0}; ///< Bit pattern of the value in its own width, zero-extended.
  bool is_signed{false};
  unsigned bits{0};
};

class printf_arg;

/**
 * @brief Accessors for one canonical argument type (see @ref printf_canonical). Each reads the argument as that
 * type: only `printf_arg::of` pairs an argument with its ops.
 */
struct printf_ops {
  std::uint8_t kinds;
  std::uint8_t int_bits; ///< Width in bits of an integer argument (8/16/32/64); 0 when the type is not an integer.
  bool int_signed;
  microfmt::string_view (*get_text)(const printf_arg &) noexcept;
  std::uintptr_t (*get_ptr)(const printf_arg &) noexcept;
  format_fn_t format_float;
};

/**
 * @brief A borrowed argument: where it lives, how to read it, and the extent of a `char` array.
 *
 * Made only by `of`, which pairs the argument's address with the ops of its canonical type, so the ops may read it
 * as that type.
 */
class RELOCO_POINTER printf_arg {
public:
  /** @brief Borrows @p value. */
  template <typename T> [[nodiscard]] static printf_arg of(const T &value RELOCO_LIFETIMEBOUND) noexcept;

  /** @brief How the argument is read. */
  [[nodiscard]] const printf_ops &ops() const noexcept { return ops_.get(); }

  /** @brief Element count of a `char` array argument (the text may stop earlier, at a NUL); else 0. */
  [[nodiscard]] std::size_t extent() const noexcept { return extent_; }

  /** @brief The argument's address: its ops read it as the canonical type `of` was given. */
  [[nodiscard]] const void *erased() const noexcept { return value_.get(); }

private:
  RELOCO_UNSAFE("callers pass the ops of the canonical type of the object at value")
  printf_arg(const void *value RELOCO_LIFETIMEBOUND, reloco::static_ref<const printf_ops> ops,
             std::size_t extent) noexcept
      : value_(value), ops_(ops), extent_(extent) {}

  value_ptr<const void> value_;
  reloco::static_ref<const printf_ops> ops_;
  std::size_t extent_;
};

/** Marker for `char` array arguments; the accessor reads the extent from @ref printf_arg instead of a template. */
struct printf_char_array {};

/**
 * Maps every argument type onto a small set of canonical types, so one accessor set serves many types:
 * all integers (and enums) of the same size and signedness share one, all object pointers share `const void *`,
 * `char` pointers share `const char *`, and every `char` array shares @ref printf_char_array. Only string-like
 * classes and the floating-point types keep their own entry (each needs its own conversion/formatter).
 */
template <typename T, typename = void> struct printf_canonical {
  using type = T;
};
template <typename T> struct printf_canonical<T, std::enable_if_t<std::is_enum_v<T>>> {
  using type = typename printf_canonical<std::underlying_type_t<T>>::type;
};
template <typename T>
struct printf_canonical<T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool> && (sizeof(T) <= 8)>> {
  using type = typename sized_int<sizeof(T), std::is_signed_v<T>>::type;
};
template <typename T> struct printf_canonical<T *, std::enable_if_t<std::is_object_v<T> || std::is_void_v<T>>> {
  using type = std::conditional_t<std::is_same_v<std::remove_cv_t<T>, char>, const char *, const void *>;
};
template <typename T, std::size_t N>
struct printf_canonical<T[N], std::enable_if_t<std::is_same_v<std::remove_cv_t<T>, char>>> {
  using type = printf_char_array;
};
template <typename T> using printf_canonical_t = typename printf_canonical<std::remove_cv_t<T>>::type;

/**
 * Everything about argument access that does not depend on the argument type lives here, in a non-template base, so it
 * is compiled once instead of once per instantiated argument type.
 */
struct printf_ops_common {
  /** Widens the integer argument @p a (its width and signedness come from its @ref printf_ops entry). */
  MICROFMT_API static void read_int(const printf_arg &a, printf_int_value &v) noexcept;

  /** The text of a `char` array argument, stopping at the first NUL or at the array's extent. */
  MICROFMT_API static microfmt::string_view char_array_text(const printf_arg &a) noexcept;

  static microfmt::string_view cstr_text(const printf_arg &a) noexcept {
    RELOCO_UNSAFE("printf_arg::of pairs these ops only with a const char *; as with C's %s, it is null or a "
                  "NUL-terminated string (a literal, or one unsafe code vouched for), alive for the call") {
      const char *s = *static_cast<const char *const *>(a.erased());
      return s == nullptr ? microfmt::string_view("(null)") : microfmt::string_view(s);
    }
  }

  // Only the address of a pointer is ever printed.
  static std::uintptr_t cstr_address(const printf_arg &a) noexcept {
    RELOCO_UNSAFE("printf_arg::of pairs these ops only with a const char *; only its address is read") {
      return reinterpret_cast<std::uintptr_t>(*static_cast<const char *const *>(a.erased()));
    }
  }

  static std::uintptr_t void_ptr_address(const printf_arg &a) noexcept {
    RELOCO_UNSAFE("printf_arg::of pairs these ops only with a const void *; only its address is read") {
      return reinterpret_cast<std::uintptr_t>(*static_cast<const void *const *>(a.erased()));
    }
  }

  static std::uintptr_t null_address(const printf_arg &) noexcept { return 0; }
};

inline constexpr printf_ops printf_no_ops{pk_none, 0, false, nullptr, nullptr, nullptr};
inline constexpr printf_ops printf_bool_ops{pk_int, 8, false, nullptr, nullptr, nullptr};
// Not constexpr: under MICROFMT_SHARED the address of an out-of-line function is not a constant expression.
inline const printf_ops printf_char_array_ops{pk_text, 0, false, &printf_ops_common::char_array_text, nullptr, nullptr};
inline constexpr printf_ops printf_cstr_ops{
    pk_text | pk_ptr, 0, false, &printf_ops_common::cstr_text, &printf_ops_common::cstr_address, nullptr};
inline constexpr printf_ops printf_void_ptr_ops{pk_ptr, 0, false, nullptr, &printf_ops_common::void_ptr_address,
                                                nullptr};
inline constexpr printf_ops printf_nullptr_ops{pk_ptr, 0, false, nullptr, &printf_ops_common::null_address, nullptr};

/** Only what really depends on the canonical type @p T: reading an integer, converting a string class, a float
 * formatter. */
template <typename T> struct printf_ops_for : printf_ops_common {
private:
  static constexpr bool is_int = std::is_integral_v<T> && !std::is_same_v<T, bool> && sizeof(T) <= 8;
#ifdef RELOCO_ENABLE_FLOAT
  static constexpr bool is_float = std::is_floating_point_v<T>;
#else
  static constexpr bool is_float = false;
#endif
  static constexpr bool is_fn_ptr =
      std::is_pointer_v<T> && !std::is_same_v<T, const char *> && !std::is_same_v<T, const void *>;
  static constexpr bool is_string_like = !std::is_pointer_v<T> && !std::is_integral_v<T> && !std::is_enum_v<T> &&
                                         !is_float && !std::is_null_pointer_v<T> &&
                                         !std::is_same_v<T, printf_char_array> &&
                                         std::is_convertible_v<const T &, microfmt::string_view>;

  static microfmt::string_view string_thunk(const printf_arg &a) noexcept {
    RELOCO_UNSAFE("printf_arg::of pairs these ops only with a T") {
      return static_cast<microfmt::string_view>(*static_cast<const T *>(a.erased()));
    }
  }

  static std::uintptr_t fn_ptr_thunk(const printf_arg &a) noexcept {
    RELOCO_UNSAFE("printf_arg::of pairs these ops only with a T; only the function's address is read") {
      return reinterpret_cast<std::uintptr_t>(*static_cast<const T *>(a.erased()));
    }
  }

  static constexpr printf_ops make() noexcept {
    if constexpr (is_int) {
      return printf_ops{pk_int, static_cast<std::uint8_t>(sizeof(T) * 8U), std::is_signed_v<T>, nullptr, nullptr,
                        nullptr};
    } else if constexpr (is_string_like) {
      return printf_ops{pk_text, 0, false, &string_thunk, nullptr, nullptr};
    } else if constexpr (is_float) {
      return printf_ops{pk_float, 0,       false,
                        nullptr,  nullptr, &format_type_thunk<microfmt_remove_cvref_t<fix_type_t<T>>>};
    } else if constexpr (is_fn_ptr) {
      return printf_ops{pk_ptr, 0, false, nullptr, &fn_ptr_thunk, nullptr};
    } else {
      return printf_no_ops;
    }
  }

  static constexpr printf_ops own = make();

public:
  /** Kind mask of @p T, usable in constant expressions (the shared tables above are not constexpr). */
  [[nodiscard]] static constexpr std::uint8_t kinds() noexcept {
    if constexpr (std::is_same_v<T, bool>) {
      return pk_int;
    } else if constexpr (std::is_same_v<T, printf_char_array>) {
      return pk_text;
    } else if constexpr (std::is_same_v<T, const char *>) {
      return pk_text | pk_ptr;
    } else if constexpr (std::is_same_v<T, const void *> || std::is_null_pointer_v<T>) {
      return pk_ptr;
    } else {
      return own.kinds;
    }
  }

  [[nodiscard]] static constexpr reloco::static_ref<const printf_ops> get() noexcept {
    using ref = reloco::static_ref<const printf_ops>;
    if constexpr (std::is_same_v<T, bool>) {
      return ref::of<printf_bool_ops>();
    } else if constexpr (std::is_same_v<T, printf_char_array>) {
      return ref::of<printf_char_array_ops>();
    } else if constexpr (std::is_same_v<T, const char *>) {
      return ref::of<printf_cstr_ops>();
    } else if constexpr (std::is_same_v<T, const void *>) {
      return ref::of<printf_void_ptr_ops>();
    } else if constexpr (std::is_null_pointer_v<T>) {
      return ref::of<printf_nullptr_ops>();
    } else {
      return ref::of<own>();
    }
  }
};

template <typename T> printf_arg printf_arg::of(const T &value RELOCO_LIFETIMEBOUND) noexcept {
  constexpr std::size_t extent = std::is_array_v<T> ? std::extent_v<T> : 0;
  RELOCO_UNSAFE("the ops are those of T's canonical type, which every T converts to as printf_canonical maps it") {
    return printf_arg(std::addressof(value), printf_ops_for<printf_canonical_t<T>>::get(), extent);
  }
}

/** @brief One parsed `%...` conversion. */
struct printf_spec {
  bool left{false};
  bool plus{false};
  bool space{false};
  bool alt{false};
  bool zero{false};
  bool width_star{false};
  bool prec_star{false};
  bool has_prec{false};
  std::size_t width{0};
  std::size_t prec{0};
  std::size_t position{0}; ///< 1-based `%N$` position; 0 = sequential.
  char conv{'\0'};
};

/** Compile-time-capable parser and checker for printf format strings; none of it depends on the argument types. */
struct printf_syntax {
  /** @brief Largest width/precision honoured; larger values saturate. Bounds the work a hostile format can cause. */
  static constexpr std::size_t max_field = 65535;

  [[nodiscard]] static constexpr std::size_t digit_accumulate(std::size_t value, char digit) noexcept {
    const std::size_t next = std::min(value, max_field) * 10U + static_cast<std::size_t>(digit - '0');
    return next > max_field ? max_field : next;
  }

  [[nodiscard]] static constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

  [[nodiscard]] static constexpr char char_at(microfmt::string_view s, std::size_t i) noexcept {
    return i < s.size() ? s[i] : '\0';
  }

  [[nodiscard]] static constexpr std::uint8_t kind_for(char conv) noexcept {
    switch (conv) {
    case 'd':
    case 'i':
    case 'u':
    case 'x':
    case 'X':
    case 'o':
    case 'b':
    case 'B':
    case 'c':
      return pk_int;
    case 's':
      return pk_text;
    case 'p':
      return pk_ptr;
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G':
    case 'a':
    case 'A':
      return pk_float;
    default:
      return pk_none;
    }
  }

  /**
   * Parses the specification that starts right after a `%` at @p i; on success @p i points past the conversion.
   * Length modifiers (`hh h l ll z j t L q`) are consumed and ignored: the argument's real type decides.
   */
  [[nodiscard]] static constexpr printf_errc parse(microfmt::string_view fmt, std::size_t &i,
                                                   printf_spec &spec) noexcept {
    std::size_t j = i;
    std::size_t number = 0;
    while (is_digit(char_at(fmt, j))) {
      number = digit_accumulate(number, fmt[j]);
      ++j;
    }
    if (j > i && char_at(fmt, j) == '$') {
      if (number == 0) {
        return printf_errc::bad_spec;
      }
      spec.position = number;
      i = j + 1;
    }

    for (bool more = true; more;) {
      switch (char_at(fmt, i)) {
      case '-':
        spec.left = true;
        break;
      case '+':
        spec.plus = true;
        break;
      case ' ':
        spec.space = true;
        break;
      case '#':
        spec.alt = true;
        break;
      case '0':
        spec.zero = true;
        break;
      default:
        more = false;
        break;
      }
      if (more) {
        ++i;
      }
    }

    if (char_at(fmt, i) == '*') {
      spec.width_star = true;
      ++i;
    } else {
      while (is_digit(char_at(fmt, i))) {
        spec.width = digit_accumulate(spec.width, fmt[i]);
        ++i;
      }
    }

    if (char_at(fmt, i) == '.') {
      ++i;
      spec.has_prec = true;
      if (char_at(fmt, i) == '*') {
        spec.prec_star = true;
        ++i;
      } else {
        while (is_digit(char_at(fmt, i))) {
          spec.prec = digit_accumulate(spec.prec, fmt[i]);
          ++i;
        }
      }
    }

    for (;;) {
      const char c = char_at(fmt, i);
      if (c == 'h' || c == 'l' || c == 'j' || c == 'z' || c == 't' || c == 'L' || c == 'q') {
        ++i;
      } else {
        break;
      }
    }

    if (i >= fmt.size()) {
      return printf_errc::bad_spec;
    }
    spec.conv = fmt[i++];
    if (spec.conv == 'n') {
      return printf_errc::unsupported;
    }
    if (spec.conv != '%' && kind_for(spec.conv) == pk_none) {
      return printf_errc::bad_spec;
    }
    return printf_errc::ok;
  }

  /**
   * Checks a format string against the kinds of the arguments it will receive, without printing anything. Used for
   * the compile-time-checked overload; mirrors the rules of @ref vprintf_to.
   */
  [[nodiscard]] static constexpr printf_result check(microfmt::string_view fmt, microfmt::string_view kinds) noexcept {
    const std::size_t count = kinds.size();
    std::size_t next = 0;
    bool positional = false;
    bool sequential = false;
    std::size_t i = 0;
    while (i < fmt.size()) {
      if (fmt[i] != '%') {
        ++i;
        continue;
      }
      const std::size_t at = i;
      ++i;
      printf_spec spec{};
      const printf_errc status = parse(fmt, i, spec);
      if (status != printf_errc::ok) {
        return printf_result{0, status, at};
      }
      if (spec.conv == '%') {
        continue;
      }
      auto need = [&](std::size_t index, std::uint8_t wanted) constexpr noexcept -> printf_errc {
        if (index >= count) {
          return printf_errc::too_few_args;
        }
        return (static_cast<std::uint8_t>(kinds[index]) & wanted) != 0 ? printf_errc::ok : printf_errc::type_mismatch;
      };
      if (spec.position != 0) {
        if (sequential || spec.width_star || spec.prec_star) {
          return printf_result{0, printf_errc::bad_spec, at};
        }
        positional = true;
        const printf_errc e = need(spec.position - 1, kind_for(spec.conv));
        if (e != printf_errc::ok) {
          return printf_result{0, e, at};
        }
        continue;
      }
      if (positional) {
        return printf_result{0, printf_errc::bad_spec, at};
      }
      sequential = true;
      if (spec.width_star) {
        const printf_errc e = need(next++, pk_int);
        if (e != printf_errc::ok) {
          return printf_result{0, e, at};
        }
      }
      if (spec.prec_star) {
        const printf_errc e = need(next++, pk_int);
        if (e != printf_errc::ok) {
          return printf_result{0, e, at};
        }
      }
      const printf_errc e = need(next++, kind_for(spec.conv));
      if (e != printf_errc::ok) {
        return printf_result{0, e, at};
      }
    }
    if (!positional && next < count) {
      return printf_result{0, printf_errc::too_many_args, fmt.size()};
    }
    return printf_result{};
  }
};

template <typename... Args> struct printf_kind_table {
  // One character per argument holding its kind mask, so the non-template checker can take it as a string_view.
  static constexpr microfmt::array<char, sizeof...(Args) == 0 ? 1 : sizeof...(Args)> value{
      static_cast<char>(printf_ops_for<printf_canonical_t<Args>>::kinds())...};
};

} // namespace detail

/**
 * @brief Type-erased printf engine: formats @p fmt with already type-erased @p args into @p out.
 *
 * Prefer @ref printf_to. Stops at the first problem; whatever was produced before it stays in the sink.
 */
[[nodiscard]] MICROFMT_API printf_result vprintf_to(const sink &out, microfmt::string_view fmt,
                                                    reloco::span<const detail::printf_arg> args) noexcept;

/** @brief Non-template engine behind @ref snprintf: formats into @p buf, truncating and NUL-terminating. */
[[nodiscard]] MICROFMT_API printf_result vsnprintf(reloco::span<char> buf, microfmt::string_view fmt,
                                                   reloco::span<const detail::printf_arg> args) noexcept;

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "printf.ipp"
#endif

/**
 * @brief Writes the printf-formatted arguments to @p out.
 *
 * Why: printf format strings are everywhere (C code, config files, muscle memory). This keeps the syntax and
 * removes the hazards: argument types are known, so a mismatch is an error code, never undefined behaviour.
 */
template <typename... Args>
RELOCO_ALWAYS_INLINE inline printf_result printf_to(const sink &out, microfmt::string_view fmt,
                                                    const Args &...args) noexcept {
  if constexpr (sizeof...(Args) == 0) {
    return vprintf_to(out, fmt, {});
  } else {
    const microfmt::array<detail::printf_arg, sizeof...(Args)> table{{detail::printf_arg::of(args)...}};
    return vprintf_to(out, fmt, reloco::span<const detail::printf_arg>(table.data(), table.size()));
  }
}

/**
 * @brief Compile-time checked variant: pass `MICROFMT_STRING("...")` to turn a bad format string, a missing or extra
 * argument, or a conversion/argument type mismatch into a build error.
 */
template <typename StrProvider, typename... Args>
inline printf_result printf_to(const sink &out, compile_string_holder<StrProvider>, const Args &...args) noexcept {
  constexpr printf_result checked = detail::printf_syntax::check(
      StrProvider::get(), microfmt::string_view(detail::printf_kind_table<Args...>::value.data(), sizeof...(Args)));
  static_assert(checked.error == printf_errc::ok, "invalid printf format string or arguments");
  return printf_to(out, StrProvider::get(), args...);
}

/**
 * @brief Bounded `snprintf`: writes at most `buf.size() - 1` characters and always NUL-terminates (when the buffer is
 * not empty). `written` in the result is the length the full output needs, like C's return value.
 */
template <typename... Args>
RELOCO_ALWAYS_INLINE inline printf_result snprintf(reloco::span<char> buf, microfmt::string_view fmt,
                                                   const Args &...args) noexcept {
  if constexpr (sizeof...(Args) == 0) {
    return vsnprintf(buf, fmt, {});
  } else {
    const microfmt::array<detail::printf_arg, sizeof...(Args)> table{{detail::printf_arg::of(args)...}};
    return vsnprintf(buf, fmt, reloco::span<const detail::printf_arg>(table.data(), table.size()));
  }
}

/** @brief C-style spelling of @ref snprintf taking a pointer and a size. */
template <typename... Args>
RELOCO_ALWAYS_INLINE inline printf_result snprintf(char *buf, std::size_t size, microfmt::string_view fmt,
                                                   const Args &...args) noexcept {
  RELOCO_UNSAFE("the caller passes size writable characters at buf") {
    return snprintf(reloco::span<char>(buf, size), fmt, args...);
  }
}

/**
 * @brief Formats into a freshly built container (for example `std::string`), the safe stand-in for `sprintf` into a
 * buffer of unknown size. A format error ends the output at that point.
 */
template <typename Container, typename... Args>
[[nodiscard]] inline Container
// std container allocation may throw (std-interop contract)
printf_as(microfmt::string_view fmt, const Args &...args) {
  Container result;
  iterator_sink<decltype(std::back_inserter(result))> target(std::back_inserter(result));
  static_cast<void>(printf_to(target.as_sink(), fmt, args...));
  return result;
}

} // namespace microfmt
