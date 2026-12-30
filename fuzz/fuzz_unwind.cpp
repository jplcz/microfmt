// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// Stacks unwound with tables that may be damaged: DWARF's call frame information and Arm's exception tables.
//
// Input: one byte that picks the format and the architecture, two for the place of the program counter, two for that
// of the stack pointer, then the memory that the tables, the code and the stack are in, at 0x10000.
// Checks beyond "no crash": a step ends, and reads nothing outside of what it was told of.

#include "fuzz_common.hpp"

#include <microfmt/inspector/arm_exidx_unwinder.hpp>
#include <microfmt/inspector/dwarf_decoder.hpp>
#include <microfmt/inspector/elf_enumerator.hpp>

namespace {

constexpr std::uintptr_t base = 0x10000;

struct memory_tag {};
struct RELOCO_POINTER memory {
  microfmt::span<const std::byte> bytes{};
};

/** 64 registers of 8 bytes, each of which starts as the stack pointer or somewhere else in the memory. */
struct registers {
  microfmt::array<std::uint64_t, 128> value{};
};

bool read_register(const registers &regs, microfmt::address_space_ref, std::uint32_t index,
                   microfmt::span<std::byte> out) noexcept {
  if (index >= regs.value.size() || out.size() > 8) {
    return false;
  }
  out.copy_from(reloco::from_ref(regs.value[index]).as_bytes().first(out.size()));
  return true;
}
bool write_register(registers &regs, microfmt::address_space_ref, std::uint32_t index,
                    microfmt::span<const std::byte> from) noexcept {
  if (index >= regs.value.size() || from.size() > 8) {
    return false;
  }
  regs.value[index] = 0;
  reloco::bytes_of_mut(regs.value[index]).first(from.size()).copy_from(from);
  return true;
}

} // namespace

template <> struct microfmt::address_space_traits<memory_tag> {
  using context_type = memory;
  static bool read_bytes(const memory &m, std::uintptr_t address, microfmt::span<std::byte> out) noexcept {
    if (address < base || address - base > m.bytes.size() || out.size() > m.bytes.size() - (address - base)) {
      return false;
    }
    out.copy_from(m.bytes.subspan(address - base, out.size()));
    return true;
  }
  static bool read_string(const memory &, std::uintptr_t, microfmt::span<char>, std::size_t &, bool &) noexcept {
    return false;
  }
};

namespace {

template <typename Unwinder, typename Holder>
void steps(Holder &holder, microfmt::address_space_ref space, std::uintptr_t pc, std::uint64_t sp) {
  registers regs;
  for (std::size_t i = 0; i < regs.value.size(); ++i) {
    regs.value[i] = sp + 8 * (i % 16);
  }
  microfmt::array<std::byte, 16> scratch{};
  const auto context = microfmt::make_register_context_ref<read_register, write_register>(
      regs, space, microfmt::span<std::byte>(scratch));
  for (int depth = 0; depth < 8; ++depth) {
    std::uintptr_t fp = 0, next = 0;
    if (!Unwinder::step(holder.ctx, context, pc, fp, next) || next == 0) {
      return;
    }
    pc = next;
  }
}

template <typename Abi>
void dwarf(microfmt::address_space_ref space, microfmt::elf_image_enumerator_ref images, std::uintptr_t pc,
           std::uint64_t sp) {
  microfmt::dwarf_unwinder_holder<Abi> holder(space, images);
  steps<microfmt::frame_unwinder_traits<microfmt::dwarf_unwinder_tag<Abi>>>(holder, space, pc, sp);
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  const std::uint8_t which = in.byte();
  std::uintptr_t pc = in.byte();
  pc = base + (pc << 8U | in.byte());
  std::uint64_t sp = in.byte();
  sp = base + (sp << 8U | in.byte());
  const memory all{in.rest().as_bytes()};
  const microfmt::address_space_ref space(memory_tag{}, all);

  microfmt::elf_image_info image;
  image.load_base = base;
  image.image_size = 0x10000;
  image.exidx_start = image.debug_frame_start = base;
  image.exidx_end = image.debug_frame_end = (which & 0x80U) != 0 ? UINTPTR_MAX : base + all.bytes.size() / 2;
  microfmt::multi_elf_registry_context<1> images;
  microfmt_fuzz::check(images.register_image(image), "there is room for one image");
  const microfmt::elf_image_enumerator_ref enumerator(microfmt::multi_elf_registry_tag<1>{}, images);
  switch (which % 7) {
  case 0:
    return dwarf<microfmt::aarch64_abi_traits>(space, enumerator, pc, sp);
  case 1:
    return dwarf<microfmt::x86_64_abi_traits>(space, enumerator, pc, sp);
  case 2:
    return dwarf<microfmt::riscv64_abi_traits>(space, enumerator, pc, sp);
  case 3:
    return dwarf<microfmt::arm_abi_traits>(space, enumerator, pc, sp);
  case 4:
    return dwarf<microfmt::x86_abi_traits>(space, enumerator, pc, sp);
  case 5:
    return dwarf<microfmt::riscv32_abi_traits>(space, enumerator, pc, sp);
  default: {
    microfmt::arm_exidx_unwinder_holder<> holder(space, enumerator);
    steps<microfmt::frame_unwinder_traits<microfmt::arm_exidx_unwinder_tag<>>>(holder, space, pc, sp);
    return;
  }
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
