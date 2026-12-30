// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

#include "detail/compat.hpp"
#include "reloco.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <new>
#include <reloco/cell.hpp>
#include <reloco/optional.hpp>
#include <type_traits>
#include <utility>

namespace microfmt {

/**
 * @brief Zero-allocation bump allocator for scratch buffers, as Rust's bumpalo.
 *
 * Allocating takes the allocator by `const` reference (its position is a cell), so many allocations are alive at
 * once, each borrowing the allocator and its buffer. Only `reset` takes it exclusively: it ends every allocation.
 * Objects are trivially destructible, so nothing tracks destructors in low-stack, bare-metal code.
 */
class MICROFMT_API_CLASS scratch_allocator {
public:
  /**
   * @brief Constructs a scratch allocator over a provided byte span.
   * @param buffer Caller-owned backing memory storage.
   */
  explicit constexpr scratch_allocator(
      span<std::byte> buffer RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : m_buf(buffer) {}

  /**
   * @brief Constructs a scratch allocator over a provided character span.
   * @param buffer Caller-owned backing memory storage.
   */
  explicit scratch_allocator(span<char> buffer RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : m_buf(buffer.as_writable_bytes()) {}

  scratch_allocator(const scratch_allocator &) = delete;
  scratch_allocator &operator=(const scratch_allocator &) = delete;

  /**
   * @brief Allocates @p count value-initialized objects of type T.
   * @return The objects, or an empty span if @p count is 0 or they do not fit.
   */
  template <typename T> [[nodiscard]] span<T> allocate(size_t count = 1) const noexcept RELOCO_LIFETIMEBOUND {
    static_assert(std::is_trivially_destructible_v<T>, "scratch_allocator only permits trivially destructible types");
    static_assert(std::is_nothrow_default_constructible_v<T>, "scratch_allocator value-initializes what it allocates");
    const reloco::optional<size_t> at = reserve(sizeof(T), alignof(T), count);
    if (!at) {
      return {};
    }
    const span<std::byte> raw = m_buf.subspan(*at).first_chunks(count, sizeof(T));
    RELOCO_ASSERT(raw.data() != nullptr, "scratch_allocator: reserve() found room in no buffer");
    RELOCO_UNSAFE("raw is count * sizeof(T) bytes of m_buf aligned for T, which reserve hands out once: no other "
                  "allocation overlaps it until reset(), which takes the allocator exclusively") {
      T *first = ::new (static_cast<void *>(raw.data())) T();
      for (size_t i = 1; i < count; ++i) {
        ::new (static_cast<void *>(first + i)) T();
      }
      return span<T>(first, count);
    }
  }

  /**
   * @brief Places a trivially destructible object of type T into the scratch buffer.
   * @param args Arguments forwarded to T's constructor.
   * @return The new object, or `error::allocation_failed` if it does not fit.
   */
  template <typename T, typename... Args>
  [[nodiscard]] reloco::result<T &> create(Args &&...args) const noexcept RELOCO_LIFETIMEBOUND {
    static_assert(std::is_trivially_destructible_v<T>, "scratch_allocator only permits trivially destructible types");
    static_assert(std::is_nothrow_constructible_v<T, Args...>, "scratch_allocator constructs objects noexcept");
    const reloco::optional<size_t> at = reserve(sizeof(T), alignof(T), 1);
    if (!at) {
      return reloco::unexpected(reloco::error::allocation_failed);
    }
    const span<std::byte> raw = m_buf.subspan(*at, sizeof(T));
    RELOCO_UNSAFE("raw is sizeof(T) bytes of m_buf aligned for T, which reserve hands out once: no other allocation "
                  "overlaps it until reset(), which takes the allocator exclusively") {
      return *::new (static_cast<void *>(raw.data())) T(std::forward<Args>(args)...);
    }
  }

  /**
   * @brief Allocates all the space that is left, as raw bytes: for a nested renderer that takes a byte span.
   */
  [[nodiscard]] span<std::byte> allocate_rest() const noexcept RELOCO_LIFETIMEBOUND {
    const size_t pos = m_pos.get();
    if (pos >= m_buf.size()) {
      return {};
    }
    m_pos.set(m_buf.size());
    return m_buf.subspan(pos);
  }

  /**
   * @brief Allocates all the space that is left and returns an allocator over it, for a nested renderer.
   */
  [[nodiscard]] scratch_allocator split_rest() const noexcept RELOCO_LIFETIMEBOUND {
    return scratch_allocator{allocate_rest()};
  }

  /**
   * @brief Resets the allocator back to the beginning of the buffer, ending every allocation.
   */
  constexpr void reset() noexcept { m_pos.set(0); }

  [[nodiscard]] constexpr size_t size() const noexcept { return m_pos.get(); }
  [[nodiscard]] constexpr size_t capacity() const noexcept { return m_buf.size(); }
  [[nodiscard]] constexpr size_t available() const noexcept {
    const size_t pos = m_pos.get();
    return (pos < m_buf.size()) ? (m_buf.size() - pos) : 0;
  }

private:
  // The offset of @p count objects of @p size bytes aligned to @p align, now reserved; nothing if they do not fit.
  reloco::optional<size_t> reserve(size_t size, size_t align, size_t count) const noexcept {
    const size_t pos = m_pos.get();
    if (count == 0 || count > available() / size) {
      return reloco::nullopt;
    }
    const uintptr_t addr = reinterpret_cast<uintptr_t>(m_buf.data()) + pos;
    const size_t offset = static_cast<size_t>((align - (addr % align)) % align);
    const size_t bytes = count * size;
    if (offset > available() || bytes > available() - offset) {
      return reloco::nullopt;
    }
    m_pos.set(pos + offset + bytes);
    return pos + offset;
  }

  span<std::byte> m_buf;
  reloco::cell<size_t> m_pos{0};
};

} // namespace microfmt
