// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file printf.ipp @brief Out-of-line body of the printf engine (vprintf_to and its field emitters; see
 * printf.hpp). Included from printf.hpp itself, guarded on MICROFMT_SHARED_PROVIDE_DEFINITIONS (see
 * microfmt/detail/compat.hpp): once in every header-only build, and once more from the single translation unit that
 * builds a MICROFMT_SHARED library (see microfmt_compile.hpp). Never included directly. */

namespace detail {

// Reads an integer argument as the unsigned type of its width; its ops say which.
template <typename U> inline std::uint64_t printf_load(const printf_arg &a) noexcept {
  RELOCO_UNSAFE("printf_arg::of pairs integer ops of this width only with an integer (or bool, or enum) of it, "
                "which may be read as the unsigned type of that width") {
    return *static_cast<const U *>(a.erased());
  }
}

MICROFMT_API void printf_ops_common::read_int(const printf_arg &a, printf_int_value &v) noexcept {
  v.bits = a.ops().int_bits;
  v.is_signed = a.ops().int_signed;
  switch (a.ops().int_bits) {
  case 8:
    v.raw = printf_load<std::uint8_t>(a);
    break;
  case 16:
    v.raw = printf_load<std::uint16_t>(a);
    break;
  case 32:
    v.raw = printf_load<std::uint32_t>(a);
    break;
  default:
    v.raw = printf_load<std::uint64_t>(a);
    break;
  }
}

MICROFMT_API microfmt::string_view printf_ops_common::char_array_text(const printf_arg &a) noexcept {
  reloco::span<const char> chars;
  RELOCO_UNSAFE("printf_arg::of pairs these ops only with a char array of extent() elements") {
    chars = reloco::span<const char>(static_cast<const char *>(a.erased()), a.extent());
  }
  // The array need not be NUL-terminated; never read past its extent.
  std::size_t n = 0;
  for (const char c : chars) {
    if (c == '\0') {
      break;
    }
    ++n;
  }
  return microfmt::string_view(chars.first(n));
}

/** @brief Counts and forwards everything written, so callers learn the full length even when a buffer truncates. */
class RELOCO_POINTER printf_counter {
public:
  explicit printf_counter(sink inner RELOCO_LIFETIMEBOUND) noexcept : inner_(inner) {}

  void write(microfmt::string_view sv) noexcept {
    count_ += sv.size();
    inner_.write(sv);
  }

  [[nodiscard]] std::size_t count() const noexcept { return count_; }

private:
  sink inner_;
  std::size_t count_{0};
};

/** @brief Small stack buffer used to hold one converted field when it has to be padded on the right. */
struct printf_capture {
  microfmt::array<char, 640> data{};
  std::size_t size{0};

