// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

// std-interop-file: opt-in errno/<system_error> formatter, not pulled in by the default umbrella.

#include "../microfmt.hpp"
#include <cerrno>

#ifndef RELOCO_KERNEL
#ifndef MICROFMT_USE_SYSTEM_ERROR
#define MICROFMT_USE_SYSTEM_ERROR 0
#endif
#if MICROFMT_USE_SYSTEM_ERROR
#include <string>
#include <system_error>
#else
#include <cstring>
#endif
#endif

namespace microfmt {

namespace detail {

#if defined(RELOCO_KERNEL)
// Kernel mode: Forward declaration. The kernel developer provides the actual
// implementation linking against kernel logging/error facilities.
void write_errno_string(const sink &out, int value) noexcept;
#else
// User-space / Host mode: Implemented using system_error or strerror_r
inline void write_errno_string(const sink &out, int value) noexcept {
#if MICROFMT_USE_SYSTEM_ERROR
  std::error_code ec(value, std::system_category());
  std::string msg = ec.message();
  if (!msg.empty()) {
    out.write(msg);
  } else {
    out.write("Unknown error");
  }
#else
  reloco::array<char, 256> buf{};
  // strerror* fill buf (or return a static string); the text ends at the first NUL inside buf.
  const auto text_in_buf = [&buf]() noexcept {
    const span<const char> chars = buf.as_span();
    std::size_t len = 0;
    while (len < chars.size() && chars[len] != '\0') {
      ++len;
    }
    return microfmt::string_view(chars.first(len));
  };

#if defined(_WIN32)
  RELOCO_UNSAFE("strerror_s writes at most buf.size() chars, NUL included, into buf") {
    if (strerror_s(buf.data(), buf.size(), value) != 0) {
      buf[0] = '\0';
    }
  }
#elif defined(__APPLE__) || (defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L && !defined(_GNU_SOURCE))
  RELOCO_UNSAFE("strerror_r writes at most buf.size() chars, NUL included, into buf") {
    if (strerror_r(value, buf.data(), buf.size()) != 0) {
      buf[0] = '\0';
    }
  }
#elif defined(_GNU_SOURCE) || defined(__GLIBC__)
  RELOCO_UNSAFE("GNU strerror_r writes at most buf.size() chars into buf and returns buf or a static "
                "NUL-terminated string, read at once") {
    const char *err_msg = strerror_r(value, buf.data(), buf.size());
    if (err_msg != nullptr) {
      out.write(microfmt::string_view(err_msg));
      return;
    }
  }
#else
  RELOCO_UNSAFE("strerror returns a NUL-terminated string, read at once before another strerror call") {
    if (const char *msg = std::strerror(value)) {
      out.write(microfmt::string_view(msg));
      return;
    }
  }
#endif

  const microfmt::string_view text = text_in_buf();
  out.write(text.empty() ? microfmt::string_view("Unknown error") : text);
#endif
}
#endif

} // namespace detail

struct MICROFMT_API_CLASS posix_errno {
  int value{};
};

constexpr inline posix_errno format_errno(int val) noexcept { return {val}; }

inline posix_errno current_errno() noexcept { return {errno}; }

template <> struct formatter<posix_errno> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const posix_errno &e, const sink &out) const noexcept {
    // Delegate to detail implementation (forward-declared in kernel, inline in host)
    detail::write_errno_string(out, e.value);

    // Append the numeric code format: " (os:13)"
    out.write(" (os:");

    const formatter<int> int_fmt;
    int_fmt.format(e.value, out);

    out.write(")");
  }
};

} // namespace microfmt
