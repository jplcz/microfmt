// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file microfmt.hpp @brief Core formatting primitives, sinks, and
 * customization point. */

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>

#include "detail/assert.hpp"
#include "detail/compat.hpp"
#include "reloco.hpp"

#include <reloco/fmt.hpp>

// The debug flag sets the layout of detail::const_char_like (exported) and the string formatters: every
// MICROFMT_SHARED module must agree (detail/abi_check.hpp).
#include "detail/abi_check.hpp"
#if defined(MICROFMT_DISABLE_DEBUG_FLAG)
MICROFMT_DETAIL_ABI_CHECK(debug_flag_0);
#else
MICROFMT_DETAIL_ABI_CHECK(debug_flag_1);
#endif

namespace microfmt {

// ============================================================================
// Type-Erased Callback Sink
// ============================================================================

/**
 * @brief Type-erased, zero-allocation output sink.
 *
 * Encapsulates a user-provided context pointer and a stateless write callback
 * function to stream formatted characters without dynamic allocations, virtual
 * dispatch, or RTTI overhead.
 *
 * An alias for @ref reloco::sink rather than a distinct type: the two were
 * already identical in layout and interface (same `ctx`/`write_fn` shape over
 * the same `reloco::string_view`), and aliasing lets `Display<T>`/`Debug<T>`
 * (see fmt.hpp) be driven directly from a `microfmt::sink` with no
 * adapting/copying. reloco is a header-only dependency embedded directly
 * into microfmt's own translation units (never built/consumed as its own
 * separate shared object here), so `reloco::sink`'s `RELOCO_EXPORT`
 * visibility decoration behaves the same as `MICROFMT_API_CLASS` did.
 */
using sink = reloco::sink;

// ============================================================================
// Concrete Sinks
// ============================================================================

/**
 * @brief Output sink that writes formatted characters into a fixed-size
 * contiguous memory buffer.
 *
 * Wraps an externally provided buffer (via @ref microfmt::span or @c std::span)
 * and exposes a non-owning, zero-allocation @ref sink interface. Writes that
 * exceed the remaining capacity are truncated safely.
 */
class MICROFMT_API_CLASS RELOCO_POINTER span_sink {
public:
  /**
   * @brief Constructs a span sink over a @ref microfmt::span of character
   * storage.
   *
   * @param buf The target character buffer view.
   */
  explicit constexpr span_sink(span<char> buf RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : m_buf(buf), m_pos(0) {}

#if RELOCO_HAS_STD_SPAN
  // std-interop-begin: opt-in constructor from std::span for interop with
  // APIs that already speak <span>; reloco::span needs no such adapter.
  /**
   * @brief Constructs a span sink over a @c std::span of character storage.
   *
   * @tparam Extent The static extent of the standard span.
   * @param buf The target standard span view.
   */
  template <std::size_t Extent>
  explicit constexpr span_sink(
      std::span<char, Extent> buf RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : m_buf(buf.data(), buf.size()), m_pos(0) {}
  // std-interop-end
#endif

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   *
   * @return A lightweight @ref sink struct configured with a callback to append
   * to this buffer.
   */
  [[nodiscard]] sink as_sink() noexcept RELOCO_LIFETIMEBOUND {
    return sink{this, [](void *ctx, microfmt::string_view sv) noexcept {
                  auto *self = static_cast<span_sink *>(ctx);
                  const size_t avail = (self->m_pos < self->m_buf.size()) ? (self->m_buf.size() - self->m_pos) : 0;
                  const size_t n = std::min(sv.size(), avail);
                  if (n > 0) {
                    RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;
                    std::copy_n(sv.data(), n, self->m_buf.data() + self->m_pos);
                    RELOCO_END_UNSAFE_BUFFER_USAGE;
                    self->m_pos += n;
                  }
                }};
  }

  /**
   * @brief Returns a string view over the characters written so far.
   *
   * @return Non-owning view of the formatted output.
   */
  [[nodiscard]] constexpr microfmt::string_view view() const noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view(m_buf.data(), m_pos);
  }

  /**
   * @brief Returns the total number of characters written so far.
   *
   * @return Current write offset in bytes.
   */
  [[nodiscard]] constexpr size_t size() const noexcept { return m_pos; }

  /**
   * @brief Returns the remaining unwritten capacity in the buffer.
   *
   * @return Available space in bytes.
   */
  [[nodiscard]] constexpr size_t available() const noexcept {
    return (m_pos < m_buf.size()) ? (m_buf.size() - m_pos) : 0;
  }

  /**
   * @brief Resets the write offset back to the beginning of the buffer.
   */
  RELOCO_REINITIALIZES constexpr void reset() noexcept { m_pos = 0; }

private:
  span<char> m_buf;
  size_t m_pos{0};
};

namespace detail {

struct MICROFMT_API_CLASS RELOCO_POINTER buffer_sink_base {
  char *m_data{};
  std::size_t m_capacity{};
  std::size_t m_pos{};

  constexpr buffer_sink_base(char *ptr RELOCO_LIFETIMEBOUND, std::size_t cap, size_t pos) noexcept
      : m_data(ptr), m_capacity(cap), m_pos(pos) {}

  // Derived classes **MUST** provide proper overrides
  buffer_sink_base(const buffer_sink_base &) = delete;
  buffer_sink_base &operator=(const buffer_sink_base &) = delete;
  buffer_sink_base(buffer_sink_base &&) = delete;
  buffer_sink_base &operator=(buffer_sink_base &&) = delete;

  RELOCO_CONSTEXPR20 static void write_thunk(void *ctx, microfmt::string_view sv) noexcept {
    auto *self = static_cast<buffer_sink_base *>(ctx);
    const std::size_t avail = (self->m_pos < self->m_capacity) ? (self->m_capacity - self->m_pos) : 0;
    const std::size_t n = std::min(sv.size(), avail);
    if (n > 0) {
      RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;
      std::copy_n(sv.data(), n, self->m_data + self->m_pos);
      RELOCO_END_UNSAFE_BUFFER_USAGE;
      self->m_pos += n;
    }
  }

  RELOCO_REINITIALIZES void reset() noexcept { m_pos = 0; }
};

} // namespace detail

/**
 * @brief Output sink that stores formatted characters in an internal fixed-size
 * stack/inline buffer.
 *
 * Provides a self-contained, zero-allocation storage buffer of @p N bytes and
 * exposes a type-erased @ref sink interface. Writes exceeding the buffer
 * capacity are safely truncated.
 *
 * @tparam N The capacity of the internal storage buffer in bytes.
 */
template <std::size_t N> class buffer_sink : detail::buffer_sink_base {
public:
  /**
   * @brief Constructs an empty buffer sink.
   */
  constexpr buffer_sink() noexcept : detail::buffer_sink_base{m_storage, N, 0} {}
  ~buffer_sink() = default;

  RELOCO_BEGIN_UNSAFE_BUFFER_USAGE
  constexpr buffer_sink(const buffer_sink &other) noexcept : detail::buffer_sink_base{m_storage, N, other.m_pos} {
    // Physically copy the written bytes
    for (std::size_t i = 0; i < other.m_pos; ++i) {
      m_storage[i] = other.m_storage[i];
    }
  }

  constexpr buffer_sink(buffer_sink &&other) noexcept : detail::buffer_sink_base{m_storage, N, other.m_pos} {
    for (std::size_t i = 0; i < other.m_pos; ++i) {
      m_storage[i] = other.m_storage[i];
    }
    other.reset(); // Leave moved-from object safely empty
  }

  constexpr buffer_sink &operator=(const buffer_sink &other) noexcept {
    if (this != &other) {
      this->m_pos = other.m_pos;
      for (std::size_t i = 0; i < other.m_pos; ++i) {
        m_storage[i] = other.m_storage[i];
      }
    }
    return *this;
  }

  constexpr buffer_sink &operator=(buffer_sink &&other) noexcept {
    if (this != &other) {
      this->m_pos = other.m_pos;
      for (std::size_t i = 0; i < other.m_pos; ++i) {
        m_storage[i] = other.m_storage[i];
      }
      other.reset();
    }
    return *this;
  }
  RELOCO_END_UNSAFE_BUFFER_USAGE

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   *
   * @return A lightweight @ref sink struct configured with a callback to append
   * to this buffer.
   */
  [[nodiscard]] RELOCO_CONSTEXPR20 sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return sink{this, &detail::buffer_sink_base::write_thunk};
  }

  /**
   * @brief Returns a string view over the characters written so far.
   *
   * @return Non-owning view of the formatted output.
   */
  [[nodiscard]] constexpr microfmt::string_view view() const & noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view(m_data, m_pos);
  }

  [[nodiscard]] constexpr microfmt::string_view view() const && = delete;

  /**
   * @brief Returns the total number of characters written so far.
   *
   * @return Current write offset in bytes.
   */
  [[nodiscard]] constexpr std::size_t size() const noexcept { return m_pos; }

  /**
   * @brief Returns the maximum capacity of the buffer.
   *
   * @return Total capacity in bytes (@p N).
   */
  [[nodiscard]] constexpr std::size_t capacity() const noexcept { return N; }

  /**
   * @brief Returns the remaining unwritten capacity in the buffer.
   *
   * @return Available space in bytes.
   */
  [[nodiscard]] constexpr std::size_t available() const noexcept { return (m_pos < N) ? (N - m_pos) : 0; }

  /**
   * @brief Returns a @ref microfmt::span view over the written portion of the
   * buffer.
   *
   * @return Span containing the written characters.
   */
  [[nodiscard]] constexpr span<const char> as_span() const & noexcept RELOCO_LIFETIMEBOUND {
    RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;

    return span<const char>(m_data, m_pos);

    RELOCO_END_UNSAFE_BUFFER_USAGE;
  }

  [[nodiscard]] constexpr span<const char> as_span() const && = delete;

#if RELOCO_HAS_STD_SPAN
  // std-interop-begin: opt-in conversion to std::span for interop with
  // APIs that already speak <span>; reloco::span needs no such adapter.
  /**
   * @brief Returns a standard `std::span` view over the written portion of the
   * buffer.
   *
   * @return Standard span containing the written characters.
   */
  [[nodiscard]] constexpr std::span<const char> as_std_span() const & noexcept RELOCO_LIFETIMEBOUND {
    RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;

    return std::span<const char>(m_data, m_pos);

    RELOCO_END_UNSAFE_BUFFER_USAGE;
  }

  [[nodiscard]] constexpr std::span<const char> as_std_span() const && = delete;
  // std-interop-end
#endif

