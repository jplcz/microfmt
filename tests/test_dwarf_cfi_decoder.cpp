// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <microfmt/inspector/dwarf_decoder.hpp>
#include <vector>

namespace {

using bytes = std::vector<uint8_t>;
using decoder = microfmt::dwarf_cfi_decoder<microfmt::aarch64_abi_traits>;

// AArch64 DWARF numbers: x29 (fp) = 29, x30 (lr) = 30, sp = 31.
struct test_registers {
  uintptr_t sp;
  uintptr_t fp;
  uintptr_t lr;
};

bool read_test_register(const test_registers &regs, microfmt::address_space_ref, uint32_t index,
                        microfmt::span<std::byte> out_value) noexcept {
  uintptr_t value = 0;
  if (index == 31)
    value = regs.sp;
  else if (index == 29)
    value = regs.fp;
  else if (index == 30)
    value = regs.lr;
  else
    return false;
  if (out_value.size() != sizeof(value))
    return false;
  out_value.copy_from(reloco::from_ref(value).as_bytes());
  return true;
}

void put_u32(bytes &b, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

void patch_u32(bytes &b, size_t at, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    b.at(at + static_cast<size_t>(i)) = static_cast<uint8_t>(v >> (8 * i));
}

void append(bytes &b, const bytes &more) {
  for (uint8_t x : more)
    b.push_back(x);
}

// Copies @p src into @p mem at @p at (bounds-checked).
void copy_at(std::vector<uint8_t> &mem, size_t at, const bytes &src) {
  microfmt::span<uint8_t>(mem).subspan(at, src.size()).copy_from(microfmt::span<const uint8_t>(src));
}

void pad_to_4(bytes &b) {
  while (b.size() % 4 != 0)
    b.push_back(0); // DW_CFA_nop
}

// Instructions for: advance 4 bytes; CFA = sp + 16; fp at cfa-16; lr at cfa-8;
// advance 4 bytes; CFA = fp + 16 (def_cfa_register x29).
const bytes kFrameInstructions = {0x41, 0x0e, 0x10, 0x9d, 0x02, 0x9e, 0x01, 0x41, 0x0d, 0x1d};

// .eh_frame CIE: augmentation "zR", FDE pointers pc-relative sdata4, code align 4, data align -8, lr = 30.
bytes eh_cie() {
  bytes b;
  put_u32(b, 0);  // length, patched below
  put_u32(b, 0);  // CIE id
  b.push_back(1); // version
  b.push_back('z');
  b.push_back('R');
  b.push_back(0);    // augmentation string
  b.push_back(4);    // code alignment (ULEB128)
  b.push_back(0x78); // data alignment (SLEB128 -8)
  b.push_back(30);   // return address column
  b.push_back(1);    // augmentation data length
  b.push_back(0x1b); // FDE pointer encoding: pcrel | sdata4
  b.push_back(0x0c); // DW_CFA_def_cfa sp, 0
  b.push_back(31);
  b.push_back(0);
  pad_to_4(b);
  patch_u32(b, 0, static_cast<uint32_t>(b.size() - 4));
  return b;
}

// .eh_frame FDE for [func, func + 0x20). The CIE sits at @p cie_addr.
bytes eh_fde(uintptr_t fde_addr, uintptr_t cie_addr, uintptr_t func, const bytes &insns) {
  bytes b;
  put_u32(b, 0); // length, patched below
  put_u32(b, static_cast<uint32_t>(fde_addr + 4 - cie_addr));
  put_u32(b, static_cast<uint32_t>(static_cast<int32_t>(static_cast<intptr_t>(func - (fde_addr + 8)))));
  put_u32(b, 0x20);
  b.push_back(0); // augmentation data length
  append(b, insns);
  pad_to_4(b);
  patch_u32(b, 0, static_cast<uint32_t>(b.size() - 4));
  return b;
}

struct eh_section {
  std::vector<uint8_t> mem;
  uintptr_t base{0};
  uintptr_t func{0};
};

eh_section make_eh_section(const bytes &insns) {
  eh_section s;
  s.mem.assign(512, 0);
  s.base = reinterpret_cast<uintptr_t>(s.mem.data());
  s.func = s.base + 0x100;
  const bytes cie = eh_cie();
  const bytes fde = eh_fde(s.base + cie.size(), s.base, s.func, insns);
  copy_at(s.mem, 0, cie);
  copy_at(s.mem, cie.size(), fde);
  return s;
}

// Runs the FDE for @p pc on a read-only register snapshot. Unsafe: the decoder reads the section, and the stack the
// registers point into, at their host addresses through the local address space.
RELOCO_UNSAFE("the section and every address the registers lead to are the caller's live memory")
bool run_fde(const eh_section &section, bool eh_frame, uintptr_t pc, const test_registers &regs, uintptr_t &fp,
             uintptr_t &ra) {
  microfmt::array<std::byte, sizeof(uintptr_t)> scratch_bytes{};
  test_registers snapshot = regs;
  RELOCO_UNSAFE("this function is itself unsafe, with the same contract") {
    auto registers = microfmt::make_read_only_register_context_ref<read_test_register>(
        snapshot, microfmt::address_space_ref(microfmt::local_space_tag{}), microfmt::span<std::byte>(scratch_bytes));
    decoder::scratch_context<8> scratch;
    const uintptr_t fde_addr = section.base + eh_cie().size();
    return decoder::execute_fde(registers, fde_addr, section.base, eh_frame, pc, fp, ra, scratch);
  }
}

// Stores @p value little-endian at @p offset of the fake stack (bounds-checked).
void store_u64(std::vector<uint8_t> &stack, size_t offset, uint64_t value) {
  microfmt::span<uint8_t>(stack)
      .subspan(offset, sizeof(value))
      .as_writable_bytes()
      .copy_from(reloco::from_ref(value).as_bytes());
}

} // namespace

TEST(DwarfCfiDecoder, EhFrameCfaFromStackPointerBeforeFramePointerIsSet) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    const auto section = make_eh_section(kFrameInstructions);
    std::vector<uint8_t> stack(256, 0);
    const uintptr_t sp = reinterpret_cast<uintptr_t>(stack.data()) + 0x40;
    store_u64(stack, 0x40, 0x12340);     // saved fp at cfa-16 = sp
    store_u64(stack, 0x40 + 8, 0x56780); // saved lr at cfa-8 = sp + 8

