// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file address_space.hpp @brief Type-erased remote address-space access and
 * remote string/object views. */

#include "../microfmt.hpp"
#include "../reloco.hpp"
#include "../scratch_allocator.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string_view>
#include <type_traits>
#include <utility>
namespace microfmt {

enum class address_space_error {
  invalid_handle,
  invalid_address,
  invalid_buffer,
  empty_buffer,
  read_failed,
  write_unsupported,
  write_failed,
};

struct MICROFMT_API_CLASS string_chunk {
  size_t length{};
  bool null_terminated{};
};

template <typename Tag> struct address_space_traits;

enum class remote_load_error {
  null_address,
  scratch_too_small,
  scratch_misaligned,
  invalid_address_space,
  read_failed,
};

namespace detail {

constexpr uintptr_t add_address_offset(uintptr_t address, ptrdiff_t offset) noexcept {
  if (offset >= 0)
    return address + static_cast<uintptr_t>(offset);

  const auto magnitude = static_cast<uintptr_t>(-(offset + 1)) + uintptr_t{1};
  return address - magnitude;
}

template <typename Tag, typename = void> struct has_address_space_write_bytes : std::false_type {};

template <typename Tag>
struct has_address_space_write_bytes<
    Tag, std::void_t<decltype(address_space_traits<Tag>::write_bytes(
             std::declval<const typename address_space_traits<Tag>::context_type &>(),
             std::declval<uintptr_t>(), std::declval<span<const std::byte>>()))>>
    : std::is_same<decltype(address_space_traits<Tag>::write_bytes(
                       std::declval<const typename address_space_traits<Tag>::context_type &>(),
                       std::declval<uintptr_t>(), std::declval<span<const std::byte>>())),
                   bool> {};

template <typename Tag, typename = void> struct has_stateless_address_space_write_bytes : std::false_type {};

template <typename Tag>
struct has_stateless_address_space_write_bytes<
    Tag, std::void_t<decltype(address_space_traits<Tag>::write_bytes(std::declval<uintptr_t>(),
                                                                      std::declval<span<const std::byte>>()))>>
    : std::is_same<decltype(address_space_traits<Tag>::write_bytes(std::declval<uintptr_t>(),
                                                                   std::declval<span<const std::byte>>())),
                   bool> {};

} // namespace detail

// ============================================================================
// Static Customization Point
// ============================================================================

/**
 * @brief Static customization point describing a remote address space.
 *
 * Specialize for a tag type to provide `context_type`, `read_bytes`, and
 * `read_string` implementations. Add `write_bytes` to expose writable target
 * memory; omitting it creates a read-only address space. They take spans, as a
 * Rust trait takes `&mut [u8]`: a backend cannot write past what it is given.
 *
 * @code
 * template <> struct microfmt::address_space_traits<my_tag> {
 *   using context_type = my_target;   // or void for a stateless space
 *   static bool read_bytes(const my_target &t, uintptr_t addr, span<std::byte> dest) noexcept;
 *   static bool write_bytes(const my_target &t, uintptr_t addr, span<const std::byte> src) noexcept;
 *   static bool read_string(const my_target &t, uintptr_t addr, span<char> dest, size_t &out_len,
 *                           bool &null_term) noexcept;
 * };
 * @endcode
 *
 * @tparam Tag Tag identifying the address-space implementation.
 */
/**
 * @brief Tag for the built-in local/self address space.
 *
 * Used when the visited memory belongs to the currently executing process. The space reads and writes this
 * process's memory at whatever address it is given, so creating the tag is unsafe: its creator vouches that every
 * address used through the space is valid for the access (Rust: `unsafe` to make such a handle).
 */
struct local_space_tag {
  RELOCO_UNSAFE("every address read or written through the space must be valid for that access: the space reads "
                "and writes this process's memory directly")
  constexpr explicit local_space_tag() noexcept = default;
};

/**
 * @brief Traits for the built-in @ref local_space_tag.
 *
 * Reads directly through ordinary pointers; the context type is `void`.
 */
template <> struct address_space_traits<local_space_tag> {
  using context_type = void;

  /**
   * @brief Copies `dest.size()` bytes from `addr` into `dest`.
   * @return `true` on success, `false` for a null address.
   */
  static bool read_bytes(uintptr_t addr, span<std::byte> dest) noexcept {
    if (addr == 0)
      return false;
    if (dest.empty())
      return true;
    RELOCO_UNSAFE("a local_space_tag exists only where its creator vouched that the addresses read are valid") {
      std::memcpy(dest.data(), reinterpret_cast<const void *>(addr), dest.size());
    }
    return true;
  }

  /**
   * @brief Copies `src` to `addr`.
   * @return `true` on success, `false` for a null address.
   */
  static bool write_bytes(uintptr_t addr, span<const std::byte> src) noexcept {
    if (addr == 0)
      return false;
    if (src.empty())
      return true;
    RELOCO_UNSAFE("a local_space_tag exists only where its creator vouched that the addresses written are valid") {
      std::memcpy(reinterpret_cast<void *>(addr), src.data(), src.size());
    }
    return true;
  }

  /**
   * @brief Reads a string until a null terminator or until @p dest is full.
   * @param out_len Receives the number of characters read.
   * @param null_term Receives whether a null terminator was encountered.
   * @return `true` on success, `false` for a null address.
   */
  static bool read_string(uintptr_t addr, span<char> dest, size_t &out_len, bool &null_term) noexcept {
    if (addr == 0)
      return false;
    for (size_t i = 0; i < dest.size(); ++i) {
      RELOCO_UNSAFE("a local_space_tag exists only where its creator vouched that the addresses read are valid") {
        dest[i] = reinterpret_cast<const char *>(addr)[i];
      }
      if (dest[i] == '\0') {
        out_len = i;
        null_term = true;
        return true;
      }
    }
    out_len = dest.size();
    null_term = false;
    return true;
  }
};

// ============================================================================
// Minimal-Stack Type-Erased Transport (2 Words: ctx_ + vtbl_)
// ============================================================================

/**
 * @brief Type-erased, two-word handle to a remote address space.
 *
 * Packs a context pointer and a virtual table into two words, avoiding
 * allocations, RTTI, and virtual dispatch.
 */
class MICROFMT_API_CLASS RELOCO_POINTER address_space_ref {
public:
  /**
   * @brief Virtual table of address-space operations.
   */
  struct vtable {
    /**
     * @brief Reads raw bytes. See @ref address_space_ref::read_bytes.
     */
    bool (*read_bytes)(const void *ctx, uintptr_t addr, span<std::byte> dest) noexcept = nullptr;
    /**
     * @brief Writes raw bytes. See @ref address_space_ref::write_bytes.
     */
    bool (*write_bytes)(const void *ctx, uintptr_t addr, span<const std::byte> src) noexcept = nullptr;
    /**
     * @brief Reads a string. See @ref address_space_ref::read_string_chunk.
     */
    bool (*read_string)(const void *ctx, uintptr_t addr, span<char> dest, size_t &out_len,
                        bool &null_term) noexcept = nullptr;
  };

