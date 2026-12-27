// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file sink.hpp @brief Type-erased structured logging sinks and console output. */

#include "../formatters/ansi.hpp"
#include "../formatters/reloco.hpp"
#include "../sinks/stdio.hpp"
#include "log_msg.hpp"
#include <cstddef>
#include <reloco/send_sync.hpp>
#include <string_view>
#include <type_traits>

namespace microfmt::log {

// ============================================================================
// Traits-Based Log Sink Provider Pattern
// ============================================================================
//
// Mirrors reloco's context_type-based provider pattern (see reloco's
// `docs/extending.md`, and `microfmt::address_space_ref`/
// `microfmt::sink_provider_ref` for the same shape elsewhere in this
// library): an empty tag selects a `log_sink_traits<Tag>` specialization
// declaring a `context_type` and a mandatory `log` operation (plus an
// optional `flush`); `log_sink` is the type-erased, two-word handle built
// from a tag and (for stateful backends) a context reference. No virtual
// interfaces, no allocation, and no runtime registration are involved.

/**
 * @brief Static customization point describing a log sink backend.
 *
 * Specialize for a tag type to provide `context_type` and `log`. Add
 * `flush` to expose that optional operation; omitting it makes it report as
 * unsupported through @ref log_sink::can_flush instead of failing at
 * compile time.
 *
 * For a stateless backend (writes purely through global/static state, e.g.
 * a free function taking no context), declare `using context_type = void;`
 * and drop the `value_ref<context_type>` parameter from every operation.
 *
 * @tparam Tag Tag identifying the log sink implementation.
 */
template <typename Tag> struct log_sink_traits;

namespace detail {

template <typename Tag, typename = void> struct has_log_sink_flush : std::false_type {};

template <typename Tag>
struct has_log_sink_flush<Tag, std::void_t<decltype(log_sink_traits<Tag>::flush(
                                   std::declval<typename log_sink_traits<Tag>::context_type &>()))>>
    : std::true_type {};

template <typename Tag, typename = void> struct has_stateless_log_sink_flush : std::false_type {};

template <typename Tag>
struct has_stateless_log_sink_flush<Tag, std::void_t<decltype(log_sink_traits<Tag>::flush())>> : std::true_type {};

// Whether Tag's operations take the context by `const &`, as a `sync_log_sink` calls them.
template <typename Tag, typename = void> struct has_shared_log_sink_log : std::false_type {};
template <typename Tag>
struct has_shared_log_sink_log<Tag, std::void_t<decltype(log_sink_traits<Tag>::log(
                                        std::declval<const typename log_sink_traits<Tag>::context_type &>(),
                                        std::declval<const log_msg &>()))>> : std::true_type {};

template <typename Tag, typename = void> struct has_shared_log_sink_flush : std::false_type {};
template <typename Tag>
struct has_shared_log_sink_flush<Tag, std::void_t<decltype(log_sink_traits<Tag>::flush(
                                          std::declval<const typename log_sink_traits<Tag>::context_type &>()))>>
    : std::true_type {};

} // namespace detail

/**
 * @brief Type-erased, two-word handle to a log sink backend, plus the
 * severity threshold below which records are dropped before ever reaching
 * the backend.
 *
 * Packs a context pointer and a vtable pointer into two words: no virtual
 * base class, no RTTI, and no allocation of its own. The bound context (for
 * stateful tags) must outlive every `log_sink` built from it.
 */
class MICROFMT_API_CLASS RELOCO_POINTER log_sink {
public:
  /**
   * @brief Virtual table of log sink operations.
   */
  struct vtable {
    /** @brief Emits a record. See @ref log_sink::log. */
    void (*log)(void *ctx, const log_msg &msg) noexcept = nullptr;
    /**
     * @brief Flushes buffered output. `nullptr` for backends whose traits
     * omit `flush`. See @ref log_sink::flush.
     */
    void (*flush)(void *ctx) noexcept = nullptr;
  };

  /**
   * @brief Constructs an empty (invalid) handle.
   */
  constexpr log_sink() noexcept = default;