    uintptr_t fp = 0;
    uintptr_t ra = 0;
    ASSERT_TRUE(run_fde(section, true, section.func + 4, test_registers{sp, 0, 0}, fp, ra));
    EXPECT_EQ(fp, 0x12340u);
    EXPECT_EQ(ra, 0x56780u);
  }
}

TEST(DwarfCfiDecoder, EhFrameCfaFromFramePointerAfterDefCfaRegister) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    const auto section = make_eh_section(kFrameInstructions);
    std::vector<uint8_t> stack(256, 0);
    const uintptr_t fp_reg = reinterpret_cast<uintptr_t>(stack.data()) + 0x80;
    store_u64(stack, 0x80, 0x9abc0);     // saved fp at cfa-16 = fp
    store_u64(stack, 0x80 + 8, 0xdef00); // saved lr at cfa-8 = fp + 8

    uintptr_t fp = 0;
    uintptr_t ra = 0;
    ASSERT_TRUE(run_fde(section, true, section.func + 12, test_registers{0, fp_reg, 0}, fp, ra));
    EXPECT_EQ(fp, 0x9abc0u);
    EXPECT_EQ(ra, 0xdef00u);
  }
}

TEST(DwarfCfiDecoder, EhFrameRejectsPcOutsideRange) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    const auto section = make_eh_section(kFrameInstructions);
    std::vector<uint8_t> stack(256, 0);
    const uintptr_t sp = reinterpret_cast<uintptr_t>(stack.data()) + 0x40;
    uintptr_t fp = 0;
    uintptr_t ra = 0;
    EXPECT_FALSE(run_fde(section, true, section.func + 0x40, test_registers{sp, 0, 0}, fp, ra));
  }
}

TEST(DwarfCfiDecoder, EhFrameRejectsUnsupportedOpcodeBeforeTarget) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    // DW_CFA_def_cfa_expression is not modelled, so the FDE must fail rather than guess the CFA.
    const bytes insns = {0x41, 0x0f, 0x01, 0x00};
    const auto section = make_eh_section(insns);
    std::vector<uint8_t> stack(256, 0);
    const uintptr_t sp = reinterpret_cast<uintptr_t>(stack.data()) + 0x40;
    uintptr_t fp = 0;
    uintptr_t ra = 0;
    EXPECT_FALSE(run_fde(section, true, section.func + 4, test_registers{sp, 0, 0}, fp, ra));
  }
}