  /**
   * @brief Constructs an empty (invalid) handle.
   */
  constexpr address_space_ref() noexcept = default;

  /**
   * @brief Constructs a handle for a stateless address-space tag.
   * @tparam Tag Address-space tag type.
   * @tparam Traits Specialized traits, enabled when `context_type` is `void`.
   */
  template <typename Tag, typename Traits = address_space_traits<Tag>,
            std::enable_if_t<std::is_void_v<typename Traits::context_type>, int> = 0>
  constexpr explicit address_space_ref(Tag) noexcept : ctx_(nullptr), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()) {}

  /**
   * @brief Constructs a handle for a stateful address-space tag.
   * @tparam Tag Address-space tag type.
   * @tparam Context Concrete context type.
   * @tparam Traits Specialized traits, enabled when `context_type` is
   * non-void and @p Context converts to it.
   * @param ctx Context object providing the reads.
   */
  template <typename Tag, typename Context, typename Traits = address_space_traits<Tag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type> &&
                                 std::is_convertible_v<const Context *, const typename Traits::context_type *>,
                             int> = 0>
  constexpr address_space_ref(Tag, const Context &ctx RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : ctx_(static_cast<const typename Traits::context_type *>(&ctx)), vtbl_(reloco::static_ptr<const vtable>::template of<s_vtbl<Tag>>()) {}

  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  constexpr address_space_ref(Tag, Context &&) = delete;

  /**
   * @brief Creates a handle for a stateful address-space tag.
   * @tparam Tag Address-space tag type.
   * @tparam Context Concrete context type.
   * @tparam Traits Specialized traits, enabled when `context_type` is non-void.
   * @param ctx Context object providing the reads.
   * @return An @ref address_space_ref bound to @p ctx.
   */
  template <typename Tag, typename Context, typename Traits = address_space_traits<Tag>,
            std::enable_if_t<!std::is_void_v<typename Traits::context_type>, int> = 0>
  [[nodiscard]] static constexpr address_space_ref make(const Context &ctx RELOCO_LIFETIMEBOUND) noexcept {
    return address_space_ref(Tag{}, ctx);
  }

  template <typename Tag, typename Context, std::enable_if_t<!std::is_lvalue_reference_v<Context>, int> = 0>
  static address_space_ref make(Context &&) = delete;

  /**
   * @brief Fills @p dest with the bytes at @p addr in the remote address space.
   * @return Success, or an error identifying an invalid handle/address or a
   * backend read failure.
   */
  [[nodiscard]] expected<void, address_space_error> read_bytes(uintptr_t addr, span<std::byte> dest) const noexcept {
    if (!vtbl_)
      return reloco::unexpected(address_space_error::invalid_handle);
    if (addr == 0)
      return reloco::unexpected(address_space_error::invalid_address);
    if (!table().read_bytes(ctx_.get(), addr, dest))
      return reloco::unexpected(address_space_error::read_failed);
    return {};
  }

  /**
   * @brief Reads an object from the remote address space.
   * @tparam T Object type: valid for every bit pattern (`reloco::is_from_bytes_v`, zerocopy's `FromBytes`), since
   * the bytes come from another address space.
   * @param addr Absolute address of the object.
   * @param out_obj Receives the loaded object.
   * @return Success or the address-space error.
   */
  template <typename T>
  [[nodiscard]] expected<void, address_space_error> read(uintptr_t addr, T &out_obj) const noexcept {
    static_assert(reloco::is_from_bytes_v<T>, "read<T> makes a T from remote bytes: T must be valid for every bit "
                                              "pattern (RELOCO_FROM_BYTES, zerocopy's FromBytes)");
    return read_bytes(addr, reloco::bytes_of_mut(out_obj));
  }

  /**
   * @brief Reads and returns an object (see `read(addr, out_obj)`).
   * @param addr Absolute address of the object.
   * @return The loaded object or the address-space error.
   */
  template <typename T> [[nodiscard]] expected<T, address_space_error> read(uintptr_t addr) const noexcept {
    T object{};
    auto result = read(addr, object);
    if (!result)
      return reloco::unexpected(result.error());
    return object;
  }

  /**
   * @brief Writes @p src at @p addr in the remote address space.
   * @return Success, or an error identifying invalid input, an unsupported
   * write operation, or a backend write failure.
   */
  [[nodiscard]] expected<void, address_space_error> write_bytes(uintptr_t addr,
                                                                span<const std::byte> src) const noexcept {
    if (!vtbl_)
      return reloco::unexpected(address_space_error::invalid_handle);
    if (addr == 0)
      return reloco::unexpected(address_space_error::invalid_address);
    if (table().write_bytes == nullptr)
      return reloco::unexpected(address_space_error::write_unsupported);
    if (!table().write_bytes(ctx_.get(), addr, src))
      return reloco::unexpected(address_space_error::write_failed);
    return {};
  }

  /**
   * @brief Writes a trivially-copyable object into the remote address space.
   * @tparam T Object type (must be trivially copyable).
   * @param addr Absolute destination address.
   * @param object Object whose representation is written.
   * @return Success or the address-space error.
   */
  template <typename T>
  [[nodiscard]] expected<void, address_space_error> write(uintptr_t addr, const T &object) const noexcept {
    static_assert(std::is_trivially_copyable_v<T>, "Target type T must be trivially copyable");
    return write_bytes(addr, reloco::from_ref(object).as_bytes());
  }

  /**
   * @brief Reads a bounded chunk of a remote NUL-terminated string.
   * @param addr Absolute source address.
   * @param buffer Scratch buffer receiving the chunk.
   * @return Chunk metadata or an error identifying an invalid handle/address,
   * empty buffer, or backend read failure.
   */
  [[nodiscard]] expected<string_chunk, address_space_error> read_string_chunk(uintptr_t addr,
                                                                              span<char> buffer) const noexcept {
    if (!vtbl_)
      return reloco::unexpected(address_space_error::invalid_handle);
    if (addr == 0)
      return reloco::unexpected(address_space_error::invalid_address);
    if (buffer.empty())
      return reloco::unexpected(address_space_error::empty_buffer);

    string_chunk chunk{};
    if (!table().read_string(ctx_.get(), addr, buffer, chunk.length, chunk.null_terminated)) {
      return reloco::unexpected(address_space_error::read_failed);
    }
    return chunk;
  }

  /**
   * @brief Reports whether the handle is bound to an address space.
   * @return `true` when the handle is valid.
   */
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return static_cast<bool>(vtbl_); }

