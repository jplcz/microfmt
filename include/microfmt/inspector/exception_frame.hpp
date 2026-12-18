// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file exception_frame.hpp @brief Trap/exception frame decoding, iteration,
 * and formattable trap summaries. */

#include "address_space.hpp"
#include "frame_pointer.hpp"
#include "symbol_resolver.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace microfmt {

// ============================================================================
// Normalized Trap Context Snapshot
// ============================================================================

/**
 * @brief Normalized, architecture-independent snapshot of a trap context.
 */
struct MICROFMT_API_CLASS trap_context {
  /**
   * @brief Nested trap level (`0` = primary/top fault).
   */
  uint32_t trap_level{0}; // 0 = primary/top fault, 1 = nested exception, etc.
  /**
   * @brief Address of the raw architecture trap frame.
   */
  uintptr_t trap_frame_addr{0}; // Address of the raw architecture pt_regs/frame
  /**
   * @brief Faulting instruction pointer (RIP/PC/ELR).
   */
  uintptr_t pc{0}; // Faulting instruction pointer (RIP/PC/ELR)
  /**
   * @brief Faulting stack pointer (RSP/SP).
   */
  uintptr_t sp{0}; // Faulting stack pointer (RSP/SP)
  /**
   * @brief Faulting frame pointer (RBP/FP/x29).
   */
  uintptr_t fp{0}; // Faulting frame pointer (RBP/FP/x29)
  /**
   * @brief Link register (AArch64/ARM32), or `0` on x86.
   */
  uintptr_t lr{0}; // Link register (AArch64/ARM32) or 0 (x86)
  /**
   * @brief Vector number, trap error code, or exception syndrome register.
   */
  uint64_t vector_or_reason{0}; // Vector number, trap error code, or ESR
  /**
   * @brief `true` when the trap originated in user mode.
   */
  bool is_user_mode{false}; // True if origin was user mode
};

// ============================================================================
// Customization Point (exception_frame_traits)
// ============================================================================

/**
 * @brief Static customization point for decoding architecture trap frames.
 * @tparam ArchTag Tag identifying the architecture.
 */
template <typename ArchTag> struct exception_frame_traits;

// ============================================================================
// Type-Erased Exception Frame Accessor (2 Words)
// ============================================================================

/**
 * @brief Type-erased, two-word handle decoding exception/trap frames.
 */
class RELOCO_POINTER exception_frame_ref {
public:
  /**
   * @brief Virtual table of trap-frame operations.
   */
  struct vtable {
    /**
     * @brief Decodes a raw trap frame. See @ref exception_frame_ref::decode.
     */
    bool (*decode)(const void *ctx, uintptr_t trap_frame_addr, trap_context &out_trap) noexcept = nullptr;
    /**
     * @brief Finds the next nested trap frame. See
     * @ref exception_frame_ref::next_trap_frame.
     */
    bool (*next_trap_frame)(const void *ctx, uintptr_t current_trap_frame_addr,
                            uintptr_t &next_trap_frame_addr) noexcept = nullptr;
    /**
     * @brief Describes a vector/reason code. See
     * @ref exception_frame_ref::describe_reason.
     */
    microfmt::string_view (*describe_reason)(const void *ctx, uint64_t vector_or_reason) noexcept = nullptr;
  };

  /**
   * @brief Constructs an empty (invalid) handle.
   */
  constexpr exception_frame_ref() noexcept = default;