  /**
   * @brief Resets the write offset back to the beginning of the buffer.
   */
  RELOCO_REINITIALIZES constexpr void reset() noexcept { m_pos = 0; }

private:
  // NOLINTNEXTLINE(reloco-no-c-array): raw backing storage handed to the type-erased sink base as a pointer
  char m_storage[N]{};
};

/**
 * @brief Output sink adapter for arbitrary output iterators or raw pointers.
 *
 * Adapts an iterator (e.g., `char*`, `std::back_insert_iterator`) to the
 * type-erased
 * @ref sink interface, forwarding writes using standard algorithm functions.
 *
 * @tparam OutputIt The type of the output iterator.
 */
template <typename OutputIt> class iterator_sink {
public:
  /**
   * @brief Constructs an iterator sink wrapping the target output iterator.
   *
   * @param it Target output iterator.
   */
  explicit constexpr iterator_sink(OutputIt it) noexcept : m_it(it) {}

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   *
   * @return A lightweight @ref sink struct configured with a callback to
   * forward writes.
   */
  // low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked
  // here.
  RELOCO_BEGIN_UNSAFE_CODE
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return sink{this, [](void *ctx, microfmt::string_view sv) noexcept {
                  auto *self = static_cast<iterator_sink<OutputIt> *>(ctx);
// Guard against std::terminate in the noexcept callback
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                  try {
                    self->m_it = std::copy(sv.begin(), sv.end(), self->m_it);
                  } catch (...) { // std-interop-ok: swallow any exception thrown by the user-supplied OutputIt to
                                  // preserve the noexcept guarantee
                    // Swallow the exception to maintain noexcept guarantees.
                    // The output will simply be truncated from the point of failure.
                  }
#else
                  // In -fno-exceptions environments, standard containers will 
                  // typically invoke abort() directly on allocation failure.
                  self->m_it = std::copy(sv.begin(), sv.end(), self->m_it);
#endif
                }};
  }
  RELOCO_END_UNSAFE_CODE

  /**
   * @brief Returns the current state of the output iterator.
   *
   * @return Current output iterator position.
   */
  [[nodiscard]] constexpr OutputIt current() const noexcept { return m_it; }

private:
  OutputIt m_it;
};

/**
 * @brief Output sink that counts total formatted bytes without storing
 * characters.
 *
 * Useful for computing required buffer sizes before performing an allocation or
 * determining truncation lengths without runtime side-effects.
 */
class MICROFMT_API_CLASS counting_sink {
public:
  /**
   * @brief Constructs a counting sink with a zero byte count.
   */
  constexpr counting_sink() noexcept = default;

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   *
   * @return A lightweight @ref sink struct configured to increment the internal
   * counter.
   */
  // low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked
  // here.
  RELOCO_BEGIN_UNSAFE_CODE
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return sink{this, [](void *ctx, microfmt::string_view sv) noexcept {
                  auto *self = static_cast<counting_sink *>(ctx);
                  self->m_count += sv.size();
                }};
  }
  RELOCO_END_UNSAFE_CODE

  /**
   * @brief Returns the total number of bytes written to the sink.
   *
   * @return Total character count.
   */
  [[nodiscard]] constexpr std::size_t count() const noexcept { return m_count; }

  /**
   * @brief Resets the internal counter to zero.
   */
  RELOCO_REINITIALIZES constexpr void reset() noexcept { m_count = 0; }

private:
  std::size_t m_count{0};
};

/**
 * @brief Null/Discard sink that discards all formatted output.
 *
 * Functions as a zero-cost `/dev/null` sink for benchmarking or conditional
 * output.
 */
class MICROFMT_API_CLASS null_sink {
public:
  /**
   * @brief Returns a shared, stateless type-erased @ref sink instance that
   * drops writes.
   *
   * @return A @ref sink struct with a no-op write callback.
   */
  [[nodiscard]] static constexpr sink as_sink() noexcept {
    return sink{nullptr, [](void *, microfmt::string_view) noexcept {}};
  } // namespace microfmt
};

namespace detail {

struct MICROFMT_API_CLASS RELOCO_POINTER c_string_sink_base {
  char *m_data{};
  std::size_t m_max_payload{}; // N - 1
  std::size_t m_pos{};

  constexpr c_string_sink_base(char *ptr RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS, size_t max,
                               size_t pos) noexcept
      : m_data(ptr), m_max_payload(max), m_pos(pos) {}

  // Derived classes **MUST** provide proper overrides
  c_string_sink_base(const c_string_sink_base &) = delete;
  c_string_sink_base &operator=(const c_string_sink_base &) = delete;
  c_string_sink_base(c_string_sink_base &&) = delete;
  c_string_sink_base &operator=(c_string_sink_base &&) = delete;

  RELOCO_CONSTEXPR20 static void write_thunk(void *ctx, microfmt::string_view sv) noexcept {
    auto *self = static_cast<c_string_sink_base *>(ctx);
    const std::size_t avail = (self->m_pos < self->m_max_payload) ? (self->m_max_payload - self->m_pos) : 0;
    const std::size_t n = std::min(sv.size(), avail);

    if (n > 0) {
      RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;
      std::copy_n(sv.data(), n, self->m_data + self->m_pos);
      self->m_pos += n;
      self->m_data[self->m_pos] = '\0';
      RELOCO_END_UNSAFE_BUFFER_USAGE;
    }
  }
};

} // namespace detail

/**
 * @brief Output sink that guarantees a null-terminated string within a
 * fixed-size buffer.
 *
 * Reserves 1 byte for the trailing `\0`. Output is clamped to `N - 1` bytes and
 * guaranteed to be null-terminated after every write.
 *
 * @tparam N Total buffer size including the null terminator (must be >= 1).
 */
template <std::size_t N> class c_string_sink : detail::c_string_sink_base {
  static_assert(N > 0, "c_string_sink buffer size must be at least 1 byte");

public:
  /**
   * @brief Constructs an empty, null-terminated string sink.
   */
  constexpr c_string_sink() noexcept : detail::c_string_sink_base{m_storage, N - 1, 0} { m_storage[0] = '\0'; }
  ~c_string_sink() = default;

  RELOCO_BEGIN_UNSAFE_BUFFER_USAGE
  constexpr c_string_sink(const c_string_sink &other) noexcept : detail::c_string_sink_base{m_storage, N, other.m_pos} {
    // Physically copy the written bytes
    for (std::size_t i = 0; i < other.m_pos; ++i) {
      m_storage[i] = other.m_storage[i];
    }
    m_storage[other.m_pos] = '\0';
  }

  constexpr c_string_sink(c_string_sink &&other) noexcept : detail::c_string_sink_base{m_storage, N, other.m_pos} {
    for (std::size_t i = 0; i < other.m_pos; ++i) {
      m_storage[i] = other.m_storage[i];
    }
    m_storage[other.m_pos] = '\0';
    other.reset(); // Leave moved-from object safely empty
  }

  constexpr c_string_sink &operator=(const c_string_sink &other) noexcept {
    if (this != &other) {
      this->m_pos = other.m_pos;
      for (std::size_t i = 0; i < other.m_pos; ++i) {
        m_storage[i] = other.m_storage[i];
      }
      m_storage[other.m_pos] = '\0';
    }
    return *this;
  }

  constexpr c_string_sink &operator=(c_string_sink &&other) noexcept {
    if (this != &other) {
      this->m_pos = other.m_pos;
      for (std::size_t i = 0; i < other.m_pos; ++i) {
        m_storage[i] = other.m_storage[i];
      }
      m_storage[other.m_pos] = '\0';
      other.reset();
    }
    return *this;
  }
  RELOCO_END_UNSAFE_BUFFER_USAGE

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   *
   * @return A lightweight @ref sink struct configured to append and
   * null-terminate.
   */
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return sink{this, &detail::c_string_sink_base::write_thunk};
  }

  /**
   * @brief Returns a null-terminated C string pointer.
   *
   * @return Pointer to the underlying null-terminated buffer.
   */
  // low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked
  // here.
  RELOCO_BEGIN_UNSAFE_CODE
  [[nodiscard]] constexpr const char *c_str() const & noexcept RELOCO_LIFETIMEBOUND { return m_data; }
  RELOCO_END_UNSAFE_CODE

  [[nodiscard]] constexpr const char *c_str() const && = delete;

  /**
   * @brief Returns a string view over the characters written (excluding null
   * terminator).
   *
   * @return Non-owning view of formatted text.
   */
  [[nodiscard]] constexpr microfmt::string_view view() const & noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view(m_data, m_pos);
  }

  [[nodiscard]] constexpr microfmt::string_view view() const && = delete;

  /**
   * @brief Returns the length of the string in bytes (excluding null
   * terminator).
   *
   * @return String length in bytes.
   */
  [[nodiscard]] constexpr std::size_t size() const noexcept { return m_pos; }

  /**
   * @brief Returns the maximum characters the sink can store (excluding null
   * terminator).
   *
   * @return Maximum payload capacity (@p N - 1).
   */
  [[nodiscard]] static constexpr std::size_t max_size() noexcept { return N - 1; }

  /**
   * @brief Resets the sink to an empty, null-terminated state.
   */
  RELOCO_REINITIALIZES constexpr void reset() noexcept {
    m_pos = 0;
    m_data[0] = '\0';
  }

private:
  // NOLINTNEXTLINE(reloco-no-c-array): raw backing storage handed to the type-erased sink base as a pointer
  char m_storage[N]{};
};

/**
 * @brief Output sink that adapts any callable object (lambda, functor) to a
 * @ref sink.
 *
 * @tparam Callable A callable accepting `(microfmt::string_view)` or `(const char*,
 * std::size_t)`.
 */