  /**
   * @brief Reports whether the bound backend provides write access.
   */
  [[nodiscard]] constexpr bool can_write() const noexcept { return static_cast<bool>(vtbl_) && table().write_bytes != nullptr; }

private:
  // Callers check vtbl_ first.
  [[nodiscard]] constexpr const vtable &table() const noexcept { return vtbl_.get(); }

  // The context a constructor stored for Tag's table: Tag's own context_type.
  template <typename Tag>
  [[nodiscard]] static const typename address_space_traits<Tag>::context_type &context_of(const void *context) noexcept {
    using context_type = typename address_space_traits<Tag>::context_type;
    RELOCO_UNSAFE("s_vtbl<Tag> is paired only with a context_type of Tag, stored by the constructor, which keeps it "
                  "borrowed (lifetime_capture_by) for as long as the handle lives") {
      return *static_cast<const context_type *>(context);
    }
  }

  template <typename Tag> [[nodiscard]] static constexpr auto write_bytes_entry() noexcept {
    using entry = bool (*)(const void *, uintptr_t, span<const std::byte>) noexcept;
    using context_type = typename address_space_traits<Tag>::context_type;
    if constexpr (std::is_void_v<context_type>) {
      if constexpr (detail::has_stateless_address_space_write_bytes<Tag>::value) {
        return static_cast<entry>([](const void *, uintptr_t address, span<const std::byte> source) noexcept {
          return address_space_traits<Tag>::write_bytes(address, source);
        });
      } else {
        return static_cast<entry>(nullptr);
      }
    } else if constexpr (detail::has_address_space_write_bytes<Tag>::value) {
      return static_cast<entry>([](const void *context, uintptr_t address, span<const std::byte> source) noexcept {
        return address_space_traits<Tag>::write_bytes(context_of<Tag>(context), address, source);
      });
    } else {
      return static_cast<entry>(nullptr);
    }
  }