  /**
   * @brief Constructs a handle for a stateless architecture tag.
   * @tparam ArchTag Architecture tag type.
   * @tparam Traits Specialized traits, enabled when `context_type` is `void`.
   */
  template <typename ArchTag, typename Traits = exception_frame_traits<ArchTag>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  constexpr explicit exception_frame_ref(ArchTag) noexcept : ctx_(nullptr), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<ArchTag>>()) {}

  /**
   * @brief Constructs a handle for a stateful architecture tag.
   * @tparam ArchTag Architecture tag type.
   * @tparam Context Concrete context type.
   * @tparam Traits Specialized traits, enabled when `context_type` is non-void
   * and @p Context converts to it.
   * @param ctx Context object decoding trap frames.
   */
  template <typename ArchTag, typename Context, typename Traits = exception_frame_traits<ArchTag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type> &&
                                 std::is_convertible_v<const Context *, const typename Traits::context_type *>,
                             int> = 0>
  constexpr exception_frame_ref(ArchTag,
                                const Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : ctx_(static_cast<const typename Traits::context_type *>(&ctx)), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<ArchTag>>()) {}

  template <typename ArchTag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr exception_frame_ref(ArchTag, Context &&) = delete;

  /**
   * @brief Creates a handle for a stateless architecture tag.
   * @tparam ArchTag Architecture tag type.
   * @tparam Traits Specialized traits, enabled when `context_type` is `void`.
   * @return An @ref exception_frame_ref for the tag.
   */
  template <typename ArchTag, typename Traits = exception_frame_traits<ArchTag>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  [[nodiscard]] static constexpr exception_frame_ref make() noexcept {
    return exception_frame_ref(ArchTag{});
  }

  /**
   * @brief Creates a handle for a stateful architecture tag.
   * @tparam ArchTag Architecture tag type.
   * @tparam Context Concrete context type.
   * @tparam Traits Specialized traits, enabled when `context_type` is non-void.
   * @param ctx Context object decoding trap frames.
   * @return An @ref exception_frame_ref bound to @p ctx.
   */
  template <typename ArchTag, typename Context, typename Traits = exception_frame_traits<ArchTag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type>, int> = 0>
  [[nodiscard]] static constexpr exception_frame_ref make(const Context &ctx RELOCO_LIFETIMEBOUND) noexcept {
    return exception_frame_ref(ArchTag{}, ctx);
  }

  template <typename ArchTag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  static exception_frame_ref make(Context &&) = delete;

  /**
   * @brief Decodes raw trap frame memory into a uniform @ref trap_context.
   * @param trap_frame_addr Address of the raw trap frame.
   * @param out_trap Receives the decoded, normalized snapshot.
   * @return `true` on success, `false` when the handle is empty or decoding
   * fails.
   */
  [[nodiscard]] bool decode(uintptr_t trap_frame_addr, trap_context &out_trap) const noexcept {
    if (!vtbl_)
      return false;
    return vtbl_->decode(ctx_.get(), trap_frame_addr, out_trap);
  }

  /**
   * @brief Follows links to outer/nested trap frames.
   * @param current_trap_frame_addr Address of the current trap frame.
   * @param next_trap_frame_addr Receives the next trap frame address.
   * @return `true` when a next frame was found.
   */
  [[nodiscard]] bool next_trap_frame(uintptr_t current_trap_frame_addr,
                                     uintptr_t &next_trap_frame_addr) const noexcept {
    if (!vtbl_)
      return false;
    return vtbl_->next_trap_frame(ctx_.get(), current_trap_frame_addr, next_trap_frame_addr);
  }

  /**
   * @brief Returns a textual description of a vector/reason code.
   * @param vector_or_reason Vector number or reason code.
   * @return Human-readable description, or an empty view when unavailable.
   */
  [[nodiscard]] microfmt::string_view describe_reason(uint64_t vector_or_reason) const noexcept {
    if (!vtbl_ || vtbl_->describe_reason == nullptr)
      return {};
    return vtbl_->describe_reason(ctx_.get(), vector_or_reason);
  }

  /**
   * @brief Reports whether the handle is bound to a decoder.
   * @return `true` when the handle is valid.
   */
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return static_cast<bool>(vtbl_); }

private:
  template <typename ArchTag>
  static bool decode_entry(const void *context, uintptr_t address, trap_context &trap) noexcept {
    using context_type = typename exception_frame_traits<ArchTag>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      return exception_frame_traits<ArchTag>::decode(address, trap);
    } else {
      const auto &typed_context = context_as<const context_type>(context);
      return exception_frame_traits<ArchTag>::decode(typed_context, address, trap);
    }
  }

  template <typename ArchTag>
  static bool next_entry(const void *context, uintptr_t address, uintptr_t &next_address) noexcept {
    using context_type = typename exception_frame_traits<ArchTag>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      return exception_frame_traits<ArchTag>::next_trap_frame(address, next_address);
    } else {
      const auto &typed_context = context_as<const context_type>(context);
      return exception_frame_traits<ArchTag>::next_trap_frame(typed_context, address,
                                                              next_address);
    }
  }

  template <typename ArchTag>
  static microfmt::string_view describe_entry(const void *context, uint64_t reason) noexcept {
    using context_type = typename exception_frame_traits<ArchTag>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      return microfmt::string_view(exception_frame_traits<ArchTag>::describe_reason(reason));
    } else {
      const auto &typed_context = context_as<const context_type>(context);
      return microfmt::string_view(
          exception_frame_traits<ArchTag>::describe_reason(typed_context, reason));
    }
  }

  // The context a constructor stored next to ArchTag's table: entries of s_vtbl<ArchTag> run only on it.
  template <typename Context> [[nodiscard]] static Context &context_as(const void *context RELOCO_LIFETIMEBOUND) noexcept {
    RELOCO_UNSAFE("s_vtbl<ArchTag> is paired only with a context of ArchTag's context_type, stored by the "
                  "constructor, which keeps it borrowed for as long as the handle lives") {
      return *static_cast<Context *>(const_cast<void *>(context));
    }
  }

  template <typename ArchTag>
  static constexpr vtable s_vtbl{&decode_entry<ArchTag>, &next_entry<ArchTag>, &describe_entry<ArchTag>};

  value_ptr<const void> ctx_{};
  reloco::static_ptr<const vtable> vtbl_{};
};

