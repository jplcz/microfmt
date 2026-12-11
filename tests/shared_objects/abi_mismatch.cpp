// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// Must NOT link: built with MICROFMT_DISABLE_DEBUG_FLAG against a core library
// built without it, so detail/abi_check.hpp's marker microfmt_abi_debug_flag_0
// is missing. CMake's jplcz_microfmt_abi_mismatch_fails_to_link test builds
// this target and expects that symbol in the linker error.

#include <microfmt/microfmt.hpp>

int main() {
  microfmt::buffer_sink<16> buffer;
  microfmt::format_to(buffer.as_sink(), microfmt::string_view("{}"), "x");
  return buffer.view().size() == 1 ? 0 : 1;
}