template <typename Callable> class RELOCO_POINTER callback_sink {
public:
  /**
   * @brief Constructs a callback sink wrapping a reference to a callable.
   *
   * @param fn Reference to the target callable.
   */
  explicit constexpr callback_sink(Callable &fn RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : m_fn(&fn) {}

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to the wrapped
   * callable.
   *
   * @return A lightweight @ref sink struct forwarding writes to the callable.
   */
  [[nodiscard]] sink as_sink() noexcept RELOCO_LIFETIMEBOUND {
    return sink{m_fn.get(), [](void *ctx, microfmt::string_view sv) noexcept {
                  auto *fn = static_cast<Callable *>(ctx);
                  (*fn)(sv);
                }};
  }

private:
  value_ptr<Callable> m_fn;
};

/**
 * @brief Helper factory function to construct a @ref callback_sink with
 * template deduction.
 *
 * @tparam Callable Deduced callable type.
 * @param fn Callable object (e.g., lambda, functor).
 * @return Configured @ref callback_sink instance.
 */
template <typename Callable>
[[nodiscard]] constexpr callback_sink<Callable> make_callback_sink(Callable &fn RELOCO_LIFETIMEBOUND) noexcept {
  return callback_sink<Callable>(fn);
}

// ============================================================================
// Formatting Helper Algorithms (Minimal Stack)
// ============================================================================

namespace detail {

// 2-digit lookup table for values 00-99
inline constexpr auto digits_lut = []() {
  array<char, 200> arr{};
  RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;
  for (int i = 0; i < 100; ++i) {
    arr.unsafe_at(2 * static_cast<size_t>(i)) = static_cast<char>('0' + (i / 10));
    arr.unsafe_at(2 * static_cast<size_t>(i) + 1) = static_cast<char>('0' + (i % 10));
  }
  RELOCO_END_UNSAFE_BUFFER_USAGE;
  return arr;
}();

inline constexpr reloco::array<char, 16> hex_digits_lower = {'0', '1', '2', '3', '4', '5', '6', '7',
                                                             '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};

inline constexpr reloco::array<char, 16> hex_digits_upper = {'0', '1', '2', '3', '4', '5', '6', '7',
                                                             '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};

/**
 * @brief Supported numeral bases for low-level integer formatting.
 *
 * Passed as a compile-time template argument (rather than a runtime value)
 * so format_integer_core / format_unsigned can select the optimal
 * algorithm for each base via `if constexpr`, with dead branches for the
 * other bases eliminated entirely instead of guarded by runtime branches.
 */
enum class radix : uint32_t { binary = 2, decimal = 10, hex = 16 };

// low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked here.
RELOCO_BEGIN_UNSAFE_CODE
template <detail::radix Radix>
RELOCO_ALWAYS_INLINE inline void format_integer_core(const sink &out, uint64_t val, bool is_negative, bool uppercase,
                                                     int min_width) noexcept {
  static_assert(Radix == radix::decimal || Radix == radix::hex,
                "format_integer_core only supports decimal/hex; use format_binary for radix::binary");
  // Buffer sized exactly for the selected radix instead of the widest
  // possible base (binary, handled separately by format_binary): 20 digits
  // is the maximum for a decimal uint64_t (18446744073709551615), plus one
  // slot for a '-' sign; 16 nibbles cover the maximum hex uint64_t, and hex
  // output is never negative (format_signed only emits decimal), so no sign
  // slot is needed there.
  constexpr size_t buf_size = (Radix == radix::hex) ? 16 : 21;
  microfmt::array<char, buf_size> buf; // Reclaimed immediately upon leaf exit
  size_t idx = buf.size();

  if (val == 0) {
    buf[--idx] = '0';
  } else if constexpr (Radix == radix::hex) {
    const auto &hex_digits = uppercase ? hex_digits_upper : hex_digits_lower;
    while (val > 0) {
      buf[--idx] = hex_digits[val & 0xF];
      val >>= 4;
    }
  } else {
    while (val >= 100) {
      const auto rem = static_cast<uint32_t>(val % 100);
      val /= 100;
      idx -= 2;
      buf[idx] = digits_lut[rem * 2];
      buf[idx + 1] = digits_lut[rem * 2 + 1];
    }
    if (val < 10) {
      buf[--idx] = static_cast<char>('0' + val);
    } else {
      const auto rem = static_cast<uint32_t>(val * 2);
      idx -= 2;
      buf[idx] = digits_lut[rem];
      buf[idx + 1] = digits_lut[rem + 1];
    }
  }

  // Prepend negative sign directly in the buffer if space allows without width
  // padding
  if constexpr (Radix == radix::decimal) {
    if (is_negative && min_width <= 0) {
      buf[--idx] = '-';
    }
  }

  const size_t digits_len = buf.size() - idx;

  if (min_width > 0) {
    const size_t total_needed = digits_len + (is_negative ? size_t{1} : size_t{0});
    if (is_negative) {
      out.put('-');
    }
    if (static_cast<size_t>(min_width) > total_needed) {
      for (size_t i = 0; i < static_cast<size_t>(min_width) - total_needed; ++i) {
        out.put('0');
      }
    }
  }

  out.write(microfmt::string_view(&buf[idx], digits_len));
}
RELOCO_END_UNSAFE_CODE

// Dedicated fast path for base-2 formatting. Unlike format_integer_core, this
// avoids runtime division/modulo (radix is a compile-time power of two here,
// so a shift + mask suffices) and needs no intermediate buffer at all: binary
// digits are the only base representable in constant time in MSB-first
// (left-to-right) order, so each bit is written straight to the sink as it is
// computed, without staging assembled/reversed digits in a local array first.
RELOCO_ALWAYS_INLINE
inline void format_binary(const sink &out, uint64_t val, int min_width = 0) noexcept {
  // Number of significant bits (at least 1, so that val == 0 still emits "0").
  int bits = 1;
  for (uint64_t v = val; (v >>= 1) != 0;) {
    ++bits;
  }

  for (int i = bits; i < min_width; ++i) {
    out.put('0');
  }
  for (int i = bits - 1; i >= 0; --i) {
    out.put(static_cast<char>('0' + ((val >> i) & 1U)));
  }
}

// Dispatches to the compile-time-selected algorithm for Radix: format_binary
// for radix::binary (shift/mask, no division), or format_integer_core
// otherwise (decimal fast-path / hex nibble extraction).
template <detail::radix Radix>
RELOCO_ALWAYS_INLINE inline void format_unsigned(const sink &out, uint64_t val, [[maybe_unused]] bool uppercase,
                                                 int min_width = 0) noexcept {
  if constexpr (Radix == radix::binary) {
    format_binary(out, val, min_width);
  } else {
    format_integer_core<Radix>(out, val, false, uppercase, min_width);
  }
}

// low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked here.
RELOCO_BEGIN_UNSAFE_CODE
RELOCO_ALWAYS_INLINE
inline void format_signed(const sink &out, int64_t val, int min_width = 0) noexcept {
  if (val < 0) {
    // Safe conversion for INT64_MIN (-9223372036854775808)
    const uint64_t mag = static_cast<uint64_t>(-(val + 1)) + 1ULL;
    format_integer_core<radix::decimal>(out, mag, true, false, min_width);
  } else {
    format_integer_core<radix::decimal>(out, static_cast<uint64_t>(val), false, false, min_width);
  }
}
RELOCO_END_UNSAFE_CODE

// ============================================================================
// Shared Debug-Escaping Helper (Rust `{:?}` Debug Flag / `escaped_view`)
// ============================================================================
//
// Writes one character the way Rust's `Debug` impl for `str`/`char` escapes
// it: recognized control characters as their backslash form, `quote_char`
// itself escaped only when `escape_quote` is set (so a caller quoting with
// `'"'` does not also escape an embedded `'\''`, and vice versa), any other
// non-printable byte as `\xHH`, everything else written verbatim. Shared by
// `formatter<microfmt::string_view>`/`formatter<char>`'s own `{:?}` support
// below and `formatters/escaped.hpp`'s fuller, explicitly-invoked
// `escaped()` adapter, so both stay byte-for-byte consistent.
RELOCO_ALWAYS_INLINE inline void write_escaped_char(const sink &out, char ch, char quote_char,
                                                    bool escape_quote) noexcept {
  const uint8_t b = static_cast<uint8_t>(ch);
  switch (b) {
  case '\0':
    out.write("\\0");
    return;
  case '\a':
    out.write("\\a");
    return;
  case '\b':
    out.write("\\b");
    return;
  case '\t':
    out.write("\\t");
    return;
  case '\n':
    out.write("\\n");
    return;
  case '\v':
    out.write("\\v");
    return;
  case '\f':
    out.write("\\f");
    return;
  case '\r':
    out.write("\\r");
    return;
  case '\\':
    out.write("\\\\");
    return;
  default:
    break;
  }

  if (ch == quote_char) {
    if (escape_quote) {
      out.put('\\');
    }
    out.put(quote_char);
    return;
  }

  if (b >= 32 && b <= 126) {
    out.put(static_cast<char>(b));
    return;
  }

  out.write("\\x");
  format_unsigned<radix::hex>(out, b, false, 2);
}

// Writes @p data as a `quote_char`-delimited, escaped literal (`write_escaped_char`
// per byte, always escaping an embedded `quote_char`) -- the `{:?}` Debug
// representation of `microfmt::string_view`/`const char *`.
RELOCO_ALWAYS_INLINE inline void write_debug_quoted(const sink &out, microfmt::string_view data,
                                                    char quote_char) noexcept {
  out.put(quote_char);
  for (char ch : data) {
    write_escaped_char(out, ch, quote_char, true);
  }
  out.put(quote_char);
}

} // namespace detail

// ============================================================================
// Format Parse Context & Formatter Customization Point
// ============================================================================

class MICROFMT_API_CLASS RELOCO_POINTER format_parse_context {
public:
  using iterator = microfmt::string_view::const_iterator;
  using const_iterator = microfmt::string_view::const_iterator;
  using value_type = char;
  using size_type = std::size_t;

  constexpr explicit format_parse_context(
      microfmt::string_view spec RELOCO_LIFETIMEBOUND RELOCO_LIFETIME_CAPTURE_BY_THIS) noexcept
      : m_spec(spec) {}

  // --- Core Accessors ---
  [[nodiscard]] constexpr microfmt::string_view spec() const noexcept RELOCO_LIFETIMEBOUND { return m_spec; }
  [[nodiscard]] constexpr bool empty() const noexcept { return m_spec.empty(); }
  [[nodiscard]] constexpr size_type size() const noexcept { return m_spec.size(); }

  // --- Iterator Interface (Required for std::format/fmtlib-style custom
  // formatters) ---
  [[nodiscard]] constexpr const_iterator begin() const noexcept RELOCO_LIFETIMEBOUND { return m_spec.begin(); }
  [[nodiscard]] constexpr const_iterator end() const noexcept RELOCO_LIFETIMEBOUND { return m_spec.end(); }
  [[nodiscard]] constexpr const_iterator cbegin() const noexcept RELOCO_LIFETIMEBOUND { return m_spec.cbegin(); }
  [[nodiscard]] constexpr const_iterator cend() const noexcept RELOCO_LIFETIMEBOUND { return m_spec.cend(); }

  // --- Element Access ---
  [[nodiscard]] constexpr char front() const noexcept { return m_spec.empty() ? '\0' : m_spec.front(); }
  [[nodiscard]] constexpr char back() const noexcept { return m_spec.empty() ? '\0' : m_spec.back(); }
  [[nodiscard]] RELOCO_CHECKED constexpr char operator[](size_type idx) const noexcept {
    return idx < m_spec.size() ? m_spec[idx] : '\0';
  }

  // --- Parsing & Cursor Advancing Utilities ---
  // low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked
  // here.
  RELOCO_BEGIN_UNSAFE_CODE
  constexpr void advance_to(const_iterator it) noexcept {
    if (it >= m_spec.begin() && it <= m_spec.end()) {
      m_spec.remove_prefix(static_cast<size_type>(it - m_spec.begin()));
    }
  }
  RELOCO_END_UNSAFE_CODE

  constexpr void remove_prefix(size_type n) noexcept { m_spec.remove_prefix(n < m_spec.size() ? n : m_spec.size()); }

  constexpr char consume() noexcept {
    if (m_spec.empty())
      return '\0';
    const char ch = m_spec.front();
    m_spec.remove_prefix(1);
    return ch;
  }

  [[nodiscard]] constexpr bool starts_with(char ch) const noexcept { return !m_spec.empty() && m_spec.front() == ch; }

  [[nodiscard]] constexpr bool starts_with(microfmt::string_view prefix) const noexcept {
#if RELOCO_CXX20
    return m_spec.starts_with(prefix);
#else
    return m_spec.size() >= prefix.size() && m_spec.substr(0, prefix.size()) == prefix;
#endif
  }

  [[nodiscard]] constexpr size_type find(char ch, size_type pos = 0) const noexcept { return m_spec.find(ch, pos); }

  [[nodiscard]] constexpr microfmt::string_view
  substr(size_type pos = 0, size_type count = microfmt::string_view::npos) const noexcept RELOCO_LIFETIMEBOUND {
    return m_spec.substr(pos, count);
  }

  /**
   * @brief Detects and consumes a leading `?` -- Rust's `{:?}` `Debug`
   * flag, as opposed to `{}`'s `Display` -- returning `true` (and
   * removing it from the remaining spec) if present, `false` otherwise.
   *
   * A shared convention, not a hardcoded type list: any `formatter<T>`
   * that has a meaningfully different "debug" representation (e.g.
   * `microfmt::string_view`/`char`, quoting and escaping their content)
   * calls this from `parse()` and remembers the result. Types whose
   * `Debug` and `Display` forms coincide (integers, floats, `bool`, ...,
   * matching Rust's own derived `Debug` for these) need not call it at
   * all -- an unconsumed `?` is simply never recognized by their own
   * flag/width parsing, which is indistinguishable from `Display`.
   *
   * Defining `MICROFMT_DISABLE_DEBUG_FLAG` removes every call site of this
   * function from `microfmt::formatter<char>`/`formatter<microfmt::string_view>`/
   * `formatter<std::string_view>`/`detail::const_char_like` at the
   * preprocessor level (see docs/porting.md), so a literal `{:?}` in a
   * format string simply behaves like `{}` for those types too, in
   * exchange for dropping the escaping/quoting code paths from the binary
   * on targets that never need textual `{:?}` support. `reloco::Debug<T>`/
   * `microfmt::as_debug()` are entirely unaffected either way: they never
   * go through `spec`/this function at all (see `as_debug()`'s own doc
   * comment below).
   */
  constexpr bool consume_debug_flag() noexcept {
    if (!starts_with('?'))
      return false;
    remove_prefix(1);
    return true;
  }

private:
  microfmt::string_view m_spec;
};

// MICROFMT_DETAIL_TEMPLATE_EXPORT: see detail/compat.hpp and microfmt_extern.hpp.
template <typename T, typename Enable = void> struct MICROFMT_DETAIL_TEMPLATE_EXPORT formatter;

/**
 * @brief An argument labelled with a name so a format string can say `{name}`.
 *
 * Why: positional fields (`{0}`, `{1}`) break when text is reordered or
 * translated; names survive that. Create one with @ref arg and pass it to
 * `format_to` like any other argument. It only borrows @p value, so it must
 * not outlive the full expression that created it.
 */
template <typename T> class RELOCO_POINTER named_arg {
public:
  constexpr named_arg(microfmt::string_view name, const T &value RELOCO_LIFETIMEBOUND) noexcept
      : name_(name), value_(value) {}

  [[nodiscard]] constexpr microfmt::string_view name() const noexcept { return name_; }

  [[nodiscard]] constexpr const T &value() const & noexcept RELOCO_LIFETIMEBOUND { return value_; }
  [[nodiscard]] constexpr const T &value() const && = delete;

private:
  microfmt::string_view name_{};
  const T &value_;
};

/** @brief Labels @p value with @p name for use as `{name}` in a format string. */
template <typename T>
[[nodiscard]] constexpr named_arg<T> arg(microfmt::string_view name, const T &value RELOCO_LIFETIMEBOUND) noexcept {
  return named_arg<T>(name, value);
}

namespace detail {

template <typename T> struct is_named_arg : std::false_type {};
template <typename T> struct is_named_arg<named_arg<T>> : std::true_type {};
template <typename T> inline constexpr bool is_named_arg_v = is_named_arg<T>::value;
template <typename... Args> inline constexpr bool any_named_arg_v = (is_named_arg_v<Args> || ...);

// The label of an argument; empty for positional ones.
template <typename T> constexpr microfmt::string_view arg_label(const T &) noexcept { return {}; }
template <typename T> constexpr microfmt::string_view arg_label(const named_arg<T> &a) noexcept { return a.name(); }

} // namespace detail

// A named argument formats exactly like the value it labels.
template <typename T> struct formatter<named_arg<T>> {
  formatter<T> inner{};

  constexpr void parse(format_parse_context &ctx) noexcept { inner.parse(ctx); }

  void format(const named_arg<T> &a, const sink &out) const noexcept { inner.format(a.value(), out); }
};

// ============================================================================
// Built-in Formatter Specializations
// ============================================================================

// Strings (const char*, string_view)
template <> struct formatter<microfmt::string_view> {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
  bool debug{false};

  constexpr void parse(format_parse_context &ctx) noexcept { debug = ctx.consume_debug_flag(); }
#else
  constexpr void parse(format_parse_context &) noexcept {}
#endif

  void format(microfmt::string_view val, const sink &out) const noexcept {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
    if (debug) {
      detail::write_debug_quoted(out, val, '"');
      return;
    }
#endif
    out.write(val);
  }
};

// NOLINTBEGIN(reloco-banned-std-type): std::string_view interop formatter for user code
template <> struct formatter<std::string_view> {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
  bool debug{false};

  constexpr void parse(format_parse_context &ctx) noexcept { debug = ctx.consume_debug_flag(); }
#else
  constexpr void parse(format_parse_context &) noexcept {}
#endif

  void format(std::string_view val, const sink &out) const noexcept {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
    if (debug) {
      detail::write_debug_quoted(out, microfmt::string_view(val), '"');
      return;
    }
#endif
    out.write(microfmt::string_view(val));
  }
};
// NOLINTEND(reloco-banned-std-type)

namespace detail {

// Not MICROFMT_API_CLASS: its out-of-line members are exported one by one, and Windows rejects a
// dllexport/dllimport member inside a dllexport/dllimport class (MSVC C2487).
struct const_char_like {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
  bool debug{false};

  constexpr void parse(format_parse_context &ctx) noexcept { debug = ctx.consume_debug_flag(); }
#else
  constexpr void parse(format_parse_context &) noexcept {}
#endif

  // Out-of-line (see microfmt.ipp): shared by formatter<const char *>, <char *> and <char[N]>, so
  // MICROFMT_SHARED consumers don't each carry an inlined copy in every thunk.
  MICROFMT_API void format(const char *val, const sink &out) const noexcept;
};

} // namespace detail

template <> struct formatter<const char *> : detail::const_char_like {};

// String literal / character array specialization
template <size_t N> struct formatter<char[N]> : detail::const_char_like {};

template <size_t N> struct formatter<const char[N]> : detail::const_char_like {};

template <> struct formatter<char *> : detail::const_char_like {};

namespace detail {

// =============================================================================
// Fast Backward Decimal Formatting
// =============================================================================

template <typename UInt>
RELOCO_ALWAYS_INLINE RELOCO_UNSAFE_BUFFER_USAGE RELOCO_CONSTEXPR20 inline char *
format_dec_backward(char *ptr, UInt value) noexcept {
  // Process 2 digits at a time using the lookup table
  while (value >= 100) {
    const auto rem = static_cast<unsigned>(value % 100);
    value /= 100;
    ptr -= 2;
    ptr[0] = digits_lut[(unsigned)(rem * 2)];
    ptr[1] = digits_lut[(unsigned)(rem * 2 + 1)];
  }

  // Handle remaining 1 or 2 digits
  if (value < 10) {
    *--ptr = static_cast<char>('0' + value);
  } else {
    ptr -= 2;
    ptr[0] = digits_lut[(unsigned)(value * 2)];
    ptr[1] = digits_lut[(unsigned)(value * 2 + 1)];
  }
  return ptr;
}

// =============================================================================
// Fast Backward Hexadecimal Formatting
// =============================================================================

template <typename UInt>
RELOCO_UNSAFE_BUFFER_USAGE RELOCO_ALWAYS_INLINE RELOCO_CONSTEXPR20 inline char *
format_hex_backward(char *ptr, UInt value, bool uppercase) noexcept {
  const auto &lut = uppercase ? hex_digits_upper : hex_digits_lower;
  if (value == 0) {
    *--ptr = '0';
    return ptr;
  }
  while (value > 0) {
    *--ptr = lut[value & 0xF];
    value >>= 4;
  }
  return ptr;
}

// Low-overhead emission routine with zero-padding and width handling
// low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked here.
RELOCO_BEGIN_UNSAFE_CODE
RELOCO_ALWAYS_INLINE
inline void emit_formatted_int(const sink &out, const char *digits, size_t digits_len, bool is_negative,
                               microfmt::string_view prefix, uint16_t width, bool zero_pad) noexcept {
  const size_t prefix_len = prefix.size();
  const size_t total_content_len = digits_len + prefix_len + (is_negative ? size_t{1} : size_t{0});
  const size_t pad_len = (width > total_content_len) ? (width - total_content_len) : 0;

  if (zero_pad) {
    // Zero-padded: [sign][prefix][zeros][digits]
    if (is_negative) {
      out.put('-');
    }
    if (!prefix.empty()) {
      out.write(prefix);
    }
    for (size_t i = 0; i < pad_len; ++i) {
      out.put('0');
    }
  } else {
    // Space-padded: [spaces][sign][prefix][digits]
    for (size_t i = 0; i < pad_len; ++i) {
      out.put(' ');
    }
    if (is_negative) {
      out.put('-');
    }
    if (!prefix.empty()) {
      out.write(prefix);
    }
  }

  out.write(microfmt::string_view(digits, digits_len));
}
RELOCO_END_UNSAFE_CODE

// Integers (Signed & Unsigned)
// Not MICROFMT_API_CLASS: its out-of-line members are exported one by one, and Windows rejects a
// dllexport/dllimport member inside a dllexport/dllimport class (MSVC C2487).
struct int_formatter_specs {
  uint16_t width{0};

  // Bitfield backing all boolean state in a single byte
  // C++17 clean bitfields without in-class initializers
  // NOLINTBEGIN(reloco-member-init): pre-C++20 bit-fields cannot have default member initializers; flags{} zeroes them
  struct flags_t {
    uint8_t alt_form : 1;
    uint8_t zero_pad : 1;
    uint8_t is_hex : 1;
    uint8_t uppercase : 1;
    uint8_t is_bin : 1;
  } flags{}; // Zero-initializes all bit-field members to 0
  // NOLINTEND(reloco-member-init)

  // Out-of-line (see microfmt.ipp). MICROFMT_API_CONSTEXPR (see
  // detail/compat.hpp) keeps this `constexpr` in the default header-only
  // build, exactly as before, but drops `constexpr` under MICROFMT_SHARED:
  // neither call site (format_type_thunk<T>, detail::emit_piece_by_index)
  // ever invokes it in a constant-expression context -- both build a
  // runtime format_parse_context and call this normally -- so dropping
  // `constexpr` there costs nothing while letting a `constexpr` (thus
  // implicitly `inline`) function force every MICROFMT_SHARED consumer to
  // still carry its own definition, defeating the build/consume split.
  MICROFMT_API_CONSTEXPR void parse(format_parse_context &ctx) noexcept;

#if defined(MICROFMT_SHARED)
  // Declared only here; MICROFMT_API (see detail/compat.hpp) makes this a
  // plain declaration in a MICROFMT_SHARED consumer -- no body, so there is
  // nothing left for the compiler to inline -- and an exported, out-of-line
  // definition (in microfmt.ipp, MICROFMT_SHARED_BUILD only) in the library
  // build. `extern template` on the generic template below was tried first
  // but does not work: it only suppresses *implicit out-of-line
  // instantiation*, not inlining, and since format() (below) is always
  // forced inline, the compiler still had the template's in-header body
  // available and simply inlined format_int_impl's full body into every
  // call site, duplicating the code without ever emitting a callable
  // "format_int_impl" symbol to extern in the first place. Ordinary
  // (non-template) overloads have no such loophole: overload resolution
  // picks these exact-match overloads over the generic template below for
  // int64_t/uint64_t (the only widths formatter<T>::format ever generates
  // for integers up to 64 bits), and since they are declaration-only here,
  // there is no body to inline.
  MICROFMT_API void format_int_impl(int64_t val, const sink &out) const noexcept;
  MICROFMT_API void format_int_impl(uint64_t val, const sink &out) const noexcept;
#endif

  // Generic fallback, used directly for the MICROFMT_SHARED case above (via
  // overload resolution) and also for any other T -- e.g. a >64-bit integer
  // via the wide-integer fallback branch below -- which keeps instantiating
  // normally from this in-header definition exactly as before.
  // low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked
  // here.
  RELOCO_BEGIN_UNSAFE_CODE
  template <typename T> void format_int_impl(T val, const sink &out) const noexcept {
    RELOCO_BEGIN_UNSAFE_BUFFER_USAGE;
    constexpr size_t DEC_BUF_SIZE = (sizeof(T) <= 4) ? 12 : (sizeof(T) <= 8) ? 24 : 48;
    constexpr size_t BUF_SIZE =
        DEC_BUF_SIZE > sizeof(T) * 8 ? DEC_BUF_SIZE : sizeof(T) * 8; // binary needs one slot per bit
    char buffer[BUF_SIZE];
    char *end = buffer + BUF_SIZE;
    char *start = end;

    using unsigned_t = std::make_unsigned_t<T>;
    unsigned_t uval;
    bool is_negative = false;

    if constexpr (std::is_signed_v<T>) {
      if (val < 0) {
        is_negative = true;
        uval = static_cast<unsigned_t>(0) - static_cast<unsigned_t>(val);
      } else {
        uval = static_cast<unsigned_t>(val);
      }
    } else {
      uval = val;
    }

    microfmt::string_view prefix{};
    if (flags.is_bin != 0) {
      do {
        *--start = static_cast<char>('0' + (uval & 1U));
        uval = static_cast<unsigned_t>(uval >> 1);
      } while (uval != 0);
      if (flags.alt_form != 0) {
        prefix = microfmt::string_view("0b");
      }
    } else if (flags.is_hex != 0) {
      start = detail::format_hex_backward(end, uval, flags.uppercase);
      if (flags.alt_form != 0) {
        prefix = flags.uppercase != 0 ? microfmt::string_view("0X") : microfmt::string_view("0x");
      }
    } else {
      start = detail::format_dec_backward(end, uval);
    }

    const size_t digits_len = static_cast<size_t>(end - start);
    detail::emit_formatted_int(out, start, digits_len, is_negative, prefix, width, flags.zero_pad != 0);
    RELOCO_END_UNSAFE_BUFFER_USAGE;
  }
  RELOCO_END_UNSAFE_CODE
};

} // namespace detail

template <typename T>
struct formatter<T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char>>>
    : detail::int_formatter_specs {
  RELOCO_ALWAYS_INLINE void format(T val, const sink &out) const noexcept {
    if constexpr (sizeof(T) <= sizeof(uint64_t)) {
      // No explicit <int64_t>/<uint64_t> template argument: letting plain
      // overload resolution pick the exact-match overload lets the
      // MICROFMT_SHARED, declaration-only, non-template overloads above win
      // over the generic template below (a non-template exact match beats a
      // template exact match) without changing anything in the
      // non-MICROFMT_SHARED build, where only the template exists.
      if constexpr (std::is_signed_v<T>) {
        format_int_impl(static_cast<int64_t>(val), out);
      } else {
        format_int_impl(static_cast<uint64_t>(val), out);
      }
    } else {
      // Fallback for wide integers (> 64-bit) if enabled
      format_int_impl(val, out);
    }
  }
};

// Characters & Booleans
template <> struct formatter<char> {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
  bool debug{false};

  constexpr void parse(format_parse_context &ctx) noexcept { debug = ctx.consume_debug_flag(); }
#else
  constexpr void parse(format_parse_context &) noexcept {}
#endif

  void format(char val, const sink &out) const noexcept {
#ifndef MICROFMT_DISABLE_DEBUG_FLAG
    if (debug) {
      out.put('\'');
      detail::write_escaped_char(out, val, '\'', true);
      out.put('\'');
      return;
    }
#endif
    out.put(val);
  }
};

template <> struct formatter<bool> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(bool val, const sink &out) const noexcept { out.write(val ? string_view("true") : string_view("false")); }
};

// Raw Pointers
namespace detail {

struct MICROFMT_API_CLASS raw_ptr_format {
  int width{0};

  constexpr void parse(format_parse_context &ctx) noexcept {
    const microfmt::string_view s = ctx.spec();
    size_t p = 0;
    if (!s.empty() && s[p] == '0')
      ++p;
    while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
      width = width * 10 + (s[p] - '0');
      ++p;
    }
  }

  // low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked
  // here.
  RELOCO_BEGIN_UNSAFE_CODE
  void do_format(const void *ptr, const sink &out) const noexcept {
    out.write("0x");
    detail::format_unsigned<detail::radix::hex>(out, reinterpret_cast<uintptr_t>(ptr), false, width);
  }
  RELOCO_END_UNSAFE_CODE
};

} // namespace detail

template <typename T>
struct formatter<T *, std::enable_if_t<!std::is_same_v<T, const char> && !std::is_same_v<T, char>>>
    : detail::raw_ptr_format {
  void format(T *ptr, const sink &out) const noexcept { do_format(ptr, out); }
};

template <> struct formatter<std::nullptr_t> {
  constexpr void parse(format_parse_context &) noexcept {}
  void format(std::nullptr_t, const sink &out) const noexcept { out.write("0x0"); }
};

// ============================================================================
// Static Trampoline & Type Table Machinery
// ============================================================================

using format_fn_t = void (*)(const void *val_ptr, microfmt::string_view spec, const sink &out) noexcept;

namespace detail {

/**
 * @brief Detects whether `formatter<T>` has been given a definition (as
 * opposed to just matching the `template <typename T, typename Enable =
 * void> struct formatter;` forward declaration), using the standard
 * `decltype(sizeof(T))` completeness-detection idiom: `sizeof` of an
 * incomplete type in the immediate context of a partial specialization's
 * template argument substitution is a SFINAE failure, not a hard error.
 */
template <typename T, typename = void> struct has_formatter : std::false_type {};

template <typename T> struct has_formatter<T, std::void_t<decltype(sizeof(formatter<T>))>> : std::true_type {};

template <typename T> inline constexpr bool has_formatter_v = has_formatter<T>::value;

// low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked here.
RELOCO_BEGIN_UNSAFE_CODE
template <typename T>
inline void format_type_thunk(const void *val_ptr, microfmt::string_view spec, const sink &out) noexcept {
  // std::decay_t converts char[N] -> const char*, float[] -> float*, etc.
  using DecayedT = std::decay_t<T>;

  // Resolves the erased `val_ptr` back to the value/pointer `handle`
  // expects, exactly as before: for a bounded array argument, that's the
  // decayed pointer to its first element; for anything else, the
  // dereferenced `DecayedT` object itself.
  auto with_value = [&val_ptr](auto &&handle) {
    if constexpr (std::is_array_v<std::remove_reference_t<T>>) {
      const auto *decayed_val = static_cast<const std::remove_all_extents_t<std::remove_reference_t<T>> *>(val_ptr);
      handle(decayed_val);
    } else {
      handle(*static_cast<const DecayedT *>(val_ptr));
    }
  };

  // Priority for a plain `{}`/`{:spec}` placeholder: an explicit
  // `formatter<T>` specialization always wins (unchanged from before,
  // including whatever it does with `spec`); only a `T` with no
  // `formatter<T>` at all falls through to reloco's `Display<T>`/`Debug<T>`
  // customization points, in that order -- both take no spec at all,
  // matching Rust's `Display`/`Debug` (see reloco/fmt.hpp), so `spec` is
  // simply never consulted on those two paths.
  if constexpr (has_formatter_v<DecayedT>) {
    formatter<DecayedT> f;
    format_parse_context ctx(spec);
    f.parse(ctx);
    with_value([&f, &out](const auto &value) { f.format(value, out); });
  } else if constexpr (reloco::has_display_v<DecayedT>) {
    with_value([&out](const auto &value) { reloco::Display<DecayedT>::format(value, out); });
  } else if constexpr (reloco::has_debug_v<DecayedT>) {
    with_value([&out](const auto &value) { reloco::Debug<DecayedT>::format(value, out); });
  } else {
    // No formatter<T>, Display<T>, or Debug<T> found for T: instantiate
    // formatter<DecayedT> anyway so the caller gets the same
    // "incomplete type" compile error as before this change, naming
    // formatter<T> as the customization point to add.
    formatter<DecayedT> f;
    format_parse_context ctx(spec);
    f.parse(ctx);
    with_value([&f, &out](const auto &value) { f.format(value, out); });
  }
}
RELOCO_END_UNSAFE_CODE

/**
 * @brief Drop-in replacement for a `formatter<T> underlying_formatter;`
 * member used by container/wrapper formatters (`reloco.hpp`, `tuple.hpp`,
 * `map_view.hpp`, `filter_view.hpp`, `ranges.hpp`, `variant.hpp`, ...) to
 * format their elements/keys/values.
 *
 * Exposes the same `parse(format_parse_context&)` / `format(const T&, const
 * sink&) const` interface as `formatter<T>` itself, but implements the same
 * `formatter<T>` -> `reloco::Display<T>` -> `reloco::Debug<T>` priority
 * chain as `format_type_thunk` above, instead of requiring a `formatter<T>`
 * specialization unconditionally. This lets element types that only have a
 * `reloco::Display<T>`/`reloco::Debug<T>` (and no `formatter<T>`) be nested
 * inside containers/wrappers.
 *
 * `Display<T>`/`Debug<T>` take no format spec (mirroring Rust), so `parse`
 * simply discards the spec on those two paths, exactly as `format_type_thunk`
 * does for a top-level `{}` placeholder.
 */
template <typename T> struct element_formatter {
  using DecayedT = std::decay_t<T>;

  // `formatter<DecayedT>` must stay unconditionally complete as a data
  // member, so fall back to this stateless stub whenever `DecayedT` has no
  // `formatter<T>` at all (Display<T>/Debug<T>-only case).
  struct no_formatter_stub {
    constexpr void parse(format_parse_context &) noexcept {}
  };

  std::conditional_t<has_formatter_v<DecayedT>, formatter<DecayedT>, no_formatter_stub> underlying{};

  constexpr void parse(format_parse_context &ctx) noexcept { underlying.parse(ctx); }

  void format(const T &value, const sink &out) const noexcept {
    if constexpr (has_formatter_v<DecayedT>) {
      underlying.format(value, out);
    } else if constexpr (reloco::has_display_v<DecayedT>) {
      reloco::Display<DecayedT>::format(value, out);
    } else if constexpr (reloco::has_debug_v<DecayedT>) {
      reloco::Debug<DecayedT>::format(value, out);
    } else {
      // No formatter<T>, Display<T>, or Debug<T> found for T: same
      // "incomplete type" compile error as instantiating formatter<T>
      // directly would have produced before element_formatter existed.
      formatter<DecayedT> f;
      f.format(value, out);
    }
  }
};

#if RELOCO_CXX20
template <typename T> using microfmt_remove_cvref_t = std::remove_cvref_t<T>;
#else
template <typename T> using microfmt_remove_cvref_t = std::remove_cv_t<std::remove_reference_t<T>>;
#endif

/**
 * @brief Collapses argument types to a canonical representative before they
 * reach format_type_table, so that types differing only in ways that
 * format_type_thunk doesn't actually care about don't each generate their own
 * thunk/table instantiation.
 *
 * String-literal arguments are the main offender: "hi" and "hello, world!"
 * deduce to distinct types (char[3], char[14], ...), yet format_type_thunk
 * always treats a bounded char array as "pointer to its first element" and
 * never inspects the bound N, so every length is functionally identical.
 * Collapsing them to a single-element array keeps the array-vs-pointer
 * distinction (and constness) that format_type_thunk relies on while
 * eliminating the combinatorial blowup of thunk/table specializations (and
 * therefore binary size and compile time) across call sites using
 * differently-sized string literals.
 */
template <typename T, typename = void> struct fix_type {
  using type = T;
};
template <size_t N> struct fix_type<char[N]> {
  using type = char[1];
};
template <size_t N> struct fix_type<const char[N]> {
  using type = const char[1];
};

// Plain integers of the same width and signedness format identically (formatter<T> widens to
// int64_t/uint64_t), so int/int32_t/signed int (and long vs long long, ...) share one thunk.
// char, bool and wide characters keep their own formatters and are left alone.
template <typename T>
inline constexpr bool is_collapsible_int_v =
    std::is_integral_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char> && !std::is_same_v<T, wchar_t> &&
    !std::is_same_v<T, char16_t> && !std::is_same_v<T, char32_t> && sizeof(T) <= sizeof(uint64_t);

template <size_t Size, bool Signed> struct sized_int;
template <> struct sized_int<1, true> {
  using type = int8_t;
};
template <> struct sized_int<2, true> {
  using type = int16_t;
};
template <> struct sized_int<4, true> {
  using type = int32_t;
};
template <> struct sized_int<8, true> {
  using type = int64_t;
};
template <> struct sized_int<1, false> {
  using type = uint8_t;
};
template <> struct sized_int<2, false> {
  using type = uint16_t;
};
template <> struct sized_int<4, false> {
  using type = uint32_t;
};
template <> struct sized_int<8, false> {
  using type = uint64_t;
};

template <typename T> struct fix_type<T, std::enable_if_t<is_collapsible_int_v<T>>> {
  using type = typename sized_int<sizeof(T), std::is_signed_v<T>>::type;
};

// Non-char pointers whose formatter is the stock raw_ptr_format one print just the address, so they
// share a single `const void *` thunk. A user-specialized formatter<T *> is left untouched.
template <typename T>
struct fix_type<T *, std::enable_if_t<!std::is_same_v<std::remove_cv_t<T>, char> && has_formatter_v<T *> &&
                                      std::is_base_of_v<raw_ptr_format, formatter<T *>>>> {
  using type = const void *;
};
template <typename T> using fix_type_t = typename fix_type<T>::type;

// C++17 string_view prefix helper
constexpr bool starts_with(microfmt::string_view sv, microfmt::string_view prefix) noexcept {
  return sv.size() >= prefix.size() && sv.compare(0, prefix.size(), prefix) == 0;
}

constexpr bool starts_with(microfmt::string_view sv, char c) noexcept { return !sv.empty() && sv.front() == c; }

template <typename... Args> struct format_type_table {
  // Static array living in flash / .rodata (Zero runtime RAM usage)
  static inline constexpr microfmt::array<format_fn_t, sizeof...(Args)> functions = {
      &format_type_thunk<microfmt_remove_cvref_t<Args>>...};

  static inline constexpr span<const format_fn_t> dynamic_span{functions.data(), functions.size()};
};

// Specialization for zero arguments
template <> struct format_type_table<> {
  static inline constexpr span<const format_fn_t> dynamic_span{};
};

// low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked here.
RELOCO_BEGIN_UNSAFE_CODE
constexpr bool parse_positional_index(microfmt::string_view text, size_t &index) noexcept {
  if (text.empty()) {
    return false;
  }

  constexpr size_t max_size = static_cast<size_t>(-1);
  size_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return false;
    }

    const size_t digit = static_cast<size_t>(c - '0');
    if (value > (max_size - digit) / 10) {
      value = max_size;
    } else {
      value = value * 10 + digit;
    }
  }

  index = value;
  return true;
}
RELOCO_END_UNSAFE_CODE