template <typename Tag, bool Stateless = std::is_void_v<typename exception_frame_traits<Tag>::context_type>>
class exception_frame;

template <typename Tag> class RELOCO_OWNER exception_frame<Tag, false> {
public:
  using traits_type = exception_frame_traits<Tag>;
  using context_type = typename traits_type::context_type;

  constexpr explicit exception_frame(context_type context) noexcept : context_(std::move(context)) {}

  [[nodiscard]] constexpr context_type &context() & noexcept RELOCO_LIFETIMEBOUND {
    return context_;
  }

  [[nodiscard]] constexpr const context_type &context() const & noexcept RELOCO_LIFETIMEBOUND {
    return context_;
  }

  [[nodiscard]] constexpr exception_frame_ref ref() const & noexcept RELOCO_LIFETIMEBOUND {
    return exception_frame_ref(Tag{}, context_);
  }

  context_type &context() && = delete;
  const context_type &context() const && = delete;
  exception_frame_ref ref() const && = delete;

private:
  context_type context_;
};

template <typename Tag> class exception_frame<Tag, true> {
public:
  [[nodiscard]] static constexpr exception_frame_ref ref() noexcept { return exception_frame_ref(Tag{}); }
};

// ============================================================================
// Type-Erased Exception Frame Iterator
// ============================================================================

/**
 * @brief Forward-only cursor iterating over a chain of trap frames.
 */
class MICROFMT_API_CLASS RELOCO_POINTER exception_frame_iterator {
public:
  /**
   * @brief Constructs an empty (invalid) iterator.
   */
  constexpr exception_frame_iterator() noexcept = default;

  /**
   * @brief Constructs an iterator rooted at the given trap frame.
   * @param decoder Trap-frame decoder driving the iteration.
   * @param initial_trap_frame_addr Address of the first trap frame.
   */
  constexpr exception_frame_iterator(exception_frame_ref decoder RELOCO_LIFETIMEBOUND,
                                     uintptr_t initial_trap_frame_addr) noexcept
      : decoder_(decoder), raw_frame_addr_(initial_trap_frame_addr), is_valid_(initial_trap_frame_addr != 0) {
    if (is_valid_) {
      load_current();
    }
  }

  /**
   * @brief Returns the current decoded trap context.
   * @return Reference to the current @ref trap_context.
   */
  [[nodiscard]] constexpr const trap_context &operator*() const & noexcept RELOCO_LIFETIMEBOUND { return current_; }
  const trap_context &operator*() const && = delete;
  /**
   * @brief Returns the current decoded trap context.
   * @return Pointer to the current @ref trap_context.
   */
  [[nodiscard]] constexpr const trap_context *operator->() const & noexcept RELOCO_LIFETIMEBOUND { return &current_; }
  const trap_context *operator->() const && = delete;

  /**
   * @brief Reports whether the iterator is positioned on a trap frame.
   * @return `true` while the current frame is valid.
   */
  [[nodiscard]] constexpr bool has_value() const noexcept { return is_valid_; }
  /**
   * @brief Reports whether the iterator is positioned on a trap frame.
   * @return `true` while the current frame is valid.
   */
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_valid_; }

  /**
   * @brief Advances to the next (outer/nested) trap frame.
   * @return `false` when the chain ends.
   */
  bool next() noexcept {
    if (!is_valid_)
      return false;

    uintptr_t next_raw_addr = 0;
    if (!decoder_.next_trap_frame(raw_frame_addr_, next_raw_addr) || next_raw_addr == 0) {
      is_valid_ = false;
      return false;
    }

    raw_frame_addr_ = next_raw_addr;
    current_level_++;
    return load_current();
  }

  /**
   * @brief Pre-increment advancing to the next trap frame.
   * @return This iterator.
   */
  exception_frame_iterator &operator++() & noexcept {
    next();
    return *this;
  }

  /**
   * @brief Visitor-style traversal over the trap chain.
   * @tparam Visitor Callable accepting `const trap_context &` and returning
   * `bool` (`true` = continue).
   * @param visitor Visitor invoked per trap frame.
   * @param max_traps Maximum trap level to visit.
   */
  template <typename Visitor> void for_each_trap(Visitor &&visitor, uint32_t max_traps = 8) noexcept {
    while (is_valid_ && current_.trap_level < max_traps) {
      if (!visitor(current_)) {
        break;
      }
      next();
    }
  }

private:
  bool load_current() noexcept {
    if (!decoder_.decode(raw_frame_addr_, current_)) {
      is_valid_ = false;
      return false;
    }
    current_.trap_level = current_level_;
    current_.trap_frame_addr = raw_frame_addr_;
    return true;
  }

  /// Trap-frame decoder.
  exception_frame_ref decoder_{};
  /// Raw address of the current trap frame.
  uintptr_t raw_frame_addr_{};
  /// Current decoded trap context.
  trap_context current_{};
  /// Current nesting level.
  uint32_t current_level_{0};
  /// Validity flag.
  bool is_valid_{false};
};