  /**
   * @brief Constructs a handle for a stateless log sink tag.
   * @tparam Tag Log sink tag type.
   * @tparam Traits Specialized traits, enabled when `context_type` is `void`.
   * @param lvl Severity threshold below which records are dropped.
   */
  template <typename Tag, typename Traits = log_sink_traits<Tag>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  constexpr explicit log_sink(Tag, level lvl = level::trace) noexcept : vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()), lvl_(lvl) {}

  /**
   * @brief Constructs a handle for a stateful log sink tag.
   * @tparam Tag Log sink tag type.
   * @tparam Context Concrete context type.
   * @tparam Traits Specialized traits, enabled when `context_type` is
   * non-void and @p Context converts to it.
   * @param ctx Context object backing the writes.
   * @param lvl Severity threshold below which records are dropped.
   */
  template <typename Tag, typename Context, typename Traits = log_sink_traits<Tag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type> &&
                                 std::is_convertible_v<Context *, typename Traits::context_type *>,
                             int> = 0>
  constexpr log_sink(Tag, Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS,
                     level lvl = level::trace) noexcept
      : ctx_(static_cast<typename Traits::context_type *>(&ctx)), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()), lvl_(lvl) {}

  // Refuses to bind to a temporary context, which would leave ctx_ dangling
  // the moment this constructor returns.
  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr log_sink(Tag, Context &&, level = level::trace) = delete;

  /**
   * @brief Emits @p msg to the underlying backend, honoring both the
   * record's own level check and this sink's configured threshold.
   */
  void log(const log_msg &msg) noexcept {
    if (static_cast<bool>(vtbl_) && msg.lvl >= lvl_) {
      vtbl_->log(ctx_.get(), msg);
    }
  }

  /**
   * @brief Reports whether the bound backend supports `flush`.
   */
  [[nodiscard]] constexpr bool can_flush() const noexcept { return static_cast<bool>(vtbl_) && vtbl_->flush != nullptr; }

  /**
   * @brief Flushes buffered output. A no-op when @ref can_flush is `false`.
   */
  void flush() noexcept {
    if (can_flush()) {
      vtbl_->flush(ctx_.get());
    }
  }

  void set_level(level l) noexcept { lvl_ = l; }
  [[nodiscard]] constexpr bool should_log(level l) const noexcept { return l >= lvl_; }

  /**
   * @brief Reports whether the handle is bound to a log sink backend.
   */
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return static_cast<bool>(vtbl_); }

private:
  template <typename Tag> static void log_entry(void *ctx, const log_msg &msg) noexcept {
    using context_type = typename log_sink_traits<Tag>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      (void)ctx;
      log_sink_traits<Tag>::log(msg);
    } else {
      auto &typed = context_as<context_type>(ctx);
      log_sink_traits<Tag>::log(typed, msg);
    }
  }

  template <typename Tag> [[nodiscard]] static constexpr auto flush_entry() noexcept {
    using context_type = typename log_sink_traits<Tag>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      if constexpr (detail::has_stateless_log_sink_flush<Tag>::value) {
        return +[](void *) noexcept { log_sink_traits<Tag>::flush(); };
      } else {
        return static_cast<void (*)(void *) noexcept>(nullptr);
      }
    } else if constexpr (detail::has_log_sink_flush<Tag>::value) {
      return +[](void *ctx) noexcept {
        auto &typed = context_as<context_type>(ctx);
        log_sink_traits<Tag>::flush(typed);
      };
    } else {
      return static_cast<void (*)(void *) noexcept>(nullptr);
    }
  }

  // The context a constructor stored next to Tag's table: entries of s_vtbl<Tag> run only on it.
  template <typename Context> [[nodiscard]] static Context &context_as(const void *context RELOCO_LIFETIMEBOUND) noexcept {
    RELOCO_UNSAFE("s_vtbl<Tag> is paired only with a context of Tag's context_type, stored by the constructor, which "
                  "keeps it borrowed for as long as the handle lives") {
      return *static_cast<Context *>(const_cast<void *>(context));
    }
  }

  template <typename Tag> static constexpr vtable s_vtbl{&log_entry<Tag>, flush_entry<Tag>()};

  value_ptr<void> ctx_{};
  reloco::static_ptr<const vtable> vtbl_{};
  level lvl_{level::trace};
};