// A field name: a letter or underscore followed by letters, digits or underscores.
constexpr bool is_identifier(microfmt::string_view text) noexcept {
  if (text.empty()) {
    return false;
  }
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    const bool digit = c >= '0' && c <= '9';
    if (!alpha && !(digit && i > 0)) {
      return false;
    }
  }
  return true;
}

// Represents a pre-parsed action in the format string
struct MICROFMT_API_CLASS RELOCO_POINTER compiled_piece {
  microfmt::string_view literal{}; // Static literal text to emit directly
  microfmt::string_view spec{};    // Format specifier (e.g. ":08x")
  size_t arg_index{0};             // Which argument index to format
  bool is_arg{false};              // true = format arg, false = write literal
};

template <size_t MaxPieces = 32> struct compiled_format {
  microfmt::array<compiled_piece, MaxPieces> pieces{};
  size_t count{0};
};

template <size_t MaxPieces = 32>
constexpr compiled_format<MaxPieces> compile_format_string(microfmt::string_view str) noexcept {
  compiled_format<MaxPieces> result{};
  size_t arg_idx = 0;
  size_t lit_start = 0;

  for (size_t i = 0; i < str.size(); ++i) {
    if (str[i] == '{') {
      if (i + 1 < str.size() && str[i + 1] == '{') {
        if (i > lit_start) {
          result.pieces[result.count++] = compiled_piece{str.substr(lit_start, i - lit_start), {}, 0, false};
        }
        result.pieces[result.count++] = compiled_piece{str.substr(i, 1), {}, 0, false};
        ++i;
        lit_start = i + 1;
        continue;
      }

      // Record preceding literal if non-empty
      if (i > lit_start) {
        result.pieces[result.count++] = compiled_piece{str.substr(lit_start, i - lit_start), {}, 0, false};
      }

      // Find matching '}'
      size_t end = i + 1;
      while (end < str.size() && str[end] != '}') {
        ++end;
      }

      const microfmt::string_view replacement = str.substr(i + 1, end - (i + 1));
      const size_t colon_pos = replacement.find(':');
      const microfmt::string_view index =
          colon_pos == microfmt::string_view::npos ? replacement : replacement.substr(0, colon_pos);
      const microfmt::string_view spec =
          colon_pos == microfmt::string_view::npos ? microfmt::string_view{} : replacement.substr(colon_pos + 1);
      size_t piece_arg_index = arg_idx;
      if (!parse_positional_index(index, piece_arg_index)) {
        ++arg_idx;
      }
      result.pieces[result.count++] = compiled_piece{{}, spec, piece_arg_index, true};

      i = end;
      lit_start = i + 1;
    } else if (str[i] == '}') {
      if (i + 1 < str.size() && str[i + 1] == '}') {
        if (i > lit_start) {
          result.pieces[result.count++] = compiled_piece{str.substr(lit_start, i - lit_start), {}, 0, false};
        }
        result.pieces[result.count++] = compiled_piece{str.substr(i, 1), {}, 0, false};
        ++i;
        lit_start = i + 1;
        continue;
      }
    }
  }

  // Trailing literal
  if (lit_start < str.size()) {
    result.pieces[result.count++] = compiled_piece{str.substr(lit_start), {}, 0, false};
  }

  return result;
}

