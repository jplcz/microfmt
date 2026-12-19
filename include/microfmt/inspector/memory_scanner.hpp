// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file memory_scanner.hpp
 * @brief Architecture-generic scanner that processes raw addresses from
 * abstract sources or register contexts, classifies them, and
 * suppresses hex dumps for sensitive or executable pointer categories. */

#include "../formatters/hexdump.hpp"
#include "../microfmt.hpp"
#include "address_space.hpp"
#include "dwarf_abi.hpp"
#include "memory_classifier.hpp"
#include "register_context.hpp"
#include "symbol_resolver.hpp"
#include <cstdint>
#include <type_traits>
#include <utility>

namespace microfmt {

template <typename Tag> struct address_source_traits;

/**
 * @brief Type-erased abstract source iterator providing addresses to scan.
 */
class RELOCO_POINTER address_source_ref {
public:
  constexpr address_source_ref() noexcept = default;

  template <typename Tag, typename Context, typename Traits = address_source_traits<Tag>,
            std::enable_if_t<std::is_convertible_v<const Context *, const typename Traits::context_type *>, int> = 0>
  constexpr address_source_ref(Tag, const Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : ctx_(static_cast<const typename Traits::context_type *>(&ctx)), next_fn_(&next_entry<Tag>) {}

  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr address_source_ref(Tag, Context &&) = delete;

  template <typename Tag, typename Context, typename Traits = address_source_traits<Tag>>
  [[nodiscard]] static constexpr address_source_ref make(const Context &ctx RELOCO_LIFETIMEBOUND) noexcept {
    return address_source_ref(Tag{}, ctx);
  }

  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  static address_source_ref make(Context &&) = delete;

  [[nodiscard]] bool next(uintptr_t &out_addr) const noexcept {
    if (next_fn_ == nullptr || !ctx_)
      return false;
    return next_fn_(ctx_.get(), out_addr);
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return next_fn_ != nullptr; }

private:
  // The context a constructor stored for Tag's entry: Tag's own context_type.
  template <typename Tag>
  [[nodiscard]] static const typename address_source_traits<Tag>::context_type &
  context_of(const void *context RELOCO_LIFETIMEBOUND) noexcept {
    using context_type = typename address_source_traits<Tag>::context_type;
    RELOCO_UNSAFE("next_entry<Tag> is paired only with a context_type of Tag, stored by the constructor, which keeps "
                  "it borrowed (lifetime_capture_by) for as long as the handle lives") {
      return *static_cast<const context_type *>(context);
    }
  }

  template <typename Tag> static bool next_entry(const void *context, uintptr_t &out_addr) noexcept {
    return address_source_traits<Tag>::next(context_of<Tag>(context), out_addr);
  }

  value_ptr<const void> ctx_{};
  bool (*next_fn_)(const void *ctx, uintptr_t &out_addr) noexcept {nullptr};
};

template <typename Tag> class RELOCO_OWNER address_source {
public:
  using traits_type = address_source_traits<Tag>;
  using context_type = typename traits_type::context_type;

  constexpr explicit address_source(context_type context) noexcept : context_(std::move(context)) {}

  [[nodiscard]] constexpr context_type &context() & noexcept RELOCO_LIFETIMEBOUND { return context_; }

  [[nodiscard]] constexpr const context_type &context() const & noexcept RELOCO_LIFETIMEBOUND { return context_; }

  [[nodiscard]] constexpr address_source_ref ref() const & noexcept RELOCO_LIFETIMEBOUND {
    return address_source_ref(Tag{}, context_);
  }

  context_type &context() && = delete;
  const context_type &context() const && = delete;
  address_source_ref ref() const && = delete;

private:
  context_type context_;
};

/**
 * @brief Optional memory-scanner behavior and caller-owned symbol storage.
 *
 * The scanner borrows @ref symbol_scratch for each symbol lookup and never
 * allocates a symbol-name buffer on its stack.
 */
struct MICROFMT_API_CLASS RELOCO_POINTER memory_scanner_options {
  /// Maximum number of bytes dumped for a readable data address.
  size_t dump_bytes{80};
  /// Resolver used for addresses classified as code or data.
  symbol_resolver_ref symbol_resolver{};
  /// Whether resolved Itanium names are demangled while printing.
  bool demangle_symbols{true};
};

/**
 * @brief Caller-owned reusable storage for memory scanning.
 *
 * Keep this context in static, arena, or heap storage when stack usage is
 * constrained. A context may be reused between scans but must not be shared by
 * concurrent scans.
 */
struct MICROFMT_API_CLASS RELOCO_POINTER memory_scanner_context {
  memory_scanner_options options{};
  /// Caller-owned scratch storage passed to the symbol resolver.
  span<char> symbol_scratch{};
  memory_region_info region_info{};
  raw_resolved_symbol raw_symbol{};
  resolved_symbol_info resolved_symbol{};
  /// One hex-dump line, read from the target (the dump itself is described on the stack).
  reloco::array<uint8_t, 16> dump_line_buffer{};
};

/**
 * @brief Utility scanner for inspecting, classifying, and conditionally
 * hex-dumping memory addresses.
 */
class MICROFMT_API_CLASS memory_scanner {
public:
  /**
   * @brief Scans architecture-specific register candidates followed by a
   * sequence of explicit raw addresses.
   * @tparam AbiTraits Architecture-specific register and ABI traits.
   */
  template <typename AbiTraits>
  static void scan_and_dump(address_space_ref space, memory_classifier_ref classifier, register_context_ref reg_ctx,
                            span<const uintptr_t> raw_addresses, memory_scanner_context &context,
                            const sink &out) noexcept {
    size_t index = 0;

    // If a register context is provided, scan the architecture's ordered
    // pointer-bearing GPR candidates.
    if (reg_ctx) {
      for (const auto &reg_desc : AbiTraits::register_traits::address_registers()) {
        typename AbiTraits::register_type reg_val = 0;
        if (reg_ctx.read(reg_desc.index, reg_val) && reg_val != 0) {
          microfmt::format_to(out, "[{}] -> ", reg_desc.name);
          process_address(space, classifier, index++, static_cast<uintptr_t>(reg_val), context, out);
        }
      }
    }

    // Scan explicit raw address span
    for (uintptr_t addr : raw_addresses) {
      process_address(space, classifier, index++, addr, context, out);
    }
  }