  template <typename Tag>
  static bool read_bytes_entry(const void *context, uintptr_t address, span<std::byte> destination) noexcept {
    if constexpr (std::is_void_v<typename address_space_traits<Tag>::context_type>) {
      return address_space_traits<Tag>::read_bytes(address, destination);
    } else {
      return address_space_traits<Tag>::read_bytes(context_of<Tag>(context), address, destination);
    }
  }

  template <typename Tag>
  static bool read_string_entry(const void *context, uintptr_t address, span<char> destination, size_t &length,
                                bool &terminated) noexcept {
    if constexpr (std::is_void_v<typename address_space_traits<Tag>::context_type>) {
      return address_space_traits<Tag>::read_string(address, destination, length, terminated);
    } else {
      return address_space_traits<Tag>::read_string(context_of<Tag>(context), address, destination, length,
                                                    terminated);
    }
  }

  template <typename Tag>
  static constexpr vtable s_vtbl{&read_bytes_entry<Tag>, write_bytes_entry<Tag>(), &read_string_entry<Tag>};

  value_ptr<const void> ctx_{};
  reloco::static_ptr<const vtable> vtbl_{};
};

template <typename Tag, bool Stateless = std::is_void_v<typename address_space_traits<Tag>::context_type>>
class address_space;

template <typename Tag> class RELOCO_OWNER address_space<Tag, false> {
public:
  using traits_type = address_space_traits<Tag>;
  using context_type = typename traits_type::context_type;

  constexpr explicit address_space(context_type context) noexcept : context_(std::move(context)) {}

  [[nodiscard]] constexpr context_type &context() & noexcept RELOCO_LIFETIMEBOUND { return context_; }

  [[nodiscard]] constexpr const context_type &context() const & noexcept RELOCO_LIFETIMEBOUND { return context_; }

  [[nodiscard]] constexpr address_space_ref ref() const & noexcept RELOCO_LIFETIMEBOUND {
    return address_space_ref(Tag{}, context_);
  }

  context_type &context() && = delete;
  const context_type &context() const && = delete;
  address_space_ref ref() const && = delete;

private:
  context_type context_;
};

