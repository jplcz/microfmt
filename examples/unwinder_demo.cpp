// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <iostream>
#include <microfmt/inspector/address_space.hpp>
#include <microfmt/inspector/hybrid_unwinder.hpp>
#include <microfmt/inspector/symbol_resolver.hpp>
#include <microfmt/sinks/stdio.hpp>
#include <reloco/cell.hpp>

#if UINTPTR_MAX < UINT64_MAX

int main() { return 0; }

#else

// ============================================================================
// Mock Kernel & User Symbol Table
// ============================================================================

struct arch_x86_64_tag {};

struct arch_unwinder_context {
  microfmt::address_space_ref space;
  uintptr_t stack_floor{0}; // Lower bound (e.g. current SP)
  uintptr_t stack_ceil{0};  // Upper bound (e.g. stack top/base)
};

struct arch_register_state {
  uint64_t fp{0};
  uint64_t pc{0};
};

struct page_fault_matcher_tag {};

// The registers are shared with the register context, which reads them: a cell, written whole (Rust's Cell).
using arch_registers = reloco::cell<arch_register_state>;

struct page_fault_matcher_context {
  uintptr_t trap_frame;
  uintptr_t user_fp;
  const arch_registers &registers;
};

template <> struct microfmt::exception_matcher_traits<page_fault_matcher_tag> {
  using context_type = page_fault_matcher_context;

  static bool match_trap_frame(const context_type &context, uintptr_t, uintptr_t pc, uintptr_t &out_addr) noexcept {
    if (pc < 0xffff'8000'0010'0200ULL || pc >= 0xffff'8000'0010'0300ULL)
      return false;
    out_addr = context.trap_frame;
    context.registers.set({context.user_fp, 0x0000'0000'0040'1044ULL});
    return true;
  }
};

// What the register context reads and writes: the shared registers, reached through this handle.
struct RELOCO_POINTER arch_register_handle {
  const arch_registers &registers;
};

bool read_arch_register(const arch_register_handle &handle, microfmt::address_space_ref, uint32_t dwarf_reg,
                        microfmt::span<std::byte> out_value) noexcept {
  const arch_register_state state = handle.registers.get();
  if (out_value.size() != sizeof(uint64_t))
    return false;
  if (dwarf_reg == microfmt::dwarf::x86_64::fp)
    out_value.copy_from(reloco::from_ref(state.fp).as_bytes());
  else if (dwarf_reg == microfmt::dwarf::x86_64::pc)
    out_value.copy_from(reloco::from_ref(state.pc).as_bytes());
  else
    return false;
  return true;
}

bool write_arch_register(arch_register_handle &handle, microfmt::address_space_ref, uint32_t dwarf_reg,
                         microfmt::span<const std::byte> in_value) noexcept {
  if (in_value.size() != sizeof(uint64_t))
    return false;
  arch_register_state state = handle.registers.get();
  if (dwarf_reg == microfmt::dwarf::x86_64::fp)
    reloco::from_ref(state.fp).as_writable_bytes().copy_from(in_value);
  else if (dwarf_reg == microfmt::dwarf::x86_64::pc)
    reloco::from_ref(state.pc).as_writable_bytes().copy_from(in_value);
  else
    return false;
  handle.registers.set(state);
  return true;
}

struct trap_x86_64_tag {};

struct arch_trap_context {
  microfmt::address_space_ref space;
};

template <> struct microfmt::frame_unwinder_traits<arch_x86_64_tag> {
  using context_type = arch_unwinder_context;

  static bool step(const context_type &context, microfmt::register_context_ref reg_ctx, uintptr_t /*current_pc*/,
                   uintptr_t &next_fp, uintptr_t &next_pc) noexcept {
    uint64_t raw_fp = 0;
    if (!reg_ctx.read(microfmt::dwarf::x86_64::fp, raw_fp))
      return false;
    uintptr_t current_fp = static_cast<uintptr_t>(raw_fp);
    if (current_fp == 0 || (current_fp % 8) != 0)
      return false;
    if (context.stack_floor != 0 && current_fp < context.stack_floor)
      return false;
    if (context.stack_ceil != 0 && (current_fp + 16) > context.stack_ceil)
      return false;

    uint64_t saved_rbp = 0;
    uint64_t return_rip = 0;

    if (!context.space.read_bytes(current_fp, reloco::bytes_of_mut(saved_rbp).first(8)))
      return false;
    if (!context.space.read_bytes(current_fp + 8, reloco::bytes_of_mut(return_rip).first(8)))
      return false;

    // Stack grows downwards -> Caller FP must be strictly greater
    if (saved_rbp <= current_fp || return_rip == 0)
      return false;

    next_fp = static_cast<uintptr_t>(saved_rbp);
    next_pc = static_cast<uintptr_t>(return_rip);
    return reg_ctx.write(microfmt::dwarf::x86_64::fp, saved_rbp) &&
           reg_ctx.write(microfmt::dwarf::x86_64::pc, return_rip);
  }
};

struct symbol_tag {};
template <> struct microfmt::symbol_resolver_traits<symbol_tag> {
  using context_type = void;
  static bool resolve(uintptr_t addr, microfmt::span<char>, microfmt::raw_resolved_symbol &out_raw) noexcept {
    // Kernel symbols
    if (addr >= 0xffff'8000'0010'0000ULL && addr < 0xffff'8000'0010'0100ULL) {
      out_raw.image_name = "vmlinux";
      out_raw.symbol_name = "page_fault_handler";
      out_raw.symbol_base = 0xffff'8000'0010'0000ULL;
      return true;
    }
    if (addr >= 0xffff'8000'0010'0200ULL && addr < 0xffff'8000'0010'0300ULL) {
      out_raw.image_name = "vmlinux";
      out_raw.symbol_name = "asm_exc_page_fault"; // Trampoline site
      out_raw.symbol_base = 0xffff'8000'0010'0200ULL;
      return true;
    }

    // User-space symbols
    if (addr >= 0x0000'0000'0040'1000ULL && addr < 0x0000'0000'0040'2000ULL) {
      out_raw.image_name = "user_app";
      out_raw.symbol_name = "_ZN4core8database5queryEPKc";
      out_raw.symbol_base = 0x0000'0000'0040'1000ULL;
      return true;
    }
    if (addr >= 0x0000'0000'0040'2000ULL && addr < 0x0000'0000'0040'3000ULL) {
      out_raw.image_name = "user_app";
      out_raw.symbol_name = "main";
      out_raw.symbol_base = 0x0000'0000'0040'2000ULL;
      return true;
    }
    return false;
  }
};

template <> struct microfmt::exception_frame_traits<trap_x86_64_tag> {
  using context_type = arch_trap_context;

  // ==========================================================================
  //  Decode x86-64 pt_regs memory layout into normalized trap_context
  // ==========================================================================
  static bool decode(const context_type &context, uintptr_t trap_frame_addr, trap_context &out_trap) noexcept {
    if (trap_frame_addr == 0)
      return false;

    // Ensure space reference is valid
    if (!context.space)
      return false;

    uint64_t rip = 0;
    uint64_t rsp = 0;
    uint64_t rbp = 0;
    uint64_t cs = 0;
    uint64_t orig_rax = 0;

    // Standard Linux x86_64 struct pt_regs byte offsets:
    //   +0x20: rbp (saved frame pointer)
    //   +0x70: orig_rax (vector number or syscall code)
    //   +0x78: rip (instruction pointer)
    //   +0x80: cs  (code segment selector)
    //   +0x90: rsp (stack pointer)
    constexpr size_t kRbpOffset = 0x20;
    constexpr size_t kOrigRaxOffset = 0x70;
    constexpr size_t kRipOffset = 0x78;
    constexpr size_t kCsOffset = 0x80;
    constexpr size_t kRspOffset = 0x90;

    // Safely read registers across the address space boundary
    if (!context.space.read_bytes(trap_frame_addr + kRipOffset, reloco::bytes_of_mut(rip)))
      return false;
    if (!context.space.read_bytes(trap_frame_addr + kCsOffset, reloco::bytes_of_mut(cs)))
      return false;
    if (!context.space.read_bytes(trap_frame_addr + kRspOffset, reloco::bytes_of_mut(rsp)))
      return false;
    if (!context.space.read_bytes(trap_frame_addr + kRbpOffset, reloco::bytes_of_mut(rbp)))
      return false;

    // Non-fatal optional fields
    std::ignore = context.space.read_bytes(trap_frame_addr + kOrigRaxOffset, reloco::bytes_of_mut(orig_rax));

    // Populate the normalized target-agnostic trap snapshot
    out_trap.pc = static_cast<uintptr_t>(rip);
    out_trap.sp = static_cast<uintptr_t>(rsp);
    out_trap.fp = static_cast<uintptr_t>(rbp);
    out_trap.lr = 0; // x86-64 uses hardware stack for return addresses instead
                     // of a link register (LR)
    out_trap.vector_or_reason = orig_rax;

    // In x86 long mode, lowest 2 bits of CS selector indicate privilege ring (3
    // = user mode, 0 = kernel mode)
    out_trap.is_user_mode = ((cs & 3) != 0);

    return true;
  }

  // ==========================================================================
  // Optional: Chain to nested/outer trap frames if present on stack
  // ==========================================================================
  static bool next_trap_frame(const context_type &, uintptr_t, uintptr_t &) noexcept {
    // Returning false indicates a single primary hardware frame (no nested IRQ
    // stack link)
    return false;
  }

  // ==========================================================================
  // Human-readable descriptions for x86-64 CPU exception vectors
  // ==========================================================================
  static microfmt::string_view describe_reason(const context_type &, uint64_t vector_or_reason) noexcept {
    switch (vector_or_reason) {
    case 0x00:
      return "Divide Error (#DE)";
    case 0x01:
      return "Debug (#DB)";
    case 0x03:
      return "Breakpoint (#BP)";
    case 0x04:
      return "Overflow (#OF)";
    case 0x05:
      return "BOUND Range Exceeded (#BR)";
    case 0x06:
      return "Invalid Opcode (#UD)";
    case 0x07:
      return "Device Not Available (#NM)";
    case 0x08:
      return "Double Fault (#DF)";
    case 0x0A:
      return "Invalid TSS (#TS)";
    case 0x0B:
      return "Segment Not Present (#NP)";
    case 0x0C:
      return "Stack-Segment Fault (#SS)";
    case 0x0D:
      return "General Protection Fault (#GP)";
    case 0x0E:
      return "Page Fault (#PF)";
    case 0x10:
      return "x87 FPU Floating-Point Error (#MF)";
    case 0x11:
      return "Alignment Check (#AC)";
    case 0x12:
      return "Machine Check (#MC)";
    case 0x13:
      return "SIMD Floating-Point Exception (#XM)";
    case 0x14:
      return "Virtualization Exception (#VE)";
    case 0x1E:
      return "Security Exception (#SX)";
    default:
      return {};
    }
  }
};

// Stores a 64-bit word at `offset` of the simulated memory.
void store(microfmt::span<uint8_t> ram, size_t offset, uint64_t value) {
  ram.subspan(offset, sizeof(value)).as_writable_bytes().copy_from(reloco::from_ref(value).as_bytes());
}

int main() {
  alignas(16) microfmt::array<uint8_t, 2048> simulated_ram{};
  const uintptr_t ram = reinterpret_cast<uintptr_t>(&simulated_ram);

  // --- Stack Layout ---
  // Kernel Stack: [0x1000 .. 0x1300]
  // User Stack:   [0x7ffe0000 .. 0x7ffe0200]

  // User Stack Frames
  const uintptr_t user_f1 = ram + 0x600; // main frame
  store(simulated_ram, 0x600, 0);        // Terminating frame
  store(simulated_ram, 0x608, 0);

  const uintptr_t user_f0 = ram + 0x500; // query() frame
  store(simulated_ram, 0x500, user_f1);
  store(simulated_ram, 0x508, 0x0000'0000'0040'2030ULL); // Return into main+0x30

  // Hardware pt_regs dumped on kernel entry (at simulated offset 0x200)
  const uintptr_t pt_regs = ram + 0x200;
  store(simulated_ram, 0x200 + 0x70, 0x0E);                     // Vector 14: Page Fault
  store(simulated_ram, 0x200 + 0x78, 0x0000'0000'0040'1044ULL); // Interrupted PC: query+0x44
  store(simulated_ram, 0x200 + 0x80, 0x33);                     // User CS
  store(simulated_ram, 0x200 + 0x90, user_f0);                  // User RSP
  store(simulated_ram, 0x200 + 0x20, user_f0);                  // User RBP

  // Kernel Stack Frames
  const uintptr_t k_f1 = ram + 0x100;                    // asm_exc_page_fault
  store(simulated_ram, 0x100, 0);                        // End of kernel FP chain
  store(simulated_ram, 0x108, 0xffff'8000'0010'0210ULL); // PC inside asm_exc_page_fault

  const uintptr_t k_f0 = ram + 0x080; // page_fault_handler
  store(simulated_ram, 0x080, k_f1);
  store(simulated_ram, 0x088, 0xffff'8000'0010'0208ULL); // Return into asm_exc_page_fault+0x8

  RELOCO_UNSAFE("the unwinder reads the local address space at the frame addresses above, all in simulated_ram") {
    // Transport & Traits
    microfmt::address_space_ref space(microfmt::local_space_tag{});
    microfmt::symbol_resolver_ref resolver = microfmt::symbol_resolver_ref::make<symbol_tag>();

    // Architecture FP unwinder
    arch_unwinder_context uctx{.space = space};
    microfmt::frame_unwinder_ref fp_unwinder(arch_x86_64_tag{}, uctx);

    // Exception frame decoder
    arch_trap_context tctx{.space = space};
    microfmt::exception_frame_ref trap_decoder(trap_x86_64_tag{}, tctx);

    // Initialize Hybrid Unwinder
    const uintptr_t initial_fp = k_f0;
    const uintptr_t initial_pc = 0xffff'8000'0010'0020ULL; // PC inside page_fault_handler
    const arch_registers register_state{arch_register_state{initial_fp, initial_pc}};

    // Matcher: Detects if PC is in 'asm_exc_page_fault', pointing to the saved
    // pt_regs
    microfmt::exception_matcher<page_fault_matcher_tag> matcher_owner(
        page_fault_matcher_context{pt_regs, user_f0, register_state});
    auto matcher = matcher_owner.ref();

    arch_register_handle register_handle{register_state};
    microfmt::array<std::byte, sizeof(uint64_t)> register_scratch{};
    auto register_context = microfmt::make_register_context_ref<read_arch_register, write_arch_register>(
        register_handle, space, register_scratch);

    microfmt::hybrid_stack_unwinder unwinder(fp_unwinder, trap_decoder, matcher, register_context, initial_fp,
                                             initial_pc);

    microfmt::array<char, 64> scratch{};
    microfmt::symbol_resolution_cell symbol_context{microfmt::symbol_resolution_context{scratch}};
    microfmt::hybrid_backtrace_view bt(unwinder, resolver, symbol_context);

    microfmt::println("==================================================================");
    microfmt::println(" Unified Hybrid Stack Unwinder Demo");
    microfmt::println("==================================================================");
    microfmt::println("{}", bt);
  }
  return 0;
}

#endif