  /**
   * @brief Scans addresses dynamically pulled from a type-erased abstract
   * source.
   */
  static void scan_and_dump(address_space_ref space, memory_classifier_ref classifier, address_source_ref source,
                            memory_scanner_context &context, const sink &out) noexcept {
    if (!source)
      return;

    size_t index = 0;
    uintptr_t addr = 0;
    while (source.next(addr)) {
      process_address(space, classifier, index++, addr, context, out);
    }
  }

private:
  static void process_address(address_space_ref space, memory_classifier_ref classifier, size_t index, uintptr_t addr,
                              memory_scanner_context &context, const sink &out) noexcept {
    context.region_info = {};
    const bool classified = classifier && classifier.classify_address(addr, context.region_info);
    const auto &info = context.region_info;

    microfmt::format_to(out, "  #{:<2} addr={:#018x} | type=", index, addr);

    if (classified) {
      print_region_type(out, info.type);
      microfmt::format_to(out, " [{:#x} - {:#x}]", info.start_address, info.end_address);
    } else {
      out.write("unknown/unmapped");
    }

    if (classified && context.options.symbol_resolver && is_symbolic_region(info.type)) {
      context.resolved_symbol = {};
      if (context.options.symbol_resolver.resolve(addr, context.symbol_scratch, context.raw_symbol,
                                                  context.resolved_symbol) &&
          context.resolved_symbol.has_symbol()) {
        const auto &symbol = context.resolved_symbol;
        out.write(" | symbol=");
        if (context.options.demangle_symbols) {
          microfmt::format_to(out, "{}", as_demangled(symbol.symbol_name));
        } else {
          out.write(symbol.symbol_name);
        }
        if (symbol.offset_from_symbol != 0) {
          microfmt::format_to(out, "+{:#x}", symbol.offset_from_symbol);
        }
      }
    }

    // Determine whether dereferencing (memory reading/dumping) is permitted for
    // this type
    bool allow_deref = classified && info.readable;
    if (allow_deref) {
      switch (info.type) {
      case memory_region_type::kernel_code:
      case memory_region_type::direct_map:
      case memory_region_type::user_code:
      case memory_region_type::device_mmio:
      case memory_region_type::guard_page:
      case memory_region_type::ns_map:
      case memory_region_type::ns_device_mmio:
        allow_deref = false; // Do not dereference code, direct maps, MMIO,
                             // guard pages, or NS maps
        break;
      case memory_region_type::unknown:
      case memory_region_type::kernel_data:
      case memory_region_type::kernel_stack:
      case memory_region_type::process_stack:
      case memory_region_type::struct_pages:
      case memory_region_type::kernel_heap:
      case memory_region_type::user_data:
      default:
        break;
      }
    }

    out.write("\n");

    if (!space || context.options.dump_bytes == 0 || !allow_deref)
      return;

    size_t bytes_to_dump = (context.options.dump_bytes > 80) ? 80 : context.options.dump_bytes;
    if (classified && info.end_address > addr) {
      const size_t bytes_in_region = static_cast<size_t>(info.end_address - addr);
      if (bytes_to_dump > bytes_in_region)
        bytes_to_dump = bytes_in_region;
    }

    const auto reader = [&space](uintptr_t source_address, span<uint8_t> destination) noexcept -> size_t {
      return space.read_bytes(source_address, destination.as_writable_bytes()) ? destination.size() : 0;
    };
    format_hexdump(hexdump_checked(addr, bytes_to_dump, reader, 16, true), context.dump_line_buffer.as_span(), out);
  }

