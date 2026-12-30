// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file source_locator.hpp
 * @brief From an address to `function at file:line:column`, inlined functions included, by the DWARF debug information
 * (versions 2 to 5) of an ELF file. It allocates nothing and needs about 600 bytes of stack.
 *
 * @code
 * const auto debug = microfmt::source_locator::open(file_bytes);       // a mapped ELF file, 32 or 64 bits, any order
 * reloco::array<microfmt::source_frame, 8> work{};
 * for (const auto &f : debug->frames(pc - load_bias, work.as_span())) { // innermost first
 *   format_to(out, "  {}\n", f);                                      // parse_header at src/http.c:120:9
 * }
 * @endcode
 *
 * Addresses are those of the file: subtract where the image was loaded (`resolved_symbol_info::offset_from_image`).
 * For a return address look up the address before it, or the line is that after the call.
 *
 * It reads from the start for every address, which takes from microseconds to some 100 ms for a large program: meant
 * for crash handlers and tools, not for each log line. The bytes are not trusted: damaged debug information gives wrong
 * or no answers, never a read outside. Compressed sections (`-gz`) and split debug information (`-gsplit-dwarf`) are
 * not read.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/error.hpp>
#include <reloco/expected.hpp>
#include <reloco/int_ops.hpp>

namespace microfmt {

/** @brief A place in the source. The texts point into the debug information. */
struct RELOCO_POINTER source_frame {
  microfmt::string_view function{};     ///< As in the source, without its namespace; may be empty.
  microfmt::string_view linkage_name{}; ///< The mangled name, if there is one: see `demangle.hpp`.
  microfmt::string_view directory{};
  microfmt::string_view file{};
  std::uint32_t line{0}; ///< 0 if not known.
  std::uint32_t column{0};
  bool inlined{false}; ///< Its code is part of the next frame's function.
};

/** @brief See the file comment. It borrows the bytes of the file. */
class RELOCO_POINTER source_locator {
public:
  /** @brief The debug sections, for programs that have them some other way than in an ELF file. All but `line` may be
   * empty; without `info` and `abbrev` there are no functions, only lines. */
  struct RELOCO_POINTER sections {
    microfmt::span<const std::byte> line{};
    microfmt::span<const std::byte> line_str{};
    microfmt::span<const std::byte> info{};
    microfmt::span<const std::byte> abbrev{};
    microfmt::span<const std::byte> str{};
    microfmt::span<const std::byte> str_offsets{};
    microfmt::span<const std::byte> addr{};
    microfmt::span<const std::byte> ranges{};
    microfmt::span<const std::byte> rnglists{};
    bool big_endian{false};
  };

  explicit source_locator(sections s RELOCO_LIFETIMEBOUND) noexcept : s_(s) {}

  /** @brief Finds the sections in an ELF file. `bad_message` if it is none, `not_found` if it has no lines. */
  [[nodiscard]] MICROFMT_API static reloco::result<source_locator>
  open(microfmt::span<const std::byte> elf RELOCO_LIFETIMEBOUND) noexcept;

  /**
   * @brief The functions that @p address belongs to, innermost first: those whose code was inlined there, then the one
   * that has the code. At least the file and line if only they are known, and nothing if not even that.
   * @param out Room for the result, one element for each; the outermost are left out if there are more.
   */
  [[nodiscard]] MICROFMT_API microfmt::span<const source_frame>
  frames(std::uint64_t address, microfmt::span<source_frame> out RELOCO_LIFETIMEBOUND) const noexcept;

private:
  sections s_;
};

/** @brief `parse at src/http.c:120:9`; the directory first with `{:d}`, unless the file name has a path already. Parts
 * that are not known are left out. */
template <> struct formatter<source_frame> {
  bool directory{false};

  constexpr void parse(format_parse_context &ctx) noexcept {
    if (ctx.front() == 'd') {
      ctx.consume();
      directory = true;
    }
  }
  MICROFMT_API void format(const source_frame &f, const sink &out) const noexcept;
};

} // namespace microfmt

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "source_locator.ipp"
#endif