// What damaged tables hold, before the location of the pc: each of them fails, and none overflows or runs for ever.
TEST(DwarfCfiDecoder, DamagedInstructionsAreRefused) {
  // 2^63 - 1 and more, which times the alignment of -8 does not fit.
  const bytes largest = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F};
  const bytes all_ones = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
  const bytes too_wide = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x03};
  const bytes least = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x7F};
  const bytes register_33_bits = {0x9D, 0x80, 0x80, 0x80, 0x10}; // 29 in its low 32 bits
  const auto with = [](bytes start, const bytes &number) {
    append(start, number);
    return start;
  };
  const std::vector<bytes> programs = {
      with({0x9D}, largest),                                  // offset
      with({0x9D}, all_ones),                                 //
      with({0x9D}, too_wide),                                 //
      with({0x05, 29}, largest),                              // offset_extended
      with({0x11, 29}, least),                                // offset_extended_sf
      with({0x12, 31}, least),                                // def_cfa_sf
      with({0x13}, least),                                    // def_cfa_offset_sf
      with({0x0E}, all_ones),                                 // def_cfa_offset
      with({0x0D}, register_33_bits),                         // def_cfa_register
      with({0x10, 1}, all_ones),                              // expression: its length leads back to its own start
      with({0x16, 1}, largest),                               // val_expression
      {0x0B},                                                 // restore_state without a state
      {0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A}, // remember_state, once more than there is room for
  };
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    std::vector<uint8_t> stack(256, 0);
    const uintptr_t sp = reinterpret_cast<uintptr_t>(stack.data()) + 0x40;
    for (size_t i = 0; i < programs.size(); ++i) {
      bytes insns = {0x0E, 0x10, 0x9D, 0x02, 0x9E, 0x01};
      uintptr_t fp = 0;
      uintptr_t ra = 0;
      const auto sound = make_eh_section(insns);
      ASSERT_TRUE(run_fde(sound, true, sound.func, test_registers{sp, 0, 0}, fp, ra));
      append(insns, programs.at(i));
      const auto damaged = make_eh_section(insns);
      EXPECT_FALSE(run_fde(damaged, true, damaged.func, test_registers{sp, 0, 0}, fp, ra)) << i;
    }
  }
}

// The length of the augmentation data leads past the entry, or back.
TEST(DwarfCfiDecoder, AugmentationDataThatLeavesTheEntryIsRefused) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    std::vector<uint8_t> stack(256, 0);
    const uintptr_t sp = reinterpret_cast<uintptr_t>(stack.data()) + 0x40;
    for (const size_t at : {size_t{15}, eh_cie().size() + 16}) {
      auto section = make_eh_section(kFrameInstructions);
      section.mem.at(at) = 0x7F;
      uintptr_t fp = 0;
      uintptr_t ra = 0;
      EXPECT_FALSE(run_fde(section, true, section.func + 4, test_registers{sp, 0, 0}, fp, ra)) << at;
    }
  }
}

TEST(DwarfCfiDecoder, DebugFrameUsesAbsolutePointersAndCieOffset) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    // CIE version 4 at offset 0, id 0xffffffff; FDE at offset 20 points back to it with offset 0.
    bytes cie;
    put_u32(cie, 0);
    put_u32(cie, 0xFFFFFFFFu);
    cie.push_back(4); // version
    cie.push_back(0); // augmentation string
    cie.push_back(8); // address size
    cie.push_back(0); // segment size
    cie.push_back(4); // code alignment
    cie.push_back(0x78);
    cie.push_back(30);
    cie.push_back(0x0c);
    cie.push_back(31);
    cie.push_back(0);
    pad_to_4(cie);
    patch_u32(cie, 0, static_cast<uint32_t>(cie.size() - 4));

    std::vector<uint8_t> mem(512, 0);
    const uintptr_t base = reinterpret_cast<uintptr_t>(mem.data());
    const uintptr_t func = base + 0x100;
    bytes fde;
    put_u32(fde, 0);
    put_u32(fde, 0); // CIE offset from the section start
    for (int i = 0; i < 8; ++i)
      fde.push_back(static_cast<uint8_t>(func >> (8 * i)));
    for (int i = 0; i < 8; ++i)
      fde.push_back(i == 0 ? 0x20 : 0);
    append(fde, kFrameInstructions);
    pad_to_4(fde);
    patch_u32(fde, 0, static_cast<uint32_t>(fde.size() - 4));
    copy_at(mem, 0, cie);
    copy_at(mem, cie.size(), fde);

    std::vector<uint8_t> stack(256, 0);
    const uintptr_t sp = reinterpret_cast<uintptr_t>(stack.data()) + 0x40;
    store_u64(stack, 0x40, 0x12340);
    store_u64(stack, 0x40 + 8, 0x56780);

    microfmt::array<std::byte, sizeof(uintptr_t)> scratch_bytes{};
    test_registers snapshot{sp, 0, 0};
    auto registers = microfmt::make_read_only_register_context_ref<read_test_register>(
        snapshot, microfmt::address_space_ref(microfmt::local_space_tag{}), microfmt::span<std::byte>(scratch_bytes));
    decoder::scratch_context<8> scratch;
    uintptr_t fp = 0;
    uintptr_t ra = 0;
    ASSERT_TRUE(decoder::execute_fde(registers, base + cie.size(), base, false, func + 4, fp, ra, scratch));
    EXPECT_EQ(fp, 0x12340u);
    EXPECT_EQ(ra, 0x56780u);
  }
}