// ============================================================================
// Formattable Exception & Trap Summary View
// ============================================================================

/**
 * @brief Formattable summary view of a trap context.
 */
class MICROFMT_API_CLASS RELOCO_POINTER remote_trap_view {
public:
  /**
   * @brief Constructs a trap summary view.
   * @param trap The decoded trap context to summarize.
   * @param decoder Trap-frame decoder (used for reason descriptions).
   * @param resolver Symbol resolver for PCs.
   * @param symbol_context Caller-owned symbol-resolution scratch and state.
   */
  constexpr remote_trap_view(const trap_context &trap, exception_frame_ref decoder RELOCO_LIFETIMEBOUND,
                             symbol_resolver_ref resolver RELOCO_LIFETIMEBOUND,
                             symbol_resolution_context &symbol_context RELOCO_LIFETIMEBOUND) noexcept
      : trap_(trap), decoder_(decoder), resolver_(resolver), symbol_context_(&symbol_context) {}

  /**
   * @brief Returns the wrapped trap context.
   * @return Reference to the @ref trap_context.
   */
  [[nodiscard]] constexpr const trap_context &trap() const noexcept RELOCO_LIFETIMEBOUND { return trap_; }
  /**
   * @brief Returns the trap-frame decoder handle.
   * @return Bound @ref exception_frame_ref.
   */
  [[nodiscard]] constexpr exception_frame_ref decoder() const noexcept { return decoder_; }
  /**
   * @brief Returns the symbol resolver handle.
   * @return Bound @ref symbol_resolver_ref.
   */
  [[nodiscard]] constexpr symbol_resolver_ref resolver() const noexcept { return resolver_; }
  [[nodiscard]] constexpr symbol_resolution_context &symbol_context() const noexcept RELOCO_LIFETIMEBOUND {
    return *symbol_context_;
  }

private:
  /// Wrapped trap context.
  trap_context trap_{};
  /// Trap-frame decoder handle.
  exception_frame_ref decoder_{};
  /// Symbol resolver handle.
  symbol_resolver_ref resolver_{};
  /// Caller-owned symbol-resolution scratch and state.
  value_ptr<symbol_resolution_context> symbol_context_{};
};

/**
 * @brief Formatter for @ref remote_trap_view.
 *
 * Emits a multi-line summary with the trap level, mode, reason, PC, SP, FP,
 * and optionally LR. A leading `#` in the specifier requests verbose symbol
 * output.
 */
template <> struct formatter<remote_trap_view> {
  /**
   * @brief Output mode: `'#'` = verbose symbols, `'\0'` = standard.
   */
  char mode{'\0'};

  /**
   * @brief Parses the leading `#` mode flag.
   * @param ctx Format parse context exposing the specifier text.
   */
  constexpr void parse(format_parse_context &ctx) noexcept {
    const auto spec = ctx.spec();
    if (!spec.empty() && spec.front() == '#') {
      mode = '#';
    }
  }

  /**
   * @brief Renders the trap summary.
   * @param view The trap view to format.
   * @param out Destination sink.
   */
  void format(const remote_trap_view &view, const sink &out) const noexcept {
    const auto &trap = view.trap();
    const microfmt::string_view desc = view.decoder().describe_reason(trap.vector_or_reason);

    microfmt::format_to(out, "[Trap Level {} @ {:#x}] Mode: {}\n", trap.trap_level, trap.trap_frame_addr,
                        trap.is_user_mode ? "User" : "Kernel");

    if (!desc.empty()) {
      microfmt::format_to(out, "  Reason : {} ({:#x})\n", desc, trap.vector_or_reason);
    } else if (trap.vector_or_reason != 0) {
      microfmt::format_to(out, "  Vector : {:#x}\n", trap.vector_or_reason);
    }

    microfmt::format_to(out, "  PC     : ");
    const remote_fn_ptr pc_sym(trap.pc, view.resolver(), view.symbol_context());
    if (mode == '#') {
      microfmt::format_to(out, "{:#}\n", pc_sym);
    } else {
      microfmt::format_to(out, "{}\n", pc_sym);
    }

    microfmt::format_to(out, "  SP     : {:#x}\n", trap.sp);
    microfmt::format_to(out, "  FP     : {:#x}", trap.fp);
    if (trap.lr != 0) {
      microfmt::format_to(out, "\n  LR     : ");
      const remote_fn_ptr lr_sym(trap.lr, view.resolver(), view.symbol_context());
      microfmt::format_to(out, "{}", lr_sym);
    }
  }
};

} // namespace microfmt
