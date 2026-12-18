#pragma once
#include "microfmt/microfmt.hpp"
#include <reloco/default_allocator.hpp>
#include <reloco/sso_vector.hpp>

namespace microfmt {

/**
 * @brief A dynamically growing character buffer with inline storage.
 *
 * Up to @p InlineCapacity characters live inside the object; past that the buffer grows through its allocator
 * (a `reloco::sso_vector<char, InlineCapacity>`). When the allocator fails, a write keeps what still fits and drops
 * the rest, so formatting never fails.
 *
 * @tparam InlineCapacity Number of characters stored inline.
 */
template <std::size_t InlineCapacity = 512> class RELOCO_OWNER memory_buffer {
  using storage_type = reloco::sso_vector<char, InlineCapacity>;

public:
  using value_type = char;
  using size_type = std::size_t;
  using difference_type = std::ptrdiff_t;
  using reference = char &;
  using const_reference = const char &;
  using pointer = char *;
  using const_pointer = const char *;
  using iterator = typename storage_type::iterator;
  using const_iterator = typename storage_type::const_iterator;

  explicit memory_buffer(reloco::allocator_ref alloc RELOCO_LIFETIMEBOUND) noexcept : m_chars(alloc) {}

  memory_buffer() noexcept : memory_buffer(reloco::default_allocator()) {}

  memory_buffer(const memory_buffer &) = delete;
  memory_buffer &operator=(const memory_buffer &) = delete;
  memory_buffer(memory_buffer &&) noexcept = default;
  memory_buffer &operator=(memory_buffer &&) noexcept = default;
  ~memory_buffer() noexcept = default;

  RELOCO_BLOCK_RVALUE_ACCESS(memory_buffer);

  /**
   * @brief Creates a type-erased @ref sink adapter pointing to this instance.
   */
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&memory_buffer::append>(*this); }

  [[nodiscard]] microfmt::string_view view() const & noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::string_view::from_bytes(span<const char>(m_chars));
  }

  // --- STL Range & Capacity Observers ---
  [[nodiscard]] pointer data() & noexcept RELOCO_LIFETIMEBOUND { return m_chars.data(); }
  [[nodiscard]] const_pointer data() const & noexcept RELOCO_LIFETIMEBOUND { return m_chars.data(); }

  [[nodiscard]] iterator begin() & noexcept RELOCO_LIFETIMEBOUND { return m_chars.begin(); }
  [[nodiscard]] const_iterator begin() const & noexcept RELOCO_LIFETIMEBOUND { return m_chars.begin(); }
  [[nodiscard]] const_iterator cbegin() const & noexcept RELOCO_LIFETIMEBOUND { return m_chars.begin(); }

  [[nodiscard]] iterator end() & noexcept RELOCO_LIFETIMEBOUND { return m_chars.end(); }
  [[nodiscard]] const_iterator end() const & noexcept RELOCO_LIFETIMEBOUND { return m_chars.end(); }
  [[nodiscard]] const_iterator cend() const & noexcept RELOCO_LIFETIMEBOUND { return m_chars.end(); }

  [[nodiscard]] size_type size() const noexcept { return m_chars.size(); }
  [[nodiscard]] size_type capacity() const noexcept { return m_chars.capacity(); }
  [[nodiscard]] bool empty() const noexcept { return m_chars.empty(); }

  [[nodiscard]] reference operator[](size_type pos) & noexcept RELOCO_LIFETIMEBOUND { return m_chars[pos]; }
  [[nodiscard]] const_reference operator[](size_type pos) const & noexcept RELOCO_LIFETIMEBOUND {
    return m_chars[pos];
  }

  [[nodiscard]] reference front() & noexcept RELOCO_LIFETIMEBOUND { return m_chars.front(); }
  [[nodiscard]] const_reference front() const & noexcept RELOCO_LIFETIMEBOUND { return m_chars.front(); }
  [[nodiscard]] reference back() & noexcept RELOCO_LIFETIMEBOUND { return m_chars.back(); }
  [[nodiscard]] const_reference back() const & noexcept RELOCO_LIFETIMEBOUND { return m_chars.back(); }

  RELOCO_REINITIALIZES void clear() & noexcept { m_chars.clear(); }

  /**
   * @brief Appends one character (enables std::back_inserter); dropped when the buffer cannot grow.
   */
  void push_back(char c) & noexcept { std::ignore = m_chars.try_push_back(c); }

  /**
   * @brief Appends @p sv; when the buffer cannot grow, keeps the part that fits.
   */
  void append(microfmt::string_view sv) noexcept {
    const span<const char> chars = sv.as_span();
    if (m_chars.try_append(chars))
      return;
    std::ignore = m_chars.try_append(chars.first(m_chars.capacity() - m_chars.size()));
  }

private:
  storage_type m_chars;
};

} // namespace microfmt