/**
 * @brief Type-erased handle to a log sink backend that threads may share, as Rust's `&'a (dyn Log + Sync)`: the
 * handle `logger` stores. Same two-word-plus-vtable shape as @ref log_sink, but built only from Sync contexts (or
 * through the unsafe @ref unsynchronized) whose traits take the context by `const &`, so it is Send and Sync.
 */
class MICROFMT_API_CLASS RELOCO_POINTER sync_log_sink {
public:
  struct vtable {
    void (*log)(const void *ctx, const log_msg &msg) noexcept = nullptr;
    /** @brief `nullptr` when the backend cannot flush. */
    void (*flush)(const void *ctx) noexcept = nullptr;
  };

  constexpr sync_log_sink() noexcept = default;

  /** @brief Binds a stateless backend, which writes only through process-wide state. */
  template <typename Tag, typename Traits = log_sink_traits<Tag>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  constexpr explicit sync_log_sink(Tag, level lvl = level::trace) noexcept
      : vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()), lvl_(lvl) {}

  /** @brief Binds the Sync context @p ctx, which every thread holding a copy of the handle shares. */
  template <typename Tag, typename Context, typename Traits = log_sink_traits<Tag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type> &&
                                 std::is_convertible_v<const Context *, const typename Traits::context_type *> &&
                                 reloco::is_sync_v<typename Traits::context_type> &&
                                 detail::has_shared_log_sink_log<Tag>::value,
                             int> = 0>
  constexpr sync_log_sink(Tag, const Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS,
                          level lvl = level::trace) noexcept
      : sync_log_sink(Tag{}, static_cast<const typename Traits::context_type *>(&ctx), lvl) {}

  /**
   * @brief Binds a context that is not Sync. Unsafe: the caller keeps the handle, and every copy of it (a logger
   * holding it included), on one thread at a time, as with `allocator_ref::unsynchronized`.
   */
  template <typename Tag, typename Context, typename Traits = log_sink_traits<Tag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type> &&
                                 std::is_convertible_v<const Context *, const typename Traits::context_type *> &&
                                 detail::has_shared_log_sink_log<Tag>::value,
                             int> = 0>
  RELOCO_UNSAFE("callers keep the handle and its copies on one thread at a time: the context is not synchronized")
  [[nodiscard]] static constexpr sync_log_sink
      unsynchronized(Tag, const Context &ctx RELOCO_LIFETIMEBOUND, level lvl = level::trace) noexcept {
    return sync_log_sink(Tag{}, static_cast<const typename Traits::context_type *>(&ctx), lvl);
  }

  // A temporary context would dangle immediately.
  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr sync_log_sink(Tag, Context &&, level = level::trace) = delete;

  /** @brief Emits @p msg unless it is below this sink's threshold. */
  void log(const log_msg &msg) const noexcept {
    if (static_cast<bool>(vtbl_) && msg.lvl >= lvl_) {
      vtbl_->log(ctx_.get(), msg);
    }
  }

  [[nodiscard]] constexpr bool can_flush() const noexcept {
    return static_cast<bool>(vtbl_) && vtbl_->flush != nullptr;
  }

  /** @brief Flushes buffered output. A no-op when @ref can_flush is `false`. */
  void flush() const noexcept {
    if (can_flush()) {
      vtbl_->flush(ctx_.get());
    }
  }

  void set_level(level l) noexcept { lvl_ = l; }
  [[nodiscard]] constexpr bool should_log(level l) const noexcept { return l >= lvl_; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return static_cast<bool>(vtbl_); }

