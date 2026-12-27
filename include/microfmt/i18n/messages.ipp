// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file messages.ipp @brief Out-of-line bodies for messages.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::i18n {

MICROFMT_API reloco::result<mo_file>
mo_file::open(microfmt::span<const std::byte> bytes RELOCO_LIFETIMEBOUND) noexcept {
  mo_file f(microfmt::string_view::from_bytes(bytes));
  if (bytes.size() < 28) {
    return reloco::unexpected(reloco::error::bad_message);
  }
  const std::uint32_t magic = f.u32(0);
  f.swapped_ = magic == 0xDE120495U;
  if ((magic != 0x950412DEU && !f.swapped_) || f.u32(4) >> 16U > 1) {
    return reloco::unexpected(reloco::error::bad_message);
  }
  f.count_ = f.u32(8);
  f.sources_ = f.u32(12);
  f.translations_ = f.u32(16);
  const std::size_t room = bytes.size() / 8;
  if (f.count_ > room || f.sources_ > bytes.size() - std::size_t{f.count_} * 8 ||
      f.translations_ > bytes.size() - std::size_t{f.count_} * 8) {
    return reloco::unexpected(reloco::error::bad_message);
  }
  f.rule_ = plural_rule_for(f.header("Language"));
  return f;
}

MICROFMT_API microfmt::string_view mo_file::header(microfmt::string_view name) const noexcept {
  microfmt::string_view rest = find(microfmt::string_view(), 0).value_or(microfmt::string_view());
  while (!rest.empty()) {
    const std::size_t end = rest.find('\n');
    const microfmt::string_view line = rest.substr(0, end);
    rest = end == microfmt::string_view::npos ? microfmt::string_view() : rest.substr(end + 1);
    if (line.size() > name.size() && line.starts_with(name) && line[name.size()] == ':') {
      microfmt::string_view value = line.substr(name.size() + 1);
      while (!value.empty() && value.front() == ' ') {
        value.remove_prefix(1);
      }
      return value;
    }
  }
  return {};
}

MICROFMT_API reloco::optional<microfmt::string_view> mo_file::find(microfmt::string_view source,
                                                                   unsigned form) const noexcept {
  std::uint32_t low = 0;
  std::uint32_t high = count_;
  while (low < high) {
    const std::uint32_t mid = low + (high - low) / 2;
    const microfmt::string_view key = until_nul(text(sources_, mid)); // a plural follows after a zero
    if (key == source) {
      microfmt::string_view forms = text(translations_, mid);
      for (; form != 0; --form) {
        const std::size_t end = forms.find('\0');
        if (end == microfmt::string_view::npos) {
          return {};
        }
        forms = forms.substr(end + 1);
      }
      forms = until_nul(forms);
      return forms.empty() ? reloco::optional<microfmt::string_view>() : forms;
    }
    if (less(key, source)) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return {};
}

MICROFMT_API std::uint32_t mo_file::u32(std::size_t at) const noexcept {
  std::uint32_t v = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    v |= std::uint32_t{static_cast<unsigned char>(bytes_[at + i])} << (8U * (swapped_ ? 3 - i : i));
  }
  return v;
}

MICROFMT_API microfmt::string_view mo_file::text(std::uint32_t table, std::uint32_t i) const noexcept {
  const std::size_t at = std::size_t{table} + std::size_t{i} * 8;
  const std::size_t size = u32(at);
  const std::size_t from = u32(at + 4);
  return from <= bytes_.size() && size <= bytes_.size() - from ? bytes_.substr(from, size) : microfmt::string_view();
}

MICROFMT_API bool mo_file::less(microfmt::string_view a, microfmt::string_view b) noexcept {
  for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
    if (a[i] != b[i]) {
      return static_cast<unsigned char>(a[i]) < static_cast<unsigned char>(b[i]);
    }
  }
  return a.size() < b.size();
}

} // namespace microfmt::i18n