// The unwinder looks for the entry of a pc from the start of the section to its end, and a damaged length must stop it:
// 0xFFFFFFFC and the 4 bytes of the length itself are 0 in 32 bits, which led back to the same entry forever.
TEST(DwarfCfiDecoder, SearchStopsAtALengthThatLeavesTheSection) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    for (const uint32_t length : {0u, 0xFFFFFFFCu, 0xFFFFFFFBu, 0xFFFFFFF0u, 0x80000000u, 0x400u}) {
      auto section = make_eh_section(kFrameInstructions);
      patch_u32(section.mem, eh_cie().size(), length);

      microfmt::multi_elf_registry_context<1> images;
      microfmt::elf_image_info image;
      image.load_base = section.base;
      image.image_size = 0x200;
      image.debug_frame_start = section.base;
      image.debug_frame_end = section.base + 0x80;
      ASSERT_TRUE(images.register_image(image));

      const microfmt::address_space_ref space(microfmt::local_space_tag{});
      const microfmt::dwarf_unwinder_holder<microfmt::aarch64_abi_traits> holder(
          space, microfmt::elf_image_enumerator_ref(microfmt::multi_elf_registry_tag<1>{}, images));

      microfmt::array<std::byte, sizeof(uintptr_t)> scratch_bytes{};
      test_registers snapshot{0, 0, 0};
      const auto registers = microfmt::make_read_only_register_context_ref<read_test_register>(
          snapshot, space, microfmt::span<std::byte>(scratch_bytes));
      uintptr_t fp = 0;
      uintptr_t ra = 0;
      using unwinder = microfmt::frame_unwinder_traits<microfmt::dwarf_unwinder_tag<microfmt::aarch64_abi_traits>>;
      EXPECT_FALSE(unwinder::step(holder.ctx, registers, section.func + 0x80, fp, ra)) << length;
    }
  }
}

TEST(DwarfCfiDecoder, StepFindsTheEntryOfThePc) {
  RELOCO_UNSAFE("the decoder reads the test's own section and stack through the local address space") {
    const auto section = make_eh_section(kFrameInstructions);
    std::vector<uint8_t> stack(256, 0);
    store_u64(stack, 0x40, 0x12340);
    store_u64(stack, 0x40 + 8, 0x56780);

    microfmt::multi_elf_registry_context<1> images;
    microfmt::elf_image_info image;
    image.load_base = section.base;
    image.image_size = 0x200;
    image.debug_frame_start = section.base;
    image.debug_frame_end = UINTPTR_MAX; // the size is not known: the entry of length 0 ends it
    ASSERT_TRUE(images.register_image(image));

    const microfmt::address_space_ref space(microfmt::local_space_tag{});
    const microfmt::dwarf_unwinder_holder<microfmt::aarch64_abi_traits> holder(
        space, microfmt::elf_image_enumerator_ref(microfmt::multi_elf_registry_tag<1>{}, images));
    microfmt::array<std::byte, sizeof(uintptr_t)> scratch_bytes{};
    test_registers snapshot{reinterpret_cast<uintptr_t>(stack.data()) + 0x40, 0, 0};
    const auto registers = microfmt::make_read_only_register_context_ref<read_test_register>(
        snapshot, space, microfmt::span<std::byte>(scratch_bytes));
    uintptr_t fp = 0;
    uintptr_t ra = 0;
    using unwinder = microfmt::frame_unwinder_traits<microfmt::dwarf_unwinder_tag<microfmt::aarch64_abi_traits>>;
    ASSERT_TRUE(unwinder::step(holder.ctx, registers, section.func + 4, fp, ra));
    EXPECT_EQ(fp, 0x12340u);
    EXPECT_EQ(ra, 0x56780u);
    EXPECT_FALSE(unwinder::step(holder.ctx, registers, section.func + 0x80, fp, ra)); // no entry covers it
  }
}