private:
  template <typename Tag>
  constexpr sync_log_sink(Tag, const typename log_sink_traits<Tag>::context_type *ctx RELOCO_LIFETIMEBOUND,
                          level lvl) noexcept
      : ctx_(ctx), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()), lvl_(lvl) {}

  template <typename Tag> using ctx_t = typename log_sink_traits<Tag>::context_type;

  template <typename Tag> static void log_entry(const void *ctx, const log_msg &msg) noexcept {
    if constexpr (std::is_void_v<ctx_t<Tag>>) {
      (void)ctx;
      log_sink_traits<Tag>::log(msg);
    } else {
      log_sink_traits<Tag>::log(context_as<ctx_t<Tag>>(ctx), msg);
    }
  }

  template <typename Tag> [[nodiscard]] static constexpr auto flush_entry() noexcept {
    if constexpr (std::is_void_v<ctx_t<Tag>>) {
      if constexpr (detail::has_stateless_log_sink_flush<Tag>::value) {
        return +[](const void *) noexcept { log_sink_traits<Tag>::flush(); };
      } else {
        return static_cast<void (*)(const void *) noexcept>(nullptr);
      }
    } else if constexpr (detail::has_shared_log_sink_flush<Tag>::value) {
      return +[](const void *ctx) noexcept { log_sink_traits<Tag>::flush(context_as<ctx_t<Tag>>(ctx)); };
    } else {
      return static_cast<void (*)(const void *) noexcept>(nullptr);
    }
  }

  // The context a constructor stored next to Tag's table: entries of s_vtbl<Tag> run only on it.
  template <typename Context>
  [[nodiscard]] static const Context &context_as(const void *context RELOCO_LIFETIMEBOUND) noexcept {
    RELOCO_UNSAFE("s_vtbl<Tag> is paired only with a context of Tag's context_type, stored by the constructor, which "
                  "keeps it borrowed for as long as the handle lives") {
      return *static_cast<const Context *>(context);
    }
  }

  template <typename Tag> static constexpr vtable s_vtbl{&log_entry<Tag>, flush_entry<Tag>()};

  value_ptr<const void> ctx_{};
  reloco::static_ptr<const vtable> vtbl_{};
  level lvl_{level::trace};
};

// ============================================================================
// Built-in Standard Sinks
// ============================================================================

// ANSI Color Console Sink (stdout / stderr)

/** @brief Tag selecting `stdout_color_sink<LineBufCap>` as a `log_sink` backend. */
template <std::size_t LineBufCap> struct stdout_color_sink_tag {};

/** @brief ANSI-colorized stdout adapter for structured log records. */
template <size_t LineBufCap = 256> class stdout_color_sink {
public:
  stdout_color_sink() noexcept = default;

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(stdout_color_sink_tag<LineBufCap>{}, *this);
  }

  void log_impl(const log_msg &msg) const noexcept {
    buffer_sink<LineBufCap> buf;
    auto out = buf.as_sink();

    // Timestamp: [HH:MM:SS.mmm]
    microfmt::format_to(out, "[{}] ", msg.time);

    // Logger Tag
    if (!msg.logger_name.empty()) {
      microfmt::format_to(out, "[{}] ", msg.logger_name);
    }

    // Colorized Level Tag
    switch (msg.lvl) {
    case level::trace:
      microfmt::format_to(out, "[{}] ", ansi::gray("TRACE"));
      break;
    case level::debug:
      microfmt::format_to(out, "[{}] ", ansi::cyan("DEBUG"));
      break;
    case level::info:
      microfmt::format_to(out, "[{}] ", ansi::green("INFO "));
      break;
    case level::warn:
      microfmt::format_to(out, "[{}] ", ansi::yellow("WARN "));
      break;
    case level::err:
      microfmt::format_to(out, "[{}] ", ansi::red("ERROR"));
      break;
    case level::critical:
      microfmt::format_to(
          out, "[{}] ",
          ansi::styled("CRIT ", ansi::style{ansi::color::bright_white, ansi::color::red, ansi::attribute::bold}));
      break;
    case level::off:
    default:
      break;
    }

    if (msg.scope.has_value()) {
      microfmt::format_to(out, "{}: ", msg.scope.value());
    }

    // Message payload + newline
    microfmt::format_to(out, "{}\n", msg.payload);

    // Output to direct stdout file descriptor
    auto term = stdout_sink();
    term.write(buf.view());
  }
};

template <std::size_t LineBufCap> struct log_sink_traits<stdout_color_sink_tag<LineBufCap>> {
  using context_type = stdout_color_sink<LineBufCap>;

  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
};

} // namespace microfmt::log

template <>
struct RELOCO_UNSAFE("built only from Sync contexts, or through unsynchronized(), whose callers keep it on one thread; "
                     "every entry takes the context by const &") reloco::is_send<microfmt::log::sync_log_sink>
    : std::true_type {};
template <>
struct RELOCO_UNSAFE("built only from Sync contexts, or through unsynchronized(), whose callers keep it on one thread; "
                     "every entry takes the context by const &") reloco::is_sync<microfmt::log::sync_log_sink>
    : std::true_type {};
