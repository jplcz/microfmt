// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstddef>
#include <cstdint>
#include <microfmt/inspector/remote_memory_diff.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

namespace {

// A tiny simulated "guest" address space backed by a host-owned byte buffer,
// standing in for a debuggee process or remote target. Reads outside the
// buffer fail, simulating an unmapped or faulted remote page.
struct guest_space_tag {};

// Memory seen at target address `base` onward.
struct guest_space_context {
  microfmt::span<const uint8_t> data;
  uintptr_t base;
};

} // namespace

template <> struct microfmt::address_space_traits<guest_space_tag> {
  using context_type = guest_space_context;

  static bool read_bytes(const context_type &context, uintptr_t addr, microfmt::span<std::byte> dest) noexcept {
    if (addr < context.base)
      return false;
    const uintptr_t offset = addr - context.base;
    if (offset > context.data.size() || dest.size() > context.data.size() - offset)
      return false;
    dest.copy_from(context.data.subspan(offset, dest.size()).as_bytes());
    return true;
  }

  static bool read_string(const context_type &, uintptr_t, microfmt::span<char>, size_t &, bool &) noexcept {
    return false;
  }
};

int main() {
  const auto output = microfmt::stdout_sink();

  // ------------------------------------------------------------------------
  // 1. Diff two snapshots of a live target process taken across two points
  //    in time (e.g. before/after a suspected memory-corruption bug), read
  //    directly through the local address space.
  // ------------------------------------------------------------------------
  microfmt::println("=== 1. Local Process Snapshot Diff ===");

  alignas(16) microfmt::array<uint8_t, 32> region{};
  for (size_t i = 0; i < region.size(); ++i)
    region[i] = static_cast<uint8_t>(i);

  // Snapshot "before" by copying the region out before mutating it.
  const microfmt::array<uint8_t, 32> before = region;

  // Simulate corruption: a stray write flips a few bytes in the middle.
  region[16] = 0xff;
  region[17] = 0xff;

  // The local space reads any host address: the demo gives it only its own live buffers.
  RELOCO_UNSAFE("diffs the demo's own live buffers through the local address space") {
    const auto local_space = microfmt::address_space_ref(microfmt::local_space_tag{});
    microfmt::array<std::byte, 64> scratch{}; // >= bytes_per_row * 2 for the default 16-byte rows.

    auto local_diff = microfmt::remote_mem_diff(local_space, reinterpret_cast<uintptr_t>(before.data()), local_space,
                                                reinterpret_cast<uintptr_t>(region.data()), sizeof(region),
                                                microfmt::span<std::byte>(scratch));

    microfmt::format_to(output, "{}\n", local_diff);
  }

  // ------------------------------------------------------------------------
  // 2. Diff two remote target snapshots read through a custom address_space
  //    (e.g. two coredumps, or a debuggee re-read across a breakpoint),
  //    including a page that has since become unreadable in the new image.
  // ------------------------------------------------------------------------
  microfmt::println("=== 2. Remote Target Diff With a Faulted Page ===");

  microfmt::array<uint8_t, 16> old_image{};
  for (size_t i = 0; i < old_image.size(); ++i)
    old_image[i] = static_cast<uint8_t>(0x10 + i);

  microfmt::array<uint8_t, 8> new_image{}; // Only the first row is still mapped in the new image.
  microfmt::span<uint8_t>(new_image).copy_from(microfmt::span<const uint8_t>(old_image).first(new_image.size()));
  new_image[4] = 0xAA; // One byte changed within the still-mapped row.

  const guest_space_context old_ctx{old_image, 0x4000};
  const guest_space_context new_ctx{new_image, 0x4000};

  microfmt::address_space_ref old_space(guest_space_tag{}, old_ctx);
  microfmt::address_space_ref new_space(guest_space_tag{}, new_ctx);

  microfmt::array<std::byte, 16> remote_scratch{}; // bytes_per_row(8) * 2
  auto remote_diff = microfmt::remote_mem_diff(old_space, 0x4000, new_space, 0x4000, old_image.size(),
                                               microfmt::span<std::byte>(remote_scratch));
  remote_diff.bytes_per_row = 8;

  microfmt::format_to(output, "{}\n", remote_diff);

  return 0;
}