// Helper to extract the N-th argument from a parameter pack
// low-level formatting: raw character pointers and integer width conversions bounded by the buffer sizes checked here.
RELOCO_BEGIN_UNSAFE_CODE
template <size_t TargetIdx, size_t CurIdx, typename T, typename... Rest>
RELOCO_ALWAYS_INLINE inline const void *get_arg_by_index(const T &first, const Rest &...rest) noexcept {
  if constexpr (TargetIdx == CurIdx) {
    return static_cast<const void *>(&first);
  } else {
    return get_arg_by_index<TargetIdx, CurIdx + 1>(rest...);
  }
}
RELOCO_END_UNSAFE_CODE

template <typename StrProvider> struct compiled_string_storage {
  static constexpr auto source = StrProvider::get();
  static constexpr auto compiled = compile_format_string<source.size() + 1>(source);
};

// Formats a single compiled piece with zero runtime indirect thunks
template <typename StrProvider, size_t PieceIdx, typename... Args>
RELOCO_ALWAYS_INLINE inline void emit_piece_by_index(const sink &out,
                                                     const std::tuple<const Args &...> &arg_tuple) noexcept {
  constexpr auto &piece = compiled_string_storage<StrProvider>::compiled.pieces[PieceIdx];

  if constexpr (!piece.is_arg) {
    out.write(piece.literal);
  } else {
    // Select the argument reference from the tuple
    const auto &arg = std::get<piece.arg_index>(arg_tuple);
    using arg_t = microfmt_remove_cvref_t<decltype(arg)>;

    formatter<arg_t> fmt{};
    format_parse_context ctx(piece.spec);
    fmt.parse(ctx);
    fmt.format(arg, out);
  }
}