  [[nodiscard]] static constexpr bool is_symbolic_region(memory_region_type type) noexcept {
    switch (type) {
    case memory_region_type::kernel_code:
    case memory_region_type::kernel_data:
    case memory_region_type::user_code:
    case memory_region_type::user_data:
      return true;
    case memory_region_type::unknown:
    case memory_region_type::kernel_stack:
    case memory_region_type::process_stack:
    case memory_region_type::direct_map:
    case memory_region_type::struct_pages:
    case memory_region_type::kernel_heap:
    case memory_region_type::device_mmio:
    case memory_region_type::guard_page:
    case memory_region_type::ns_map:
    case memory_region_type::ns_device_mmio:
    default:
      return false;
    }
  }

  static void print_region_type(const sink &out, memory_region_type type) noexcept {
    switch (type) {
    case memory_region_type::kernel_code:
      out.write("kernel_code");
      break;
    case memory_region_type::kernel_data:
      out.write("kernel_data");
      break;
    case memory_region_type::kernel_stack:
      out.write("kernel_stack");
      break;
    case memory_region_type::process_stack:
      out.write("process_stack");
      break;
    case memory_region_type::direct_map:
      out.write("direct_map");
      break;
    case memory_region_type::struct_pages:
      out.write("struct_pages");
      break;
    case memory_region_type::kernel_heap:
      out.write("kernel_heap");
      break;
    case memory_region_type::user_code:
      out.write("user_code");
      break;
    case memory_region_type::user_data:
      out.write("user_data");
      break;
    case memory_region_type::device_mmio:
      out.write("device_mmio");
      break;
    case memory_region_type::guard_page:
      out.write("guard_page");
      break;
    case memory_region_type::ns_map:
      out.write("ns_map");
      break;
    case memory_region_type::ns_device_mmio:
      out.write("ns_device_mmio");
      break;
    case memory_region_type::unknown:
    default:
      out.write("unknown");
      break;
    }
  }
};

} // namespace microfmt