// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file deferred_decoder.ipp @brief Out-of-line bodies for deferred_decoder.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

#include "../formatters/floating.hpp"

#include <reloco/crc.hpp>

namespace microfmt::log {

namespace detail::deferred {

/** @brief Reads little-endian numbers; after a read beyond the end everything is 0 and `ok` false. */
struct RELOCO_POINTER payload_reader {
  microfmt::string_view rest;
  bool ok{true};

  [[nodiscard]] std::uint64_t bytes(std::size_t count) noexcept {
    const microfmt::string_view s = take(count);
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
      v |= std::uint64_t{static_cast<unsigned char>(s[i])} << (8U * i);
    }
    return v;
  }
  [[nodiscard]] std::uint64_t uleb() noexcept {
    std::uint64_t v = 0;
    for (unsigned shift = 0; shift < 70; shift += 7) {
      const std::uint64_t b = bytes(1);
      v |= shift < 64 ? (b & 0x7FU) << shift : 0U;
      if ((b & 0x80U) == 0) {
        return v;
      }
    }
    ok = false;
    return 0;
  }
  [[nodiscard]] microfmt::string_view take(std::size_t count) noexcept {
    if (!ok || count > rest.size()) {
      ok = false;
      return {};
    }
    const microfmt::string_view s = rest.substr(0, count);
    rest = rest.substr(count);
    return s;
  }
  [[nodiscard]] microfmt::string_view text() noexcept {
    const std::size_t end = rest.find('\0');
    if (end == microfmt::string_view::npos) {
      ok = false;
      return {};
    }
    const microfmt::string_view s = rest.substr(0, end);
    rest = rest.substr(end + 1);
    return s;
  }
};

/** @brief Where the next entry is from @p at on; `npos` if there is none. */
[[nodiscard]] inline std::size_t find_entry(microfmt::string_view file, std::size_t at) noexcept {
  for (;; ++at) {
    at = file.find(magic_head, at);
    if (at == microfmt::string_view::npos || file.size() - at < entry_fixed) {
      return microfmt::string_view::npos;
    }
    if (file.substr(at + 1, magic_tail.size()) != microfmt::string_view(magic_tail.as_span())) {
      continue;
    }
    payload_reader r{file.substr(at).substr(8)};
    const std::uint64_t id = r.bytes(4);
    const std::size_t size = std::size_t{static_cast<std::uint16_t>(r.bytes(2))} + 7;
    if (size <= file.size() - at - 12 && id_of(file.substr(at).substr(12, size)) == id) {
      return at;
    }
  }
}
[[nodiscard]] inline microfmt::string_view entry_at(microfmt::string_view file RELOCO_LIFETIMEBOUND,
                                                    std::size_t at) noexcept {
  payload_reader r{file.substr(at).substr(12)};
  return file.substr(at, std::size_t{static_cast<std::uint16_t>(r.bytes(2))} + entry_fixed);
}

/** @brief The first of @p index whose id is not below @p id. */
[[nodiscard]] inline std::size_t lower_bound(microfmt::span<const deferred_entry> index, std::uint32_t id) noexcept {
  std::size_t low = 0;
  std::size_t high = index.size();
  while (low < high) {
    const std::size_t mid = low + (high - low) / 2;
    if (index[mid].id < id) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return low;
}

template <typename T>
MICROFMT_NOINLINE void print_parsed(const formatter<T> &f, const T &value, const sink &out) noexcept {
  f.format(value, out);
}
template <typename T>
MICROFMT_NOINLINE void print_one(const T &value, microfmt::string_view spec, const sink &out) noexcept {
  formatter<T> f{};
  format_parse_context ctx(spec);
  f.parse(ctx);
  print_parsed(f, value, out);
}
#ifdef RELOCO_ENABLE_FLOAT
template <typename T, typename Bits> [[nodiscard]] T real_of(Bits bits) noexcept {
  static_assert(sizeof(T) == sizeof(Bits), "the same size");
  T v{};
  reloco::from_ref(v).as_writable_bytes().copy_from(reloco::from_ref(bits).as_bytes());
  return v;
}
#endif

MICROFMT_NOINLINE inline void print_argument(const deferred_record::argument &a, microfmt::string_view spec,
                                             const sink &out) noexcept {
  switch (a.type) {
  case kind::boolean:
    print_one<bool>(a.bits != 0, spec, out);
    break;
  case kind::character:
    print_one<char>(static_cast<char>(static_cast<unsigned char>(a.bits & 0xFFU)), spec, out);
    break;
  case kind::signed_integer:
    print_one<std::int64_t>(static_cast<std::int64_t>(a.bits >> 1U) ^ -static_cast<std::int64_t>(a.bits & 1U), spec,
                            out);
    break;
  case kind::unsigned_integer:
    print_one<std::uint64_t>(a.bits, spec, out);
    break;
#ifdef RELOCO_ENABLE_FLOAT
  case kind::single:
    print_one<float>(real_of<float>(static_cast<std::uint32_t>(a.bits)), spec, out);
    break;
  case kind::number:
    print_one<double>(real_of<double>(a.bits), spec, out);
    break;
#else
  case kind::single: // only its bits
  case kind::number:
#endif
  case kind::pointer:
    microfmt::format_to(out, "{:#x}", a.bits); // the size of the device's pointers is not that of ours
    break;
  case kind::text:
    print_one<microfmt::string_view>(a.text, spec, out);
    break;
  case kind::printed:
    out.write(a.text);
    break;
  }
}

/** @brief The placeholder whose text between the braces is @p inside. */
MICROFMT_NOINLINE inline void print_placeholder(const deferred_record &r, microfmt::string_view inside,
                                                std::size_t &automatic, const sink &out) noexcept {
  const std::size_t colon = inside.find(':');
  std::size_t index = automatic;
  if (!microfmt::detail::parse_positional_index(inside.substr(0, colon), index)) {
    ++automatic;
  }
  if (index < r.count) {
    print_argument(r.arguments[index],
                   colon == microfmt::string_view::npos ? microfmt::string_view() : inside.substr(colon + 1), out);
  } else {
    out.write("{MISSING}");
  }
}

/** @brief Reads what @p kinds says. @return Whether it was all there, and nothing else. */
[[nodiscard]] MICROFMT_NOINLINE inline bool read_arguments(microfmt::string_view kinds,
                                                           payload_reader in RELOCO_LIFETIME_CAPTURE_BY(out),
                                                           deferred_record &out) noexcept {
  for (std::size_t i = 0; i < kinds.size(); ++i) {
    deferred_record::argument &a = out.arguments[i];
    a = {static_cast<kind>(kinds[i]), 0, {}};
    switch (a.type) {
    case kind::boolean:
    case kind::character:
      a.bits = in.bytes(1);
      break;
    case kind::single:
      a.bits = in.bytes(4);
      break;
    case kind::number:
      a.bits = in.bytes(8);
      break;
    case kind::signed_integer:
    case kind::unsigned_integer:
    case kind::pointer:
      a.bits = in.uleb();
      break;
    case kind::text:
    case kind::printed: {
      const auto size = static_cast<std::size_t>(in.bytes(2));
      a.text = in.take(size);
      break;
    }
    default:
      return false;
    }
  }
  return in.ok && in.rest.empty();
}

/** @brief Reads what the program says of the message. @return Whether it makes sense. */
[[nodiscard]] MICROFMT_NOINLINE inline bool
read_entry(microfmt::string_view file RELOCO_LIFETIME_CAPTURE_BY(kinds, out), std::size_t at,
           microfmt::string_view &kinds, deferred_record &out) noexcept {
  payload_reader entry{entry_at(file, at).substr(14)};
  out.severity = static_cast<level>(entry.bytes(1));
  out.line = static_cast<int>(entry.bytes(4));
  kinds = entry.text();
  out.format = entry.text();
  out.file = entry.text();
  return entry.ok && kinds.size() <= max_arguments && out.severity < level::off;
}

} // namespace detail::deferred

MICROFMT_API std::size_t deferred_messages::count(microfmt::span<const std::byte> file) noexcept {
  const microfmt::string_view text = microfmt::string_view::from_bytes(file);
  std::size_t n = 0;
  for (std::size_t at = detail::deferred::find_entry(text, 0); at != microfmt::string_view::npos;
       at = detail::deferred::find_entry(text, at + 1)) {
    ++n;
  }
  return n;
}

MICROFMT_API reloco::result<deferred_messages>
deferred_messages::open(microfmt::span<const std::byte> file RELOCO_LIFETIMEBOUND,
                        microfmt::span<deferred_entry> index RELOCO_LIFETIMEBOUND) noexcept {
  namespace d = detail::deferred;
  const microfmt::string_view text = microfmt::string_view::from_bytes(file);
  if (text.size() > 0xFFFFFFFFU) {
    return reloco::unexpected(reloco::error::file_too_large);
  }
  std::size_t count = 0;
  for (std::size_t at = d::find_entry(text, 0); at != microfmt::string_view::npos; at = d::find_entry(text, at + 1)) {
    d::payload_reader r{text.substr(at).substr(8)};
    const auto id = static_cast<std::uint32_t>(r.bytes(4));
    const std::size_t place = d::lower_bound(index.first(count), id);
    if (place < count && index[place].id == id) {
      if (d::entry_at(text, index[place].at) != d::entry_at(text, at)) {
        return reloco::unexpected(reloco::error::already_exists);
      }
      continue; // of an inline function, or a loaded and a stored copy
    }
    if (count == index.size()) {
      return reloco::unexpected(reloco::error::capacity_exceeded);
    }
    for (std::size_t i = count; i > place; --i) {
      index[i] = index[i - 1];
    }
    index[place] = {id, static_cast<std::uint32_t>(at)};
    ++count;
  }
  if (count == 0) {
    return reloco::unexpected(reloco::error::not_found);
  }
  return deferred_messages(text, index.first(count));
}

MICROFMT_API reloco::result<void> deferred_messages::read(const deferred_frame &frame,
                                                          deferred_record &out) const noexcept {
  namespace d = detail::deferred;
  d::payload_reader in{frame.payload};
  (void)in.bytes(1);
  const auto id = static_cast<std::uint32_t>(in.bytes(4));
  out.microseconds = in.uleb();
  const std::size_t place = d::lower_bound(index_, id);
  if (!in.ok || place == index_.size() || index_[place].id != id) {
    return reloco::unexpected(in.ok ? reloco::error::not_found : reloco::error::bad_message);
  }
  microfmt::string_view kinds;
  if (!d::read_entry(file_, index_[place].at, kinds, out)) {
    return reloco::unexpected(reloco::error::bad_message);
  }
  out.count = kinds.size();
  if (!d::read_arguments(kinds, in, out)) {
    return reloco::unexpected(reloco::error::bad_message);
  }
  return {};
}

MICROFMT_API bool deferred_stream::add(char c) noexcept {
  if (c == '\0') {
    return used_ != 0;
  }
  if (used_ <= buffer_.size()) {
    if (used_ < buffer_.size()) {
      buffer_[used_] = c;
    }
    ++used_; // one more than fits: too long
  }
  return false;
}

MICROFMT_API bool deferred_stream::finish(deferred_frame &f) noexcept {
  const std::size_t size = used_;
  used_ = 0;
  // COBS back, in place: the first byte says where the next zero was, and so on.
  std::size_t at = 0;
  while (size <= buffer_.size() && at < size) {
    const std::size_t distance = static_cast<unsigned char>(buffer_[at]);
    buffer_[at] = '\0';
    at += distance;
  }
  constexpr std::size_t least = 1 + 1 + 4 + 1 + 2;
  if (at != size || size < least) {
    ++damaged_;
    return false;
  }
  const std::uint16_t sum = reloco::crc16_ccitt_false().update(buffer_.as_span().subspan(1, size - 3)).value();
  const auto sent =
      detail::deferred::payload_reader{
          microfmt::string_view(microfmt::span<const char>(buffer_.as_span().subspan(size - 2, 2)))}
          .bytes(2);
  if (sum != sent) {
    ++damaged_;
    return false;
  }
  const auto sequence = static_cast<std::uint8_t>(buffer_[1]);
  f.missing = started_ ? static_cast<std::uint8_t>(sequence - next_) : std::uint8_t{0};
  started_ = true;
  next_ = static_cast<std::uint8_t>(sequence + 1U);
  f.payload = microfmt::string_view(microfmt::span<const char>(buffer_.as_span().subspan(1, size - 3)));
  return true;
}

} // namespace microfmt::log

namespace microfmt {

MICROFMT_API void formatter<log::deferred_record>::format(const log::deferred_record &r,
                                                          const sink &out) const noexcept {
  if (whole_line) {
    const std::size_t slash = r.file.rfind('/');
    microfmt::format_to(out, "[{}.{:06}] [{}] {}:{}: ", r.microseconds / 1000000U, r.microseconds % 1000000U,
                        log::to_string_view(r.severity),
                        slash == microfmt::string_view::npos ? r.file : r.file.substr(slash + 1), r.line);
  }
  std::size_t automatic = 0;
  const microfmt::string_view s = r.format;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if ((s[i] == '{' || s[i] == '}') && i + 1 < s.size() && s[i + 1] == s[i]) {
      out.put(s[i++]);
      continue;
    }
    const std::size_t end = s[i] == '{' ? s.find('}', i) : microfmt::string_view::npos;
    if (end == microfmt::string_view::npos) {
      out.put(s[i]);
      continue;
    }
    log::detail::deferred::print_placeholder(r, s.substr(i + 1, end - i - 1), automatic, out);
    i = end;
  }
}

} // namespace microfmt