template <typename StrProvider, typename... Args, size_t... Is>
RELOCO_ALWAYS_INLINE inline void unrolled_format_impl(const sink &out, std::index_sequence<Is...>,
                                                      const Args &...args) noexcept {
  auto arg_tuple = std::forward_as_tuple(args...);
  (void)arg_tuple;
  (emit_piece_by_index<StrProvider, Is>(out, arg_tuple), ...);
}

} // namespace detail

// ============================================================================
// as_debug(): Forced Debug-Priority Formatting
// ============================================================================

namespace detail {

/**
 * @brief Non-owning wrapper produced by @ref as_debug, carrying no state of
 * its own beyond a reference to the wrapped value; all the priority logic
 * lives in `formatter<debug_view<T>>::format` below.
 */
template <typename T> struct RELOCO_POINTER debug_view {
  const T &value;
};

} // namespace detail

/**
 * @brief Wraps @p value so it always renders through reloco's `Debug<T>`
 * customization point when one exists, matching Rust's `{:?}`.
 *
 * Priority (opposite of a plain `{}`/`{:spec}` placeholder, see
 * `format_type_thunk` above): `Debug<T>` first, then `formatter<T>` (with
 * its normal `spec`-driven parsing -- e.g. `microfmt::string_view`/`char`'s
 * own `?`-flag debug quoting, see `format_parse_context::consume_debug_flag`),
 * and finally `Display<T>` as the last resort. `Debug<T>`/`Display<T>`
 * ignore `spec` entirely, exactly like a plain placeholder.
 *
 * @tparam T Type of the wrapped value.
 * @param value Value to format in debug mode; borrowed, not copied -- must
 * outlive the resulting wrapper (rvalues are rejected below).
 * @return A `debug_view<T>` usable directly as a `format`/`format_to` argument.
 */
