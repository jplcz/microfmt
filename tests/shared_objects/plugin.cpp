// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// One plugin library (compiled twice, MF_SO_PLUGIN=a and b): a
// MICROFMT_SHARED/RELOCO_SHARED consumer of the core library, built with
// hidden visibility, that only sees declarations of microfmt's state.

#include "so_api.hpp"

#include <microfmt/formatters/ansi.hpp>
#include <microfmt/log/logger.hpp>
#include <microfmt/microfmt.hpp>
#if MICROFMT_HAS_POSIX_FD
#include <microfmt/inspector/fallible_address_space.hpp>
#endif

#include <cstring>

#if defined(_WIN32)
#define MF_SO_PLUGIN_EXPORT extern "C" RELOCO_UNSAFE_ATTR("one plugin defines it, once") __declspec(dllexport)
#else
#define MF_SO_PLUGIN_EXPORT                                                                                            \
  extern "C" RELOCO_UNSAFE_ATTR("one plugin defines it, once") __attribute__((visibility("default")))
#endif

#define MF_SO_CAT_(a, b) a##b
#define MF_SO_CAT(a, b) MF_SO_CAT_(a, b)
#define MF_SO_FN(name) MF_SO_CAT(MF_SO_PLUGIN, MF_SO_CAT(_, name))

namespace {

template <std::size_t N> std::size_t copy_out(const microfmt::buffer_sink<N> &buffer, char *out, std::size_t capacity) {
  const microfmt::string_view text = buffer.view();
  const std::size_t size = text.size() < capacity ? text.size() : capacity;
  // The C-ABI out-parameter is a raw buffer the caller sized (Rust: an `extern "C" fn` taking `*mut u8`).
  if (size != 0) {
    RELOCO_UNSAFE("out holds capacity writable bytes, as the C-ABI caller promises; size <= capacity") {
      std::memcpy(out, text.data(), size);
    }
  }
  return size;
}

} // namespace

// The exported detail::const_char_like (`{:?}` on a string literal) and the core formatting path.
MF_SO_PLUGIN_EXPORT std::size_t MF_SO_FN(format_debug)(char *out, std::size_t capacity) noexcept {
  microfmt::buffer_sink<64> buffer;
  microfmt::format_to(buffer.as_sink(), microfmt::string_view("{:?}|{}"), "q", 42);
  return copy_out(buffer, out, capacity);
}

// ansi::emit_style reads the one process-wide style::colors_enabled.
MF_SO_PLUGIN_EXPORT std::size_t MF_SO_FN(format_red)(char *out, std::size_t capacity) noexcept {
  microfmt::buffer_sink<64> buffer;
  microfmt::format_to(buffer.as_sink(), microfmt::string_view("{}"), microfmt::ansi::red("x"));
  return copy_out(buffer, out, capacity);
}

// The free helper goes through the one process-default logger the program configured.
MF_SO_PLUGIN_EXPORT void MF_SO_FN(log_info)(int value) noexcept {
  microfmt::log::info(microfmt::string_view("plugin {}"), value);
}

// Recovers from a fault through the one recovery-context slot, whichever module's handler runs.
MF_SO_PLUGIN_EXPORT int MF_SO_FN(fallible_read)(std::uintptr_t address) noexcept {
#if MICROFMT_HAS_POSIX_FD
  int value = 0;
  RELOCO_UNSAFE("only reads: the caller's address is probed, and a fault there is caught and reported as 0") {
    const microfmt::address_space_ref space(microfmt::fallible_local_space_tag{});
    return space.read_bytes(address, reloco::bytes_of_mut(value)) ? 1 : 0;
  }
#else
  (void)address;
  return -1;
#endif
}
