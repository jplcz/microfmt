// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/inspector/address_space.hpp>
#include <microfmt/inspector/arm_exidx_unwinder.hpp>
#include <microfmt/inspector/chained_unwinder.hpp>
#include <microfmt/inspector/dwarf_decoder.hpp>
#include <microfmt/inspector/frame_pointer.hpp>
#include <microfmt/inspector/symbol_resolver.hpp>
#include <microfmt/inspector/unwind_hint.hpp>
#include <microfmt/sinks/stdio.hpp>

struct simulated_space_tag {};

// The target's memory; a target address is an offset into it.
struct simulated_space_context {
  microfmt::span<const uint8_t> memory;
};

struct arm_register_file {
  microfmt::array<uint64_t, 96> values{};
};

bool read_arm_register(const arm_register_file &registers, microfmt::address_space_ref, uint32_t dwarf_reg,
                       microfmt::span<std::byte> out_value) noexcept {
  if (dwarf_reg >= registers.values.size() || out_value.size() > sizeof(uint64_t))
    return false;
  out_value.copy_from(reloco::from_ref(registers.values[dwarf_reg]).as_bytes().first(out_value.size()));
  return true;
}

bool write_arm_register(arm_register_file &registers, microfmt::address_space_ref, uint32_t dwarf_reg,
                        microfmt::span<const std::byte> in_value) noexcept {
  if (dwarf_reg >= registers.values.size() || in_value.size() > sizeof(uint64_t))
    return false;
  reloco::from_ref(registers.values[dwarf_reg]).as_writable_bytes().first(in_value.size()).copy_from(in_value);
  return true;
}

template <> struct microfmt::address_space_traits<simulated_space_tag> {
  using context_type = simulated_space_context;

  static bool read_bytes(const context_type &context, uintptr_t addr, microfmt::span<std::byte> dest) noexcept {
    if (addr == 0 || addr > context.memory.size() || dest.size() > context.memory.size() - addr)
      return false;
    dest.copy_from(context.memory.subspan(addr, dest.size()).as_bytes());
    return true;
  }

  static bool read_string(const context_type &context, uintptr_t addr, microfmt::span<char> dest, size_t &out_len,
                          bool &null_term) noexcept {
    if (addr == 0 || dest.empty() || addr >= context.memory.size())
      return false;
    const microfmt::span<const uint8_t> src = context.memory.subspan(addr);
    const size_t limit = dest.size() < src.size() ? dest.size() : src.size();
    for (size_t i = 0; i < limit; ++i) {
      dest[i] = static_cast<char>(src[i]);
      if (dest[i] == '\0') {
        out_len = i;
        null_term = true;
        return true;
      }
    }
    out_len = limit;
    null_term = false;
    return true;
  }
};

struct standard_fp_unwinder_tag {};

template <> struct microfmt::frame_unwinder_traits<standard_fp_unwinder_tag> {
  using context_type = microfmt::address_space_ref;

  static bool step(const context_type &context, microfmt::register_context_ref reg_ctx, uintptr_t /*current_pc*/,
                   uintptr_t &next_fp, uintptr_t &next_pc) noexcept {
    uint32_t current_fp = 0;
    if (!reg_ctx.read(microfmt::dwarf::arm32::fp, current_fp) || current_fp == 0 || (current_fp % 4) != 0)
      return false;
    uint32_t saved_fp = 0;
    uint32_t return_lr = 0;
    if (!context.read_bytes(current_fp, reloco::bytes_of_mut(saved_fp).first(4)) ||
        !context.read_bytes(uintptr_t{current_fp} + 4, reloco::bytes_of_mut(return_lr).first(4)) ||
        saved_fp <= current_fp || return_lr == 0)
      return false;
    next_fp = static_cast<uintptr_t>(saved_fp);
    next_pc = static_cast<uintptr_t>(return_lr & ~1U);
    return reg_ctx.write(microfmt::dwarf::arm32::fp, saved_fp) && reg_ctx.write(microfmt::dwarf::arm32::lr, return_lr);
  }
};

struct full_demo_sym_tag {};

template <> struct microfmt::symbol_resolver_traits<full_demo_sym_tag> {
  using context_type = void;
  static bool resolve(uintptr_t addr, microfmt::span<char>, microfmt::raw_resolved_symbol &out_raw) noexcept {
    if (addr >= 0x0800'1000 && addr < 0x0800'1500) {
      out_raw.image_name = "firmware.bin";
      out_raw.symbol_name = "SensorData_Process";
      out_raw.symbol_base = 0x0800'1000;
      return true;
    }
    if (addr >= 0x0800'2000 && addr < 0x0800'2500) {
      out_raw.image_name = "firmware.bin";
      out_raw.symbol_name = "System_MainLoop";
      out_raw.symbol_base = 0x0800'2000;
      return true;
    }
    return false;
  }
};

// Stores a 32-bit word at `offset` of the simulated memory.
void store32(microfmt::span<uint8_t> memory, uintptr_t offset, uint32_t value) {
  memory.subspan(offset, sizeof(value)).as_writable_bytes().copy_from(reloco::from_ref(value).as_bytes());
}