template <typename Tag> class address_space<Tag, true> {
public:
  constexpr explicit address_space(Tag tag) noexcept : tag_(tag) {}

  [[nodiscard]] constexpr address_space_ref ref() const noexcept { return address_space_ref(tag_); }

private:
  Tag tag_;
};

// ============================================================================
// Compact Views
// ============================================================================

/**
 * @brief Streaming view of a remote NUL-terminated string.
 *
 * Pulls the string through a reusable scratch buffer in bounded chunks to keep
 * stack usage minimal.
 */
class MICROFMT_API_CLASS RELOCO_POINTER remote_string_view {
public:
  /**
   * @brief Constructs an empty (null) view.
   */
  constexpr remote_string_view() noexcept = default;

  /**
   * @brief Constructs a view over a remote string.
   * @param addr Absolute address of the string.
   * @param space Address space the string lives in.
   * @param scratch Reusable chunk-read buffer.
   * @param max_limit Maximum characters to render.
   */
  constexpr remote_string_view(uintptr_t addr, address_space_ref space RELOCO_LIFETIMEBOUND,
                               span<char> scratch RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS,
                               size_t max_limit = 4096) noexcept
      : addr_(addr), space_(space), scratch_(scratch), max_limit_(max_limit) {}

  /**
   * @brief Constructs a view over a remote string using a fixed C array as
   * scratch.
   * @tparam N Size of the scratch array.
   * @param addr Absolute address of the string.
   * @param space Address space the string lives in.
   * @param scratch Reusable chunk-read buffer.
   * @param max_limit Maximum characters to render.
   */
  template <size_t N>
  constexpr remote_string_view(uintptr_t addr, address_space_ref space RELOCO_LIFETIMEBOUND,
                               char (&scratch RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS)[N],
                               size_t max_limit = 4096) noexcept
      : addr_(addr), space_(space), scratch_(scratch, N), max_limit_(max_limit) {}

  /**
   * @brief Returns the remote string address.
   * @return Absolute address, or `0` when null.
   */
  [[nodiscard]] constexpr uintptr_t address() const noexcept { return addr_; }
  /**
   * @brief Returns the address space handle.
   * @return Bound @ref address_space_ref.
   */
  [[nodiscard]] constexpr address_space_ref space() const noexcept { return space_; }
  /**
   * @brief Returns the scratch chunk buffer.
   * @return Scratch span used for chunked reads.
   */
  [[nodiscard]] constexpr span<char> scratch() const noexcept RELOCO_LIFETIMEBOUND { return scratch_; }
  /**
   * @brief Returns the maximum render length.
   * @return Character limit.
   */
  [[nodiscard]] constexpr size_t max_limit() const noexcept { return max_limit_; }

private:
  /// Remote string address.
  uintptr_t addr_{0};
  /// Address space handle.
  address_space_ref space_{};
  /// Scratch chunk buffer.
  span<char> scratch_{};
  /// Maximum render length.
  size_t max_limit_{4096};
};

/**
 * @brief Lazily-loaded reference to a trivially-copyable remote object.
 *
 * @tparam T Object type loaded into a caller-supplied scratch buffer.
 */
