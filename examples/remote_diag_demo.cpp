// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/inspector/address_space.hpp>
#include <microfmt/inspector/remote_diagnostics.hpp>
#include <microfmt/inspector/symbol_resolver.hpp>
#include <microfmt/sinks/stdio.hpp>

#if UINTPTR_MAX < UINT64_MAX

int main() { return 0; }

#else

// ============================================================================
// Mock Kernel Environment (Space + Resolver)
// ============================================================================

struct kernel_space_tag {};

// The kernel's RAM; a kernel address is kKernelVBase plus an offset into it.
struct kernel_memory_ctx {
  microfmt::span<const uint8_t> ram;
};

template <> struct microfmt::address_space_traits<kernel_space_tag> {
  using context_type = kernel_memory_ctx;

  static constexpr uintptr_t kKernelVBase = 0xffff'8000'0000'0000ULL; // the RAM's virtual window

  static bool read_bytes(const context_type &context, uintptr_t addr, microfmt::span<std::byte> dest) noexcept {
    if (addr < kKernelVBase || addr - kKernelVBase > context.ram.size() ||
        dest.size() > context.ram.size() - (addr - kKernelVBase)) {
      return false; // Fault outside valid mapped RAM
    }
    dest.copy_from(context.ram.subspan(addr - kKernelVBase, dest.size()).as_bytes());
    return true;
  }

  static bool read_string(const context_type &context, uintptr_t addr, microfmt::span<char> dest, size_t &out_len,
                          bool &null_term) noexcept {
    if (addr < kKernelVBase || addr - kKernelVBase >= context.ram.size()) {
      return false;
    }
    const microfmt::span<const uint8_t> src = context.ram.subspan(addr - kKernelVBase);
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

struct kernel_sym_tag {};

template <> struct microfmt::symbol_resolver_traits<kernel_sym_tag> {
  using context_type = void;

  static bool resolve(uintptr_t addr, microfmt::span<char>, microfmt::raw_resolved_symbol &out_raw) noexcept {
    // Exact handler symbols
    if (addr >= 0xffff'8000'0000'1000ULL && addr < 0xffff'8000'0000'1100ULL) {
      out_raw.image_name = "vmlinux";
      out_raw.image_load_base = 0xffff'8000'0000'0000ULL;
      out_raw.symbol_name = "_ZN6kernel2fs10ext4_writeEPcm";
      out_raw.symbol_base = 0xffff'8000'0000'1000ULL;
      out_raw.is_exact = (addr == 0xffff'8000'0000'1000ULL);
      return true;
    }

    // Unmapped/faulting region located inside kernel module region
    if (addr >= 0xffff'8000'0010'0000ULL && addr < 0xffff'8000'0011'0000ULL) {
      out_raw.image_name = "faulty_driver.ko";
      out_raw.image_load_base = 0xffff'8000'0010'0000ULL;
      return true;
    }

    return false;
  }
};

// ============================================================================
// Struct Definitions
// ============================================================================

struct FileOperations {
  uintptr_t read_fn;
  uintptr_t write_fn;
  uintptr_t release_fn;
};
RELOCO_FROM_BYTES(FileOperations);

template <> struct microfmt::formatter<FileOperations> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const FileOperations &fops, const sink &out) const noexcept {
    microfmt::format_to(out, "fops(read={:#x}, write={:#x}, release={:#x})", fops.read_fn, fops.write_fn,
                        fops.release_fn);
  }
};

// ============================================================================
// Execution
// ============================================================================

int main() {
  alignas(16) microfmt::array<uint8_t, 4096> simulated_kernel_ram{};

  // Base setup: kernel RAM maps [0xffff800000000000 .. +4096]
  constexpr uintptr_t kVBase = 0xffff'8000'0000'0000ULL;

  // Place valid FileOperations struct at kVBase + 0x200
  FileOperations fops{};
  fops.read_fn = 0;                  // null
  fops.write_fn = kVBase + 0x1000;   // points to kernel::fs::ext4_write
  fops.release_fn = kVBase + 0x1024; // inside ext4_write+0x24
  microfmt::span<uint8_t>(simulated_kernel_ram)
      .subspan(0x200, sizeof(fops))
      .as_writable_bytes()
      .copy_from(reloco::from_ref(fops).as_bytes());

  const kernel_memory_ctx mem_ctx{.ram = simulated_kernel_ram};

  microfmt::address_space_ref space(kernel_space_tag{}, mem_ctx);
  microfmt::symbol_resolver_ref resolver = microfmt::symbol_resolver_ref::make<kernel_sym_tag>();

  microfmt::array<char, 64> scratch{};
  microfmt::symbol_resolution_cell symbol_context{microfmt::symbol_resolution_context{scratch}};
  alignas(alignof(FileOperations)) microfmt::array<std::byte, sizeof(FileOperations)> fops_scratch{};

  microfmt::println("==================================================================");
  microfmt::println(" Symbol-Aware Pointer Dereferencing & Fault Diagnostics");
  microfmt::println("==================================================================");

  // Inspect valid struct
  auto valid_ref = microfmt::remote_diag_ref<FileOperations>(kVBase + 0x200, space, resolver,
                                                             microfmt::span<std::byte>(fops_scratch), symbol_context);
  microfmt::println("Valid Struct      : {}", valid_ref);

  // Dereference and symbolize function pointers
  auto loaded_fops = valid_ref.load();
  if (loaded_fops) {
    microfmt::remote_fn_ptr fn_write(loaded_fops->write_fn, resolver, symbol_context);
    microfmt::remote_fn_ptr fn_rel(loaded_fops->release_fn, resolver, symbol_context);

    microfmt::println("Write Hook        : {}", fn_write);
    microfmt::println("Release Hook      : {}", fn_rel);
    microfmt::println("Release (Verbose) : {:#}", fn_rel);
  }

  // Unmapped read inside module -> Module-relative fault diagnostic
  auto mod_fault_ref = microfmt::remote_diag_ref<FileOperations>(
      0xffff'8000'0010'4200ULL, space, resolver, microfmt::span<std::byte>(fops_scratch), symbol_context);
  microfmt::println("Module Fault      : {}", mod_fault_ref);

  // Completely unmapped read -> Raw hex fault diagnostic
  auto bad_fault_ref = microfmt::remote_diag_ref<FileOperations>(
      0x0000'0000'dead'beefULL, space, resolver, microfmt::span<std::byte>(fops_scratch), symbol_context);
  microfmt::println("Unmapped Fault    : {}", bad_fault_ref);

  return 0;
}

#endif