  // Keeps what fits; the rest of an oversized field is cut.
  void write(microfmt::string_view sv) noexcept {
    for (const char c : sv) {
      if (size < data.size()) {
        data[size++] = c;
      }
    }
  }
};

inline microfmt::string_view printf_digits(bool upper) noexcept {
  return upper ? "0123456789ABCDEF" : "0123456789abcdef";
}

// The engine below works with fixed stack buffers and `string_view`s over them; every index is bounds-checked by
// construction (digit counts are bounded by the buffer size, copies by the written length).

inline void printf_pad(const sink &out, char ch, std::size_t n) noexcept {
  while (n > 0) {
    out.put(ch);
    --n;
  }
}

/** Writes `prefix`, `zeros` zero digits, then `body`, padded with spaces to the field width. */
inline void printf_emit_field(const sink &out, const printf_spec &spec, microfmt::string_view prefix, std::size_t zeros,
                              microfmt::string_view body) noexcept {
  const std::size_t total = reloco::saturating_sum(prefix.size(), zeros, body.size());
  const std::size_t pad = spec.width > total ? spec.width - total : 0;
  if (!spec.left) {
    printf_pad(out, ' ', pad);
  }
  out.write(prefix);
  printf_pad(out, '0', zeros);
  out.write(body);
  if (spec.left) {
    printf_pad(out, ' ', pad);
  }
}

inline void printf_emit_integer(const sink &out, const printf_spec &spec, const printf_int_value &value) noexcept {
  const char conv = spec.conv;
  const bool is_signed_conv = conv == 'd' || conv == 'i';
  unsigned base = 10;
  bool upper = false;
  if (conv == 'x' || conv == 'X') {
    base = 16;
    upper = conv == 'X';
  } else if (conv == 'o') {
    base = 8;
  } else if (conv == 'b' || conv == 'B') {
    base = 2;
  }

  std::uint64_t magnitude = value.raw;
  bool negative = false;
  if (is_signed_conv && value.is_signed && value.bits > 0 && value.bits < 64) {
    const unsigned shift = 64U - value.bits;
    const auto extended = static_cast<std::int64_t>(value.raw << shift) >> shift;
    negative = extended < 0;
    magnitude =
        negative ? std::uint64_t{0} - static_cast<std::uint64_t>(extended) : static_cast<std::uint64_t>(extended);
  } else if (is_signed_conv && value.is_signed && value.bits == 64) {
    const auto extended = static_cast<std::int64_t>(value.raw);
    negative = extended < 0;
    magnitude = negative ? std::uint64_t{0} - value.raw : value.raw;
  }
  const bool nonzero = magnitude != 0;

  microfmt::array<char, 66> digits{};
  std::size_t pos = digits.size();
  if (nonzero || !(spec.has_prec && spec.prec == 0)) {
    const microfmt::string_view table = printf_digits(upper);
    do {
      --pos;
      digits[pos] = table[static_cast<std::size_t>(magnitude % base)];
      magnitude /= base;
    } while (magnitude != 0);
  }
  const microfmt::string_view body = microfmt::string_view(digits.data(), digits.size()).substr(pos);

  microfmt::array<char, 2> prefix_chars{};
  std::size_t prefix_len = 0;
  if (is_signed_conv) {
    if (negative) {
      prefix_chars[0] = '-';
      prefix_len = 1;
    } else if (spec.plus) {
      prefix_chars[0] = '+';
      prefix_len = 1;
    } else if (spec.space) {
      prefix_chars[0] = ' ';
      prefix_len = 1;
    }
  } else if (spec.alt && nonzero && base != 10 && base != 8) {
    prefix_chars[0] = '0';
    prefix_chars[1] = conv;
    prefix_len = 2;
  }
  const microfmt::string_view prefix(reloco::span<const char>(prefix_chars).first(prefix_len));

  std::size_t min_digits = spec.has_prec ? spec.prec : 1;
  if (spec.alt && base == 8 && (body.empty() || body.front() != '0')) {
    min_digits = min_digits > body.size() ? min_digits : body.size() + 1;
  }
  std::size_t zeros = min_digits > body.size() ? min_digits - body.size() : 0;
  if (spec.zero && !spec.left && !spec.has_prec) {
    const std::size_t used = prefix_len + body.size();
    const std::size_t fill = spec.width > used ? spec.width - used : 0;
    zeros = zeros > fill ? zeros : fill;
  }
  printf_emit_field(out, spec, prefix, zeros, body);
}

inline void printf_emit_float(const sink &out, const printf_spec &spec, const printf_arg &arg) noexcept {
  microfmt::array<char, 32> text{};
  std::size_t n = 0;
  auto add = [&](char c) noexcept {
    if (n < text.size()) {
      text[n++] = c;
    }
  };
  auto add_number = [&](std::size_t v) noexcept {
    microfmt::array<char, 8> rev{};
    std::size_t len = 0;
    do {
      rev[len++] = static_cast<char>('0' + v % 10U);
      v /= 10U;
    } while (v != 0 && len < rev.size());
    while (len > 0) {
      add(rev[--len]);
    }
  };
  if (spec.plus) {
    add('+');
  } else if (spec.space) {
    add(' ');
  }
  if (spec.alt) {
    add('#');
  }
  if (!spec.left) {
    if (spec.zero) {
      add('0');
    }
    if (spec.width > 0) {
      add_number(spec.width);
    }
  }
  if (spec.has_prec) {
    add('.');
    add_number(spec.prec);
  }
  add(spec.conv);
  const microfmt::string_view float_spec(reloco::span<const char>(text).first(n));

  if (!spec.left) {
    arg.ops().format_float(arg.erased(), float_spec, out);
    return;
  }

  printf_capture capture;
  const sink capture_sink = sink::to<&printf_capture::write>(capture);
  arg.ops().format_float(arg.erased(), float_spec, capture_sink);
  printf_emit_field(out, spec, {}, 0,
                    microfmt::string_view(reloco::span<const char>(capture.data).first(capture.size)));
}

} // namespace detail