template <typename T> [[nodiscard]] constexpr auto as_debug(const T &value RELOCO_LIFETIMEBOUND) noexcept {
  return detail::debug_view<T>{value};
}

// Rejects rvalue/temporary bindings (a plain `template <typename T> auto
// as_debug(T &&)` would also match lvalues -- T deducing to `T &` there --
// making it ambiguous with the overload above instead of rvalue-exclusive;
// same `enable_if_t<!is_lvalue_reference_v<T>>` guard as
// reloco::value_ref's own rvalue-rejecting constructor).
template <typename T, std::enable_if_t<!std::is_lvalue_reference_v<T>, int> = 0>
[[nodiscard]] constexpr auto as_debug(T &&) noexcept = delete;

template <typename T> struct formatter<detail::debug_view<T>> {
  using DecayedT = std::decay_t<T>;

  // Only ever meaningfully used (parsed/formatted) when neither `Debug<T>`
  // nor `Display<T>` exists, so `formatter<DecayedT>` falls back to a
  // stateless stub -- which must still be a complete type, since it is an
  // unconditional data member -- rather than requiring `formatter<DecayedT>`
  // itself to be complete/instantiable in the `Debug<T>`/`Display<T>` cases.
  struct no_formatter_stub {
    constexpr void parse(format_parse_context &) noexcept {}
  };

  std::conditional_t<!reloco::has_debug_v<DecayedT> && detail::has_formatter_v<DecayedT>, formatter<DecayedT>,
                     no_formatter_stub>
      underlying{};

  constexpr void parse(format_parse_context &ctx) noexcept { underlying.parse(ctx); }

  void format(const detail::debug_view<T> &view, const sink &out) const noexcept {
    if constexpr (reloco::has_debug_v<DecayedT>) {
      reloco::Debug<DecayedT>::format(view.value, out);
    } else if constexpr (detail::has_formatter_v<DecayedT>) {
      underlying.format(view.value, out);
    } else if constexpr (reloco::has_display_v<DecayedT>) {
      reloco::Display<DecayedT>::format(view.value, out);
    } else {
      static_assert(reloco::has_debug_v<DecayedT> || detail::has_formatter_v<DecayedT> ||
                        reloco::has_display_v<DecayedT>,
                    "microfmt::as_debug(value): no Debug<T>, formatter<T>, or Display<T> found for T");
    }
  }
};

// ============================================================================
// Core Execution Loop
// ============================================================================

// Declared here (decorated with MICROFMT_API, see detail/compat.hpp) so
// every microfmt header sees a consistent signature regardless of build
// mode; the body itself lives in microfmt.ipp, included below.
MICROFMT_API void vformat_to(const sink &out, const microfmt::string_view fmt, const span<const void *const> arg_ptrs,
                             const span<const format_fn_t> arg_fns,
                             const span<const microfmt::string_view> arg_names = {}) noexcept;

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "microfmt.ipp"
#endif

// ============================================================================
// Public Entry Points
// ============================================================================

template <typename... Args>
RELOCO_CONSTEXPR20 inline void format_to(const sink &out, microfmt::string_view fmt, const Args &...args) noexcept {
  if constexpr (sizeof...(Args) == 0) {
    vformat_to(out, fmt, {}, {});
  } else {
    // NOLINTNEXTLINE(reloco-no-c-array): fixed-size buffer/table for span APIs
    const void *const arg_ptrs[] = {static_cast<const void *>(&args)...};
    constexpr auto thunks = detail::format_type_table<detail::fix_type_t<Args>...>::dynamic_span;

    if constexpr (detail::any_named_arg_v<Args...>) {
      // NOLINTNEXTLINE(reloco-no-c-array): fixed-size name table for span APIs
      const microfmt::string_view names[] = {detail::arg_label(args)...};
      vformat_to(out, fmt, span<const void *const>(arg_ptrs, sizeof...(Args)), thunks,
                 span<const microfmt::string_view>(names, sizeof...(Args)));
    } else {
      vformat_to(out, fmt, span<const void *const>(arg_ptrs, sizeof...(Args)), thunks);
    }
  }
}

template <typename OutputIt, typename... Args>
RELOCO_CONSTEXPR20 inline OutputIt format_to(OutputIt it, microfmt::string_view fmt, const Args &...args) noexcept {
  iterator_sink<OutputIt> isink(it);
  format_to(isink.as_sink(), fmt, args...);
  return isink.current();
}

template <size_t N, typename... Args>
[[nodiscard]] RELOCO_CONSTEXPR20 inline buffer_sink<N> format(microfmt::string_view fmt, const Args &...args) noexcept {
  buffer_sink<N> buf;
  format_to(buf.as_sink(), fmt, args...);
  return buf;
}

template <typename Provider> struct compile_string_holder {
  using provider_type = Provider;

  [[nodiscard]] constexpr microfmt::string_view get() const & noexcept RELOCO_LIFETIMEBOUND { return Provider::get(); }

  [[nodiscard]] constexpr microfmt::string_view get() const && = delete;
};

// MICROFMT_COMPACT_STRING (opt-in, define before including microfmt): MICROFMT_STRING(s) validates
// the format string at compile time but yields a plain microfmt::string_view instead of a
// per-literal compile_string_holder<Provider>. Call sites then share the runtime vformat_to path
// (no per-string format_to/print/log instantiations, no unrolled code), trading the unrolled
// fast path for binary size. The check is a constexpr compile_format_string evaluation inside a
// constexpr lambda, so it works in C++17 as well.
#if defined(MICROFMT_COMPACT_STRING)
#define MICROFMT_STRING(s)                                                                                             \
  ([]() constexpr -> ::microfmt::string_view {                                                                         \
    constexpr ::microfmt::string_view microfmt_sv{s, sizeof(s) - 1};                                                   \
    constexpr auto microfmt_checked = ::microfmt::detail::compile_format_string<sizeof(s)>(microfmt_sv);               \
    static_assert(microfmt_checked.count <= sizeof(s), "invalid microfmt format string");                              \
    return microfmt_sv;                                                                                                \
  }())
#else
// Creates a unique static provider for C++17 compatibility
#define MICROFMT_STRING(s)                                                                                             \
  ([] {                                                                                                                \
    struct str_provider {                                                                                              \
      static constexpr microfmt::string_view get() noexcept { return microfmt::string_view{s, sizeof(s) - 1}; }        \
    };                                                                                                                 \
    return ::microfmt::compile_string_holder<str_provider>{};                                                          \
  }())
#endif

// Compile-time unrolled overload (Zero stack arg_ptrs, zero indirect thunks)
//
// Only unrolls per-call-site in the default header-only build. Under
// MICROFMT_SHARED this degrades to the ordinary runtime-format-string
// overload above instead: the per-call-site unrolled expansion is exactly
// the kind of cost that keeps duplicating across every .so shard that
// #includes microfmt (unlike vformat_to/format_int_impl, it is inherently
// one instantiation per unique call site, not per Args pack, so it cannot
// be shared the same way even within a single .so -- see
// tools/codesize/testbed/README.md), while the runtime overload shares one
// MICROFMT_SHARED vformat_to definition across every consumer. The
// trade-off: an out-of-range `{N}` argument reference is a hard compile
// error via `std::get` in the unrolled path, but only the usual
// runtime "{MISSING}" fallback once degraded.
template <typename StrProvider, typename... Args>
RELOCO_CONSTEXPR20 inline void format_to(const sink &out, compile_string_holder<StrProvider>,
                                         const Args &...args) noexcept {
#if defined(MICROFMT_SHARED)
  format_to(out, StrProvider::get(), args...);
#else
  if constexpr (detail::any_named_arg_v<Args...>) {
    // the unrolled path resolves fields by position; names are resolved by the runtime engine
    format_to(out, StrProvider::get(), args...);
  } else {
    constexpr size_t num_pieces = detail::compiled_string_storage<StrProvider>::compiled.count;

    detail::unrolled_format_impl<StrProvider>(out, std::make_index_sequence<num_pieces>{}, args...);
  }
#endif
}

