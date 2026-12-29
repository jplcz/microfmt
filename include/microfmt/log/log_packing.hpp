// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file log_packing.hpp
 * @brief How `packed_log_sink` makes batches of log records smaller: `gzip_packing`, `lz4_packing`, `no_packing`.
 *
 * Each batch becomes a gzip member or an LZ4 frame of its own. The usual tools read files of many: `zcat`, `zless`,
 * `zgrep`; `lz4cat`.
 *
 * | | Memory, besides the batch | |
 * |---|---|---|
 * | `gzip_packing<>` | 165 KiB | smallest, for batches of some 32 KiB |
 * | `gzip_packing<12>` | 23 KiB | for batches of 4 KiB; the number is that of the bits of the window, 9 to 15 |
 * | `lz4_packing` | 16 KiB | fastest |
 * | `no_packing` | none | to encrypt only |
 *
 * One of your own has `bound(size)`, the most bytes it makes of @p size bytes, and `pack(in, out)`.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <reloco/deflate.hpp>
#include <reloco/expected.hpp>
#include <reloco/lz4.hpp>
#include <reloco/span.hpp>

namespace microfmt::log {

template <unsigned WindowBits = 15, reloco::deflate_level Level = reloco::deflate_level::balanced> class gzip_packing {
public:
  [[nodiscard]] static constexpr std::size_t bound(std::size_t size) noexcept { return reloco::deflate_bound(size); }
  [[nodiscard]] reloco::result<std::size_t> pack(reloco::span<const std::byte> in,
                                                 reloco::span<std::byte> out) noexcept {
    return reloco::gzip_compress(in, out, work_, Level);
  }

private:
  reloco::basic_deflate_workspace<WindowBits> work_{};
};

class lz4_packing {
public:
  [[nodiscard]] static constexpr std::size_t bound(std::size_t size) noexcept {
    return reloco::lz4_compress_frame_bound(size);
  }
  [[nodiscard]] reloco::result<std::size_t> pack(reloco::span<const std::byte> in,
                                                 reloco::span<std::byte> out) noexcept {
    return reloco::lz4_compress_frame(in, out, work_);
  }

private:
  reloco::lz4_compress_state work_{};
};

struct no_packing {
  [[nodiscard]] static constexpr std::size_t bound(std::size_t size) noexcept { return size; }
  [[nodiscard]] static reloco::result<std::size_t> pack(reloco::span<const std::byte> in,
                                                        reloco::span<std::byte> out) noexcept {
    out.first(in.size()).copy_from(in);
    return in.size();
  }
};

} // namespace microfmt::log