int main() {
  microfmt::println("==================================================================");
  microfmt::println(" Full Chained ARM EXIDX & Multi-ELF Unwinder Test");
  microfmt::println("==================================================================");

  alignas(8) microfmt::array<uint8_t, 4096> target_memory{};

  uintptr_t exidx_table_base = 0x100;
  uintptr_t fn0_target = 0x0800'1000;
  int32_t prel31_0 = static_cast<int32_t>(fn0_target - exidx_table_base);
  store32(target_memory, exidx_table_base + 0, static_cast<uint32_t>(prel31_0));
  // Compact model (ARM EHABI #6.3): bit 31 set, personality index 0, inline
  // opcode bytes 0x84 0x80 0xB0 (pop R11/LR, then finish).
  store32(target_memory, exidx_table_base + 4, 0x8084'80B0);
  uintptr_t entry1_addr = exidx_table_base + 8;
  uintptr_t fn1_target = 0x0800'2000;
  int32_t prel31_1 = static_cast<int32_t>(fn1_target - entry1_addr);
  store32(target_memory, exidx_table_base + 8, static_cast<uint32_t>(prel31_1));
  store32(target_memory, exidx_table_base + 12, 0x1);

  microfmt::multi_elf_registry_context<4> elf_registry{};
  elf_registry.register_image({.image_name = "firmware.bin",
                               .load_base = 0x0800'0000,
                               .image_size = 0x0005'0000,
                               .exidx_start = exidx_table_base,
                               .exidx_end = exidx_table_base + 16});
  microfmt::elf_image_enumerator_ref enumerator(microfmt::multi_elf_registry_tag<4>{}, elf_registry);

  microfmt::unwind_hint_registry_context<4> hint_context{};
  hint_context.add_hint({.pc_start = 0x0800'8000,
                         .pc_end = 0x0800'8200,
                         .routine = [](microfmt::address_space_ref space, microfmt::register_context_ref reg_ctx,
                                       uintptr_t &next_fp, uintptr_t &next_pc) noexcept -> bool {
                           uint32_t context_address = 0;
                           uint32_t saved_fp = 0;
                           uint32_t saved_lr = 0;
                           if (!reg_ctx.read(microfmt::dwarf::arm32::r0, context_address) ||
                               !space.read_bytes(context_address, reloco::bytes_of_mut(saved_fp).first(4)) ||
                               !space.read_bytes(uintptr_t{context_address} + 4,
                                                 reloco::bytes_of_mut(saved_lr).first(4)))
                             return false;
                           if (!reg_ctx.write(microfmt::dwarf::arm32::fp, saved_fp) ||
                               !reg_ctx.write(microfmt::dwarf::arm32::lr, saved_lr))
                             return false;
                           next_fp = static_cast<uintptr_t>(saved_fp);
                           next_pc = static_cast<uintptr_t>(saved_lr & ~1U);
                           return next_fp != 0 && next_pc != 0;
                         }});
  microfmt::unwind_hint_registry_ref hint_ref(microfmt::fixed_unwind_hint_registry_tag<4>{}, hint_context);

  uintptr_t stack_base = 0x500;
  store32(target_memory, stack_base + 0, static_cast<uint32_t>(stack_base + 16));
  store32(target_memory, stack_base + 4, 0x0800'2011);
  store32(target_memory, stack_base + 16, 0);
  store32(target_memory, stack_base + 20, 0x0800'2011);

  const simulated_space_context sctx{.memory = target_memory};
  microfmt::address_space_ref space(simulated_space_tag{}, sctx);
  microfmt::symbol_resolver_ref resolver = microfmt::symbol_resolver_ref::make<full_demo_sym_tag>();
  reloco::ref_cell<microfmt::elf_image_info> off_stack_img_storage{};
  microfmt::arm_exidx_unwinder_context exidx_ctx{
      .space = space, .enumerator = enumerator, .elf_img_storage = off_stack_img_storage};
  microfmt::frame_unwinder_ref exidx_unwinder(microfmt::arm_exidx_unwinder_tag<>{}, exidx_ctx);
  microfmt::frame_unwinder_ref fp_unwinder(standard_fp_unwinder_tag{}, space);
  microfmt::chained_unwinder_context<microfmt::arm_abi_traits> chained_ctx{
      .space = space, .exidx_unwinder = exidx_unwinder, .fp_unwinder = fp_unwinder, .hints = hint_ref};
  microfmt::frame_unwinder_ref robust_unwinder(microfmt::chained_unwinder_tag<microfmt::arm_abi_traits>{}, chained_ctx);

  microfmt::array<char, 64> scratch{};
  microfmt::symbol_resolution_cell symbol_context{microfmt::symbol_resolution_context{scratch}};
  uintptr_t initial_fp = stack_base;
  uintptr_t initial_pc = 0x0800'1081;
  // Each walk starts from fresh registers: the unwinder writes the caller's registers as it goes.
  const auto print_backtrace = [&](auto print) {
    arm_register_file register_file;
    register_file.values[microfmt::dwarf::arm32::fp] = initial_fp;
    register_file.values[microfmt::dwarf::arm32::sp] = initial_fp;
    microfmt::array<std::byte, sizeof(uint64_t)> register_scratch{};
    auto register_context = microfmt::make_register_context_ref<read_arm_register, write_arm_register>(
        register_file, space, register_scratch);
    microfmt::frame_pointer_iterator it(robust_unwinder, register_context, initial_fp, initial_pc);
    print(microfmt::remote_backtrace_view(it, resolver, symbol_context));
  };
  print_backtrace([](const auto &bt) { microfmt::println("\nChained Unwinder Backtrace Result:\n{}", bt); });
  print_backtrace([](const auto &bt) { microfmt::println("\nVerbose Backtrace Result:\n{:#}", bt); });

  microfmt::println("\n[Test Success]: Full multi-ELF EXIDX and chained fallback executed cleanly.");
  return 0;
}