// Compile-time overload
template <typename OutputIt, typename StrProvider, typename... Args>
RELOCO_CONSTEXPR20 inline OutputIt format_to(OutputIt it, compile_string_holder<StrProvider> fmt,
                                             const Args &...args) noexcept {
  iterator_sink<OutputIt> isink(it);
  format_to(isink.as_sink(), fmt, args...);
  return isink.current();
}

// Compile-time overload
template <size_t N, typename StrProvider, typename... Args>
[[nodiscard]] RELOCO_CONSTEXPR20 inline buffer_sink<N> format(compile_string_holder<StrProvider> fmt,
                                                              const Args &...args) noexcept {
  buffer_sink<N> buf;
  format_to(buf.as_sink(), fmt, args...);
  return buf;
}

/**
 * @brief Formats arguments into a newly constructed container (e.g., std::string)
 * using a runtime format string.
 *
 * @tparam TargetContainer The container type to return (defaults to std::string).
 * @tparam Args            Formatting argument types.
 * @param fmt              Format string view.
 * @param args             Values to format.
 * @return TargetContainer Populated container with the formatted result.
 */
template <typename TargetContainer, typename... Args>
[[nodiscard]] inline TargetContainer
// NOLINTNEXTLINE(reloco-noexcept): std container allocation may throw (std-interop contract)
format_as(string_view fmt, const Args &...args) {
  TargetContainer result;
  format_to(std::back_inserter(result), fmt, args...);
  return result;
}

/**
 * @brief Formats arguments into a newly constructed container using a compile-time
 * checked format string holder.
 */
template <typename TargetContainer, typename StrProvider, typename... Args>
[[nodiscard]] inline TargetContainer
// NOLINTNEXTLINE(reloco-noexcept): std container allocation may throw (std-interop contract)
format_as(compile_string_holder<StrProvider> fmt, const Args &...args) {
  TargetContainer result;
  format_to(std::back_inserter(result), fmt, args...);
  return result;
}

/**
 * @brief Type-erased, non-owning view of formatting arguments.
 *
 * Can be passed cheaply by value into lambdas or non-template functions,
 * avoiding variadic template bloat and deep stack copies.
 */
struct MICROFMT_API_CLASS RELOCO_POINTER format_args {
  span<const void *const> ptrs;
  span<const format_fn_t> fns;
  span<const microfmt::string_view> names{}; ///< Empty, or one label per argument (empty label = positional only).
};

namespace detail {

/**
 * @brief Stack storage for type-erased argument pointers.
 */
// Holds the per-argument labels only when at least one argument is named, so plain calls pay no stack.
template <bool Any, size_t N> struct names_holder {
  template <typename... A> constexpr explicit names_holder(const A &...) noexcept {}
  [[nodiscard]] constexpr span<const microfmt::string_view> names() const & noexcept RELOCO_LIFETIMEBOUND { return {}; }
  [[nodiscard]] constexpr span<const microfmt::string_view> names() const && = delete;
};

template <size_t N> struct names_holder<true, N> {
  microfmt::array<microfmt::string_view, N> labels;

  template <typename... A>
  constexpr explicit names_holder(const A &...args) noexcept : labels{{detail::arg_label(args)...}} {}

  [[nodiscard]] constexpr span<const microfmt::string_view> names() const & noexcept RELOCO_LIFETIMEBOUND {
    return {labels.data(), labels.size()};
  }
  [[nodiscard]] constexpr span<const microfmt::string_view> names() const && = delete;
};

template <typename... Args>
struct RELOCO_POINTER format_args_store : names_holder<any_named_arg_v<Args...>, sizeof...(Args)> {
  // Use size 1 for empty packs to avoid zero-length array compiler errors
  // NOLINTNEXTLINE(reloco-no-c-array): pack-sized fixed table; reloco::array is not available in this core header
  const void *const ptrs[sizeof...(Args) == 0 ? 1 : sizeof...(Args)];

  // Captures pointers to `args`; the constructed object (and thus any
  // temporaries bound to `args`) must outlive its use, hence RELOCO_LIFETIMEBOUND.
  RELOCO_CONSTEXPR20 explicit format_args_store(const Args &...args RELOCO_LIFETIMEBOUND) noexcept
      : names_holder<any_named_arg_v<Args...>, sizeof...(Args)>(args...), ptrs{static_cast<const void *>(&args)...} {}

  [[nodiscard]] RELOCO_CONSTEXPR20 format_args view() const noexcept RELOCO_LIFETIMEBOUND {
    if constexpr (sizeof...(Args) == 0) {
      return {span<const void *const>{}, span<const format_fn_t>{}, span<const microfmt::string_view>{}};
    } else {
      return {span<const void *const>(ptrs, sizeof...(Args)),
              detail::format_type_table<detail::fix_type_t<Args>...>::dynamic_span, this->names()};
    }
  }

  // Implicit conversion makes passing to vformat_to seamless
  // NOLINTNEXTLINE(reloco-explicit-conversion): implicit by design so the store passes straight to vformat_to
  RELOCO_CONSTEXPR20 operator format_args() const noexcept RELOCO_LIFETIMEBOUND { return view(); }
};

// Zero-argument specialization
template <> struct RELOCO_POINTER format_args_store<> {
  RELOCO_CONSTEXPR20 explicit format_args_store() noexcept = default;

  [[nodiscard]] RELOCO_CONSTEXPR20 format_args view() const noexcept {
    return {span<const void *const>{}, span<const format_fn_t>{}};
  }

  // NOLINTNEXTLINE(reloco-explicit-conversion): implicit by design so the store passes straight to vformat_to
  RELOCO_CONSTEXPR20 operator format_args() const noexcept { return view(); }
};

} // namespace detail

/**
 * @brief Captures arguments into a type-erased storage object.
 *
 * The returned object MUST live on the stack for the duration of the formatting operation.
 */
template <typename... Args>
[[nodiscard]] RELOCO_CONSTEXPR20 auto make_format_args(const Args &...args RELOCO_LIFETIMEBOUND) noexcept {
  return detail::format_args_store<Args...>(args...);
}

/**
 * @brief Fixed-capacity argument list that is filled at runtime, without allocation.
 *
 * Why: `format_to` needs the arguments listed in the source code. When they
 * come from data (for example the fields of a log record, or the entries a
 * configuration file asks for), use this builder, then pass it to
 * `vformat_args_to` together with a format string whose `{name}` fields match.
 * It only borrows the values, so each one must outlive the formatting call;
 * pushing a temporary is therefore rejected at compile time.
 */
template <size_t Capacity> class RELOCO_POINTER dynamic_format_args {
public:
  dynamic_format_args() noexcept = default;

  /** @brief Appends @p value labelled @p name; returns false (and adds nothing) when full. */
  template <typename T>
  [[nodiscard]] bool push(microfmt::string_view name, const T &value RELOCO_LIFETIMEBOUND) noexcept {
    if (count_ >= Capacity) {
      return false;
    }
    ptrs_[count_] = static_cast<const void *>(&value);
    fns_[count_] = &detail::format_type_thunk<detail::microfmt_remove_cvref_t<detail::fix_type_t<T>>>;
    names_[count_] = name;
    ++count_;
    return true;
  }

  /** @brief Appends an unnamed @p value (reachable by position only). */
  template <typename T> [[nodiscard]] bool push(const T &value RELOCO_LIFETIMEBOUND) noexcept {
    return push(microfmt::string_view{}, value);
  }

  template <typename T> bool push(microfmt::string_view, const T &&) = delete;
  template <typename T> bool push(const T &&) = delete;

  /** @brief Number of arguments added so far. */
  [[nodiscard]] size_t size() const noexcept { return count_; }

  /** @brief Type-erased view for `vformat_args_to`; valid while this object and the pushed values live. */
  [[nodiscard]] format_args view() const & noexcept RELOCO_LIFETIMEBOUND {
    return {span<const void *const>(ptrs_.data(), count_), span<const format_fn_t>(fns_.data(), count_),
            span<const microfmt::string_view>(names_.data(), count_)};
  }
  [[nodiscard]] format_args view() const && = delete;

  // NOLINTNEXTLINE(reloco-explicit-conversion): implicit by design so the builder passes straight to vformat_args_to
  operator format_args() const & noexcept RELOCO_LIFETIMEBOUND { return view(); }
  operator format_args() const && = delete;

private:
  microfmt::array<const void *, Capacity> ptrs_{};
  microfmt::array<format_fn_t, Capacity> fns_{};
  microfmt::array<microfmt::string_view, Capacity> names_{};
  size_t count_{0};
};

/**
 * @brief Type-erased formatting engine entry point.
 *
 * Formats a string using a pre-compiled `format_args` block.
 * This is non-templated to minimize binary bloat and allow deferred formatting.
 *
 * @param out  The destination sink.
 * @param fmt  The format string view.
 * @param args The type-erased argument view.
 */
inline void vformat_args_to(const sink &out, microfmt::string_view fmt, format_args args) noexcept {
  // Delegate to the internal core implementation that handles the unsafe buffer parsing
  vformat_to(out, fmt, args.ptrs, args.fns, args.names);
}

/**
 * @brief Formats type-erased arguments into a newly constructed container (e.g., std::string).
 *
 * This is the non-templated (on arguments) counterpart to @ref format_as.
 *
 * @tparam TargetContainer The container type to return (like std::string).
 * @param fmt              Format string view.
 * @param args             Type-erased formatting argument view.
 * @return TargetContainer Populated container with the formatted result.
 */
template <typename TargetContainer>
[[nodiscard]] inline TargetContainer
// NOLINTNEXTLINE(reloco-noexcept): std container allocation may throw (std-interop contract)
vformat_args_as(microfmt::string_view fmt, format_args args) {
  TargetContainer result;
  auto it = std::back_inserter(result);
  iterator_sink<decltype(it)> isink(it);
  vformat_args_to(isink.as_sink(), fmt, args);
  return result;
}

} // namespace microfmt