template <typename T> class RELOCO_POINTER remote_ref {
public:
  /**
   * @brief Constructs a remote object reference.
   * @param addr Absolute address of the object.
   * @param space Address space the object lives in.
   * @param scratch Reusable, properly-aligned scratch buffer (`>= sizeof(T)`).
   */
  constexpr remote_ref(uintptr_t addr, address_space_ref space RELOCO_LIFETIMEBOUND,
                       span<std::byte> scratch RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : addr_(addr), space_(space), scratch_(scratch) {}

  /**
   * @brief Constructs a remote object reference over a fixed C array.
   * @tparam N Size of the scratch array.
   * @param addr Absolute address of the object.
   * @param space Address space the object lives in.
   * @param scratch Reusable, properly-aligned scratch buffer.
   */
  template <size_t N>
  constexpr remote_ref(uintptr_t addr, address_space_ref space RELOCO_LIFETIMEBOUND,
                       std::byte (&scratch RELOCO_LIFETIMEBOUND)[N]) noexcept
      : addr_(addr), space_(space), scratch_(scratch, N) {}

  /**
   * @brief Returns the remote object address.
   * @return Absolute address, or `0` when null.
   */
  [[nodiscard]] constexpr uintptr_t address() const noexcept { return addr_; }
  /**
   * @brief Reports whether the reference points to address zero.
   * @return `true` when the reference is null.
   */
  [[nodiscard]] constexpr bool is_null() const noexcept { return addr_ == 0; }

  /**
   * @brief Loads the object into the scratch buffer.
   * @return The object in the scratch buffer, or a precise loading error.
   */
  [[nodiscard]] expected<std::reference_wrapper<T>, remote_load_error> load() const noexcept {
    static_assert(reloco::is_from_bytes_v<T>, "remote_ref<T> makes a T from remote bytes: T must be valid for every "
                                              "bit pattern (RELOCO_FROM_BYTES, zerocopy's FromBytes)");
    if (addr_ == 0)
      return reloco::unexpected(remote_load_error::null_address);
    if (scratch_.size() < sizeof(T))
      return reloco::unexpected(remote_load_error::scratch_too_small);
    auto staged = scratch_.first(sizeof(T)).template try_cast_to<T>();
    if (!staged)
      return reloco::unexpected(remote_load_error::scratch_misaligned);
    if (!space_)
      return reloco::unexpected(remote_load_error::invalid_address_space);
    if (!space_.read_bytes(addr_, scratch_.first(sizeof(T))))
      return reloco::unexpected(remote_load_error::read_failed);
    return std::ref(staged->front());
  }

private:
  /// Remote object address.
  uintptr_t addr_{0};
  /// Address space handle.
  address_space_ref space_{};
  /// Scratch buffer for the staged object.
  span<std::byte> scratch_{};
};

// ============================================================================
// microfmt Formatters
// ============================================================================

/**
 * @brief Formatter rendering a @ref remote_string_view.
 *
 * Emits `(null)` for the null view and `<invalid-space@0x..>` /
 * `<fault@0x..>` markers for read failures.
 */
template <> struct formatter<remote_string_view> {
  /**
   * @brief No-op parse; remote strings accept no format specifier.
   */
  constexpr void parse(format_parse_context &) noexcept {}

  /**
   * @brief Renders the remote string, chunk-by-chunk.
   * @param view The remote string view to format.
   * @param out Destination sink.
   */
  void format(const remote_string_view &view, const sink &out) const noexcept {
    if (view.address() == 0) {
      out.write("(null)");
      return;
    }

    if (!view.space() || view.scratch().empty()) {
      microfmt::format_to(out, "<invalid-space@{:#x}>", view.address());
      return;
    }

    uintptr_t cur = view.address();
    size_t total = 0;

    while (total < view.max_limit()) {
      auto chunk = view.space().read_string_chunk(cur, view.scratch());
      if (!chunk) {
        if (total == 0) {
          microfmt::format_to(out, "<fault@{:#x}>", view.address());
        } else {
          out.write("<fault>");
        }
        return;
      }

      const size_t chunk_len = chunk->length;
      if (chunk_len > 0) {
        const size_t limit_left = view.max_limit() - total;
        const size_t to_write = (chunk_len > limit_left) ? limit_left : chunk_len;
        out.write(microfmt::string_view(view.scratch().first(to_write)));
        total += to_write;
        cur += to_write;
      }

      if (chunk->null_terminated || total >= view.max_limit()) {
        break;
      }
    }

    if (total >= view.max_limit()) {
      out.write("...");
    }
  }
};

/**
 * @brief Formatter that lazily loads and renders a remote object via
 * @ref remote_ref.
 * @tparam T Referenced remote object type.
 */
template <typename T> struct formatter<remote_ref<T>> {
  /**
   * @brief Specifier forwarded to the loaded object's formatter.
   */
  microfmt::string_view spec_{""};

  /**
   * @brief Captures the specifier for the element formatter.
   * @param ctx Format parse context exposing the specifier text.
   */
  constexpr void parse(format_parse_context &ctx) noexcept { spec_ = ctx.spec(); }

  /**
   * @brief Loads and renders the remote object.
   * @param view The remote object reference to format.
   * @param out Destination sink.
   */
  void format(const remote_ref<T> &view, const sink &out) const noexcept {
    if (view.is_null()) {
      out.write("(null)");
      return;
    }

    auto staged = view.load();
    if (!staged) {
      microfmt::format_to(out, "<fault@{:#x}>", view.address());
      return;
    }

    formatter<T> elem_fmt;
    format_parse_context pctx(spec_);
    elem_fmt.parse(pctx);
    elem_fmt.format(staged->get(), out);
  }
};

} // namespace microfmt