MICROFMT_API printf_result vprintf_to(const sink &out, microfmt::string_view fmt,
                                      reloco::span<const detail::printf_arg> args) noexcept {
  detail::printf_counter counter(out);
  const sink counted = sink::to<&detail::printf_counter::write>(counter);

  std::size_t next = 0;
  bool positional = false;
  bool sequential = false;
  std::size_t i = 0;

  auto fail = [&](printf_errc code, std::size_t at) noexcept { return printf_result{counter.count(), code, at}; };

  while (i < fmt.size()) {
    const std::size_t percent = fmt.find('%', i);
    if (percent == microfmt::string_view::npos) {
      counted.write(fmt.substr(i));
      break;
    }
    if (percent > i) {
      counted.write(fmt.substr(i, percent - i));
    }
    i = percent + 1;

    detail::printf_spec spec{};
    const printf_errc status = detail::printf_syntax::parse(fmt, i, spec);
    if (status != printf_errc::ok) {
      return fail(status, percent);
    }
    if (spec.conv == '%') {
      counted.put('%');
      continue;
    }

    if (spec.position != 0) {
      if (sequential || spec.width_star || spec.prec_star) {
        return fail(printf_errc::bad_spec, percent);
      }
      positional = true;
    } else {
      if (positional) {
        return fail(printf_errc::bad_spec, percent);
      }
      sequential = true;
    }

    // Reads the next `*` argument; a negative width means left-justify, a negative precision means "none".
    auto star = [&](std::int64_t &result) noexcept -> printf_errc {
      if (next >= args.size()) {
        return printf_errc::too_few_args;
      }
      const detail::printf_arg &a = args[next++];
      if ((a.ops().kinds & detail::pk_int) == 0) {
        return printf_errc::type_mismatch;
      }
      detail::printf_int_value v;
      detail::printf_ops_common::read_int(a, v);
      std::int64_t signed_value = static_cast<std::int64_t>(v.raw);
      if (v.is_signed && v.bits < 64) {
        const unsigned shift = 64U - v.bits;
        signed_value = static_cast<std::int64_t>(v.raw << shift) >> shift;
      }
      result = signed_value;
      return printf_errc::ok;
    };
    auto clamp = [](std::int64_t v) noexcept {
      return v > static_cast<std::int64_t>(detail::printf_syntax::max_field) ? detail::printf_syntax::max_field
                                                                             : static_cast<std::size_t>(v);
    };

    if (spec.width_star) {
      std::int64_t w = 0;
      if (const printf_errc e = star(w); e != printf_errc::ok) {
        return fail(e, percent);
      }
      if (w < 0) {
        spec.left = true;
        w = w == INT64_MIN ? INT64_MAX : -w;
      }
      spec.width = clamp(w);
    }
    if (spec.prec_star) {
      std::int64_t p = 0;
      if (const printf_errc e = star(p); e != printf_errc::ok) {
        return fail(e, percent);
      }
      if (p < 0) {
        spec.has_prec = false;
      } else {
        spec.prec = clamp(p);
      }
    }

    const std::size_t index = spec.position != 0 ? spec.position - 1 : next++;
    if (index >= args.size()) {
      return fail(printf_errc::too_few_args, percent);
    }
    const detail::printf_arg &arg = args[index];
    if ((arg.ops().kinds & detail::printf_syntax::kind_for(spec.conv)) == 0) {
      return fail(printf_errc::type_mismatch, percent);
    }

    switch (detail::printf_syntax::kind_for(spec.conv)) {
    case detail::pk_int: {
      detail::printf_int_value v;
      detail::printf_ops_common::read_int(arg, v);
      if (spec.conv == 'c') {
        const char ch = static_cast<char>(v.raw);
        detail::printf_emit_field(counted, spec, {}, 0, microfmt::string_view(&ch, 1));
      } else {
        detail::printf_emit_integer(counted, spec, v);
      }
      break;
    }
    case detail::pk_text: {
      microfmt::string_view text = arg.ops().get_text(arg);
      if (spec.has_prec && spec.prec < text.size()) {
        text = text.substr(0, spec.prec);
      }
      detail::printf_emit_field(counted, spec, {}, 0, text);
      break;
    }
    case detail::pk_ptr: {
      const std::uintptr_t address = arg.ops().get_ptr(arg);
      if (address == 0) {
        detail::printf_emit_field(counted, spec, {}, 0, "(nil)");
      } else {
        detail::printf_spec hex = spec;
        hex.conv = 'x';
        hex.alt = true;
        hex.has_prec = false;
        detail::printf_int_value v;
        v.raw = address;
        v.bits = 64;
        detail::printf_emit_integer(counted, hex, v);
      }
      break;
    }
    default:
      detail::printf_emit_float(counted, spec, arg);
      break;
    }
  }

  if (!positional && next < args.size()) {
    return fail(printf_errc::too_many_args, fmt.size());
  }
  return printf_result{counter.count(), printf_errc::ok, 0};
}

MICROFMT_API printf_result vsnprintf(reloco::span<char> buf, microfmt::string_view fmt,
                                     reloco::span<const detail::printf_arg> args) noexcept {
  c_string_span_sink target(buf);
  return vprintf_to(target.as_sink(), fmt, args);
}
