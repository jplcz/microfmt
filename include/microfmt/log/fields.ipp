// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file fields.ipp @brief Out-of-line bodies for fields.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::log {

MICROFMT_API std::size_t scope_node::depth() const noexcept {
  std::size_t n = 1;
  for (auto s = parent_; s.has_value(); s = s.value().parent_) {
    ++n;
  }
  return n;
}

MICROFMT_API const scope_node &scope_node::at(std::size_t level) const noexcept RELOCO_LIFETIMEBOUND {
  reloco::optional_ref<const scope_node> s(*this);
  for (std::size_t up = depth() - 1 - level; up != 0; --up) {
    s = s.value().parent_;
  }
  return s.value();
}

} // namespace microfmt::log

namespace microfmt::log::detail {

MICROFMT_API void print_scopes(const scope_node &innermost, const sink &out) noexcept {
  const std::size_t depth = innermost.depth();
  for (std::size_t i = 0; i < depth; ++i) {
    const scope_node &s = innermost.at(i);
    if (i != 0) {
      out.put(':');
    }
    out.write(s.name());
    bool first = true;
    const auto one = [&out, &first](const field_ref &f) noexcept {
      out.put(first ? '{' : ' ');
      first = false;
      out.write(f.name());
      out.put('=');
      f.print(out);
    };
    s.visit(one);
    if (!first) {
      out.put('}');
    }
  }
}

} // namespace microfmt::log::detail
