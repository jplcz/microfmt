// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file source_locator.ipp @brief The DWARF reader behind source_locator (see source_locator.hpp). Included from that
 * header, guarded on MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

#include <reloco/array.hpp>
#include <reloco/byte_cursor.hpp>

namespace microfmt {

namespace detail::dwarf {

/** @brief Reads one section; after a read beyond its end everything is 0 and `ok()` false. */
class RELOCO_POINTER cursor {
public:
  cursor(microfmt::span<const std::byte> bytes RELOCO_LIFETIMEBOUND, bool big, std::uint64_t at = 0) noexcept
      : in_(bytes), big_(big) {
    seek(at);
  }
  template <typename T> [[nodiscard]] T read() noexcept {
    const auto r = big_ ? in_.try_read_be<T>() : in_.try_read_le<T>();
    ok_ = ok_ && r.has_value();
    return ok_ ? *r : T{};
  }
  [[nodiscard]] std::uint8_t u8() noexcept { return read<std::uint8_t>(); }
  [[nodiscard]] std::uint16_t u16() noexcept { return read<std::uint16_t>(); }
  [[nodiscard]] std::uint32_t u32() noexcept { return read<std::uint32_t>(); }
  [[nodiscard]] std::uint64_t u64() noexcept { return read<std::uint64_t>(); }
  [[nodiscard]] std::uint64_t sized(std::size_t bytes) noexcept {
    switch (bytes) {
    case 1:
      return u8();
    case 2:
      return u16();
    case 3: {
      const std::uint32_t a = u8();
      const std::uint32_t b = u8();
      const std::uint32_t c = u8();
      return big_ ? a << 16U | b << 8U | c : c << 16U | b << 8U | a;
    }
    case 4:
      return u32();
    case 8:
      return u64();
    default:
      ok_ = false;
      return 0;
    }
  }
  [[nodiscard]] std::uint64_t uleb() noexcept {
    std::uint64_t v = 0;
    for (unsigned shift = 0; ok_; shift += 7) {
      const std::uint8_t b = u8();
      if (shift < 64) {
        v |= std::uint64_t{b & 0x7FU} << shift;
      }
      if ((b & 0x80U) == 0) {
        break;
      }
    }
    return v;
  }
  [[nodiscard]] std::int64_t sleb() noexcept {
    std::uint64_t v = 0;
    for (unsigned shift = 0; ok_;) {
      const std::uint8_t b = u8();
      if (shift < 64) {
        v |= std::uint64_t{b & 0x7FU} << shift;
      }
      shift += 7;
      if ((b & 0x80U) == 0) {
        if (shift < 64 && (b & 0x40U) != 0) {
          v |= ~std::uint64_t{0} << shift;
        }
        break;
      }
    }
    return static_cast<std::int64_t>(v);
  }
  [[nodiscard]] microfmt::string_view text() noexcept {
    const microfmt::string_view rest = microfmt::string_view::from_bytes(tail());
    const std::size_t end = rest.find('\0');
    if (end == microfmt::string_view::npos) {
      ok_ = false;
      return {};
    }
    skip(end + 1);
    return rest.substr(0, end);
  }
  /** @brief The length at the start of a unit, which also tells the size of offsets. */
  [[nodiscard]] std::uint64_t unit_length(bool &wide) noexcept {
    const std::uint32_t n = u32();
    wide = n == 0xFFFFFFFFU;
    return wide ? u64() : n;
  }
  [[nodiscard]] std::uint64_t offset(bool wide) noexcept { return wide ? u64() : u32(); }

  void skip(std::uint64_t n) noexcept {
    ok_ = ok_ && n <= in_.remaining() && in_.try_skip(static_cast<std::size_t>(n));
  }
  void seek(std::uint64_t at) noexcept {
    ok_ = at <= in_.size() && in_.try_seek(static_cast<std::size_t>(at)).has_value();
  }
  [[nodiscard]] std::uint64_t at() const noexcept { return in_.position(); }
  [[nodiscard]] bool ok() const noexcept { return ok_; }
  [[nodiscard]] bool done() const noexcept { return !ok_ || in_.remaining() == 0; }

private:
  [[nodiscard]] microfmt::span<const std::byte> tail() const noexcept {
    const auto r = in_.try_peek_bytes(in_.remaining());
    return ok_ && r ? *r : microfmt::span<const std::byte>();
  }
  reloco::byte_reader in_;
  bool big_;
  bool ok_{true};
};

/** @brief What was read for an attribute. A text is where it is in its section; what needs a base of the unit is kept
 * as an index. Small, as entries are on the stack. */
struct value {
  enum class kind : std::uint8_t {
    none,
    number,
    text_in_info,
    text_in_str,
    text_in_line_str,
    text_in_line,
    text_index,
    address,
    address_index,
    reference,
    far_reference,
    list_index
  };
  std::uint64_t number{0};
  kind what{kind::none};
};

/** @brief The attributes of an entry that matter here. */
struct entry {
  std::uint64_t tag{0};
  value name{};
  value linkage_name{};
  value low{};
  value high{};
  value ranges{};
  std::uint64_t origin{0}; ///< Where in `.debug_info` the entry is that has the name; 0 for none.
  std::uint64_t sibling{0};
  std::uint32_t call_file{0};
  std::uint32_t call_line{0};
  std::uint32_t call_column{0};
  bool children{false};
};

/** @brief What the size of a value depends on. */
struct value_sizes {
  std::uint16_t version{0};
  std::uint8_t address_size{0};
  bool wide{false};
  bool in_line_table{false};
};

struct unit : value_sizes {
  std::uint64_t begin{0};
  std::uint64_t entries{0};
  std::uint64_t end{0};
  std::uint64_t abbreviations{0};
  bool usable{false};
  // From its first entry.
  std::uint64_t low{0};
  std::uint64_t address_base{0};
  std::uint64_t text_base{0};
  std::uint64_t ranges_base{0};
  std::uint64_t lines{0}; ///< In `.debug_line`.
  bool has_lines{false};
};

/** @brief A row of the line table. */
struct line_row {
  std::uint64_t address{0};
  std::uint64_t file{1};
  std::uint32_t line{1};
  std::uint32_t column{0};
};
struct line_header {
  std::uint64_t end{0};
  std::uint64_t program{0};
  std::uint64_t tables{0}; ///< Of directories and files.
  std::uint64_t opcode_lengths{0};
  std::uint16_t version{0};
  std::uint8_t minimum_length{1};
  std::int8_t line_base{0};
  std::uint8_t line_range{1};
  std::uint8_t opcode_base{1};
  bool wide{false};
  bool usable{false};
};

using sections = source_locator::sections;

// ---- ELF ---
struct RELOCO_POINTER elf_section {
  std::uint64_t name{0};
  microfmt::span<const std::byte> bytes{};
};
[[nodiscard]] inline elf_section section_at(microfmt::span<const std::byte> elf RELOCO_LIFETIMEBOUND, bool big,
                                            bool wide, std::uint64_t at) noexcept {
  cursor in(elf, big, at);
  elf_section s;
  s.name = in.u32();
  const std::uint32_t type = in.u32();
  const std::uint64_t flags = in.sized(wide ? 8 : 4);
  in.skip(wide ? 8 : 4);
  const std::uint64_t from = in.sized(wide ? 8 : 4);
  const std::uint64_t size = in.sized(wide ? 8 : 4);
  constexpr std::uint64_t compressed = 0x800;
  if (in.ok() && type != 8 && (flags & compressed) == 0 && from <= elf.size() && size <= elf.size() - from) {
    s.bytes = elf.subspan(static_cast<std::size_t>(from), static_cast<std::size_t>(size));
  }
  return s;
}
inline void keep(sections &s, microfmt::string_view name,
                 microfmt::span<const std::byte> bytes RELOCO_LIFETIME_CAPTURE_BY(s)) noexcept {
  if (!name.starts_with(".debug_")) {
    return;
  }
  name.remove_prefix(7);
  if (name == "line") {
    s.line = bytes;
  } else if (name == "line_str") {
    s.line_str = bytes;
  } else if (name == "info") {
    s.info = bytes;
  } else if (name == "abbrev") {
    s.abbrev = bytes;
  } else if (name == "str") {
    s.str = bytes;
  } else if (name == "str_offsets") {
    s.str_offsets = bytes;
  } else if (name == "addr") {
    s.addr = bytes;
  } else if (name == "ranges") {
    s.ranges = bytes;
  } else if (name == "rnglists") {
    s.rnglists = bytes;
  }
}

/** @brief Looks up one address. */
class RELOCO_POINTER reader {
public:
  explicit reader(const sections &s RELOCO_LIFETIMEBOUND) noexcept : s_(s) {}

  [[nodiscard]] microfmt::span<const source_frame>
  frames(std::uint64_t address, microfmt::span<source_frame> out RELOCO_LIFETIMEBOUND) const noexcept {
    if (out.empty()) {
      return {};
    }
    for (source_frame &f : out) {
      f = source_frame();
    }
    bool have_lines = false;
    std::size_t count = functions(address, out, have_lines);
    if (!have_lines && place(address, out[0])) {
      count = count == 0 ? 1 : count;
    }
    return out.first(count);
  }

private:
  /** @brief By the units with functions. */
  MICROFMT_NOINLINE std::size_t functions(std::uint64_t address, microfmt::span<source_frame> out,
                                          bool &have_lines) const noexcept {
    unit u;
    std::size_t count = 0;
    for (std::uint64_t at = 0; at < s_.info.size() && count == 0;) {
      read_unit(at, u);
      if (u.end <= at) {
        break;
      }
      at = u.end;
      if (u.usable && prepare(u, address)) {
        count = collect(u, address, out);
        have_lines = count != 0 && u.has_lines && find_row(u.lines, address, out[0]);
      }
    }
    return count;
  }
  /** @brief By all line tables. */
  MICROFMT_NOINLINE bool place(std::uint64_t address, source_frame &f) const noexcept {
    for (std::uint64_t at = 0; at < s_.line.size();) {
      std::uint64_t next = 0;
      if (find_row(at, address, f, &next)) {
        return true;
      }
      if (next <= at) {
        break;
      }
      at = next;
    }
    return false;
  }

  [[nodiscard]] cursor in(microfmt::span<const std::byte> section RELOCO_LIFETIMEBOUND,
                          std::uint64_t at) const noexcept {
    return cursor(section, s_.big_endian, at);
  }
  [[nodiscard]] microfmt::string_view text_at(microfmt::span<const std::byte> section RELOCO_LIFETIMEBOUND,
                                              std::uint64_t at) const noexcept {
    return in(section, at).text();
  }

  // ---- .debug_info ---
  MICROFMT_NOINLINE void read_unit(std::uint64_t at, unit &u) const noexcept {
    u = unit();
    cursor c = in(s_.info, at);
    u.begin = at;
    const std::uint64_t length = c.unit_length(u.wide);
    if (!c.ok() || length > s_.info.size() - c.at()) {
      return;
    }
    u.end = c.at() + length;
    u.version = c.u16();
    std::uint8_t type = 1;
    if (u.version >= 5) {
      type = c.u8();
      u.address_size = c.u8();
      u.abbreviations = c.offset(u.wide);
      if (type == 4 || type == 5) {
        c.skip(8);
      }
    } else {
      u.abbreviations = c.offset(u.wide);
      u.address_size = c.u8();
    }
    u.entries = c.at();
    u.usable = c.ok() && u.version >= 2 && u.version <= 5 && (type == 1 || type == 3);
  }

  /** @brief Reads the first entry of @p u. @return Whether the unit may have code for @p address. */
  MICROFMT_NOINLINE bool prepare(unit &u, std::uint64_t address) const noexcept {
    entry e;
    std::uint64_t at = u.entries;
    if (!read_entry(u, at, e) || e.tag == 0) {
      return false;
    }
    u.low = address_of(u, e.low);
    if (e.low.what == value::kind::none && e.ranges.what == value::kind::none) {
      return true; // it does not say
    }
    return covers(u, e, address);
  }

  MICROFMT_NOINLINE std::size_t collect(unit &u, std::uint64_t address,
                                        microfmt::span<source_frame> out) const noexcept {
    // Entries come before those inside them, so the matching ones are met from the outermost inwards. out[0] is always
    // the innermost so far. Each inlined one says where it was called, which is the place in the function around it.
    std::size_t count = 0;
    std::uint64_t at = u.entries;
    while (at < u.end) {
      entry e;
      if (!read_entry(u, at, e)) {
        break;
      }
      constexpr std::uint64_t subprogram = 0x2E;
      constexpr std::uint64_t inlined = 0x1D;
      if (e.tag != subprogram && e.tag != inlined) {
        continue;
      }
      if (!covers(u, e, address)) {
        // A function without this address has nothing to say about it.
        if (e.children && e.sibling > at && e.sibling <= u.end) {
          at = e.sibling;
        }
        continue;
      }
      add(u, e, e.tag == inlined, count, out);
    }
    return count;
  }

  MICROFMT_NOINLINE void add(const unit &u, const entry &e, bool is_inlined, std::size_t &count,
                             microfmt::span<source_frame> out) const noexcept {
    if (!is_inlined) {
      count = 0;
    }
    if (count == out.size()) {
      --count; // the outermost goes
    }
    for (std::size_t i = count; i != 0; --i) {
      out[i] = out[i - 1];
    }
    out[0] = source_frame();
    out[0].inlined = is_inlined;
    name_entry(u, e, out[0]);
    if (is_inlined && count != 0) {
      out[1].line = e.call_line;
      out[1].column = e.call_column;
      if (u.has_lines) {
        name_file(u.lines, e.call_file, out[1]);
      }
    }
    ++count;
  }

  /** @brief The name of an entry, which may be with the one it is an instance of. */
  MICROFMT_NOINLINE void name_entry(const unit &home, const entry &e, source_frame &f) const noexcept {
    f.function = text_of(home, e.name);
    f.linkage_name = text_of(home, e.linkage_name);
    std::uint64_t at = e.origin;
    unit u = home;
    for (int hops = 0; hops < 4 && at != 0 && f.function.empty(); ++hops) {
      at = follow(u, at, f);
    }
  }
  MICROFMT_NOINLINE std::uint64_t follow(unit &u, std::uint64_t at, source_frame &f) const noexcept {
    if (at < u.begin || at >= u.end) { // in another unit
      std::uint64_t from = 0;
      do {
        read_unit(from, u);
        if (u.end <= from) {
          return 0;
        }
        from = u.end;
      } while (at >= u.end);
      if (!u.usable) {
        return 0;
      }
      (void)prepare(u, 0); // for its bases
    }
    entry e;
    if (!read_entry(u, at, e)) {
      return 0;
    }
    f.function = text_of(u, e.name);
    if (f.linkage_name.empty()) {
      f.linkage_name = text_of(u, e.linkage_name);
    }
    return e.origin;
  }

  /** @brief Reads the entry at @p at and moves on to the next. The end of a list of children has the tag 0. */
  MICROFMT_NOINLINE bool read_entry(unit &u, std::uint64_t &at, entry &e) const noexcept {
    e = entry();
    cursor c = in(s_.info, at);
    const std::uint64_t code = c.uleb();
    if (!c.ok()) {
      return false;
    }
    if (code == 0) {
      at = c.at();
      return true;
    }
    cursor a = in(s_.abbrev, u.abbreviations);
    if (!find_abbreviation(a, code)) {
      return false;
    }
    e.tag = a.uleb();
    e.children = a.u8() != 0;
    for (;;) {
      const std::uint64_t attribute = a.uleb();
      const std::uint64_t form = a.uleb();
      constexpr std::uint64_t implicit_const = 0x21;
      value v;
      if (form == implicit_const) {
        v.number = static_cast<std::uint64_t>(a.sleb());
        v.what = value::kind::number;
      }
      if (!a.ok() || (attribute == 0 && form == 0)) {
        break;
      }
      if (form != implicit_const && !read_form(u, c, form, v)) {
        return false;
      }
      store(u, e, attribute, v);
    }
    at = c.at();
    return a.ok() && c.ok() && at <= u.end;
  }
  [[nodiscard]] MICROFMT_NOINLINE static bool find_abbreviation(cursor &a, std::uint64_t code) noexcept {
    for (;;) {
      const std::uint64_t one = a.uleb();
      if (!a.ok() || one == 0) {
        return false;
      }
      if (one == code) {
        return true;
      }
      (void)a.uleb();
      a.skip(1);
      for (;;) {
        const std::uint64_t attribute = a.uleb();
        const std::uint64_t form = a.uleb();
        if (form == 0x21) {
          (void)a.sleb();
        }
        if (!a.ok() || (attribute == 0 && form == 0)) {
          break;
        }
      }
    }
  }
  static void store(unit &u, entry &e, std::uint64_t attribute, const value &v) noexcept {
    switch (attribute) {
    case 0x01:
      e.sibling = u.begin + v.number;
      break;
    case 0x03:
      e.name = v;
      break;
    case 0x6E:
    case 0x2007: // before DWARF 4
      e.linkage_name = v;
      break;
    case 0x10:
      u.lines = v.number;
      u.has_lines = true;
      break;
    case 0x11:
      e.low = v;
      break;
    case 0x12:
      e.high = v;
      break;
    case 0x55:
      e.ranges = v;
      break;
    case 0x31:
    case 0x47:
      e.origin = v.what == value::kind::reference       ? u.begin + v.number
                 : v.what == value::kind::far_reference ? v.number
                                                        : 0;
      break;
    case 0x57:
      e.call_column = static_cast<std::uint32_t>(v.number);
      break;
    case 0x58:
      e.call_file = static_cast<std::uint32_t>(v.number);
      break;
    case 0x59:
      e.call_line = static_cast<std::uint32_t>(v.number);
      break;
    case 0x72:
      u.text_base = v.number;
      break;
    case 0x73:
      u.address_base = v.number;
      break;
    case 0x74:
      u.ranges_base = v.number;
      break;
    default:
      break;
    }
  }

  /** @brief Reads a value of form @p form, or steps over it. */
  MICROFMT_NOINLINE bool read_form(const value_sizes &u, cursor &c, std::uint64_t form, value &v) const noexcept {
    using kind = value::kind;
    if (form == 0x16) { // the form is in the data
      form = c.uleb();
    }
    v.what = kind::number;
    switch (form) {
    case 0x01: // addr
      v.what = kind::address;
      v.number = c.sized(u.address_size);
      break;
    case 0x03: { // block2
      const std::uint64_t size = c.u16();
      c.skip(size);
      break;
    }
    case 0x04: { // block4
      const std::uint64_t size = c.u32();
      c.skip(size);
      break;
    }
    case 0x09:   // block
    case 0x18: { // exprloc
      const std::uint64_t size = c.uleb();
      c.skip(size);
      break;
    }
    case 0x0A: { // block1
      const std::uint64_t size = c.u8();
      c.skip(size);
      break;
    }
    case 0x0B: // data1
    case 0x0C: // flag
      v.number = c.u8();
      break;
    case 0x05:
      v.number = c.u16();
      break;
    case 0x06:
      v.number = c.u32();
      break;
    case 0x07:
    case 0x20: // ref_sig8
    case 0x24: // ref_sup8
      v.number = c.u64();
      break;
    case 0x1E: // data16
      c.skip(16);
      break;
    case 0x0D:
      v.number = static_cast<std::uint64_t>(c.sleb());
      break;
    case 0x0F:
    case 0x22: // loclistx
      v.number = c.uleb();
      break;
    case 0x23: // rnglistx
      v.what = kind::list_index;
      v.number = c.uleb();
      break;
    case 0x08: // string
      v.what = u.in_line_table ? kind::text_in_line : kind::text_in_info;
      v.number = c.at();
      (void)c.text();
      break;
    case 0x0E: // strp
      v.what = kind::text_in_str;
      v.number = c.offset(u.wide);
      break;
    case 0x1F: // line_strp
      v.what = kind::text_in_line_str;
      v.number = c.offset(u.wide);
      break;
    case 0x17:   // sec_offset
    case 0x1D:   // strp_sup
    case 0x1F20: // GNU_ref_alt
    case 0x1F21: // GNU_strp_alt
      v.number = c.offset(u.wide);
      break;
    case 0x10: // ref_addr
      v.what = kind::far_reference;
      v.number = u.version == 2 ? c.sized(u.address_size) : c.offset(u.wide);
      break;
    case 0x11:
    case 0x12:
    case 0x13:
    case 0x14:
      v.what = kind::reference;
      v.number = c.sized(std::size_t{1} << (form - 0x11));
      break;
    case 0x15: // ref_udata
      v.what = kind::reference;
      v.number = c.uleb();
      break;
    case 0x1C: // ref_sup4
      v.number = c.u32();
      break;
    case 0x19: // flag_present
      v.number = 1;
      break;
    case 0x1A:   // strx
    case 0x1F02: // GNU_str_index
      v.what = kind::text_index;
      v.number = c.uleb();
      break;
    case 0x25:
    case 0x26:
    case 0x27:
    case 0x28:
      v.what = kind::text_index;
      v.number = c.sized(static_cast<std::size_t>(form - 0x24));
      break;
    case 0x1B:   // addrx
    case 0x1F01: // GNU_addr_index
      v.what = kind::address_index;
      v.number = c.uleb();
      break;
    case 0x29:
    case 0x2A:
    case 0x2B:
    case 0x2C:
      v.what = kind::address_index;
      v.number = c.sized(static_cast<std::size_t>(form - 0x28));
      break;
    default:
      return false; // its size is not known
    }
    return c.ok();
  }

  [[nodiscard]] microfmt::string_view text_of(const unit &u, const value &v) const noexcept {
    if (v.what == value::kind::text_index) {
      return v.number < s_.str_offsets.size()
                 ? text_at(s_.str, in(s_.str_offsets, u.text_base + v.number * (u.wide ? 8U : 4U)).offset(u.wide))
                 : microfmt::string_view();
    }
    return text_of(v);
  }
  MICROFMT_NOINLINE microfmt::string_view text_of(const value &v) const noexcept {
    switch (v.what) {
    case value::kind::text_in_info:
      return text_at(s_.info, v.number);
    case value::kind::text_in_str:
      return text_at(s_.str, v.number);
    case value::kind::text_in_line_str:
      return text_at(s_.line_str, v.number);
    case value::kind::text_in_line:
      return text_at(s_.line, v.number);
    default:
      return {};
    }
  }
  [[nodiscard]] MICROFMT_NOINLINE std::uint64_t address_at(const unit &u, std::uint64_t index) const noexcept {
    return index < s_.addr.size() ? in(s_.addr, u.address_base + index * u.address_size).sized(u.address_size) : 0;
  }
  [[nodiscard]] std::uint64_t address_of(const unit &u, const value &v) const noexcept {
    return v.what == value::kind::address_index ? address_at(u, v.number) : v.number;
  }

  [[nodiscard]] MICROFMT_NOINLINE bool covers(const unit &u, const entry &e, std::uint64_t address) const noexcept {
    if (e.ranges.what != value::kind::none) {
      return u.version >= 5 ? in_range_list(u, e.ranges, address) : in_old_ranges(u, e.ranges.number, address);
    }
    if (e.low.what == value::kind::none || e.high.what == value::kind::none) {
      return false;
    }
    const std::uint64_t low = address_of(u, e.low);
    const bool is_address = e.high.what == value::kind::address || e.high.what == value::kind::address_index;
    const std::uint64_t size = is_address ? address_of(u, e.high) - low : e.high.number;
    return address >= low && address - low < size;
  }
  [[nodiscard]] MICROFMT_NOINLINE bool in_old_ranges(const unit &u, std::uint64_t at,
                                                     std::uint64_t address) const noexcept {
    cursor c = in(s_.ranges, at);
    const std::uint64_t most = u.address_size == 8 ? ~std::uint64_t{0} : 0xFFFFFFFFU;
    std::uint64_t base = u.low;
    while (c.ok()) {
      const std::uint64_t low = c.sized(u.address_size);
      const std::uint64_t high = c.sized(u.address_size);
      if (low == 0 && high == 0) {
        break;
      }
      if (low == most) {
        base = high;
      } else if (address >= base && address - base >= low && address - base < high) {
        return true;
      }
    }
    return false;
  }
  MICROFMT_NOINLINE bool in_range_list(const unit &u, const value &list, std::uint64_t address) const noexcept {
    std::uint64_t at = list.number;
    if (list.what == value::kind::list_index) {
      if (at >= s_.rnglists.size()) {
        return false;
      }
      at = u.ranges_base + in(s_.rnglists, u.ranges_base + at * (u.wide ? 8U : 4U)).offset(u.wide);
    }
    cursor c = in(s_.rnglists, at);
    std::uint64_t base = u.low;
    while (c.ok()) {
      std::uint64_t low = 0;
      std::uint64_t high = 0;
      switch (c.u8()) {
      case 0:
        return false;
      case 1:
        base = address_at(u, c.uleb());
        continue;
      case 2:
        low = address_at(u, c.uleb());
        high = address_at(u, c.uleb());
        break;
      case 3:
        low = address_at(u, c.uleb());
        high = low + c.uleb();
        break;
      case 4:
        low = base + c.uleb();
        high = base + c.uleb();
        break;
      case 5:
        base = c.sized(u.address_size);
        continue;
      case 6:
        low = c.sized(u.address_size);
        high = c.sized(u.address_size);
        break;
      case 7:
        low = c.sized(u.address_size);
        high = low + c.uleb();
        break;
      default:
        return false;
      }
      if (c.ok() && address >= low && address < high) {
        return true;
      }
    }
    return false;
  }

  // ---- .debug_line ---
  using line_header = detail::dwarf::line_header;
  using line_row = detail::dwarf::line_row;

  MICROFMT_NOINLINE void read_line_header(std::uint64_t at, line_header &h) const noexcept {
    h = line_header();
    cursor c = in(s_.line, at);
    const std::uint64_t length = c.unit_length(h.wide);
    if (!c.ok() || length > s_.line.size() - c.at()) {
      return;
    }
    h.end = c.at() + length;
    h.version = c.u16();
    if (h.version >= 5) {
      c.skip(2);
    }
    const std::uint64_t header = c.offset(h.wide);
    h.program = c.at() + header;
    h.minimum_length = c.u8();
    if (h.version >= 4) {
      c.skip(1);
    }
    c.skip(1);
    h.line_base = static_cast<std::int8_t>(c.u8());
    h.line_range = c.u8();
    h.opcode_base = c.u8();
    h.opcode_lengths = c.at();
    c.skip(h.opcode_base == 0 ? 0U : h.opcode_base - 1U);
    h.tables = c.at();
    h.usable = c.ok() && h.version >= 2 && h.version <= 5 && h.line_range != 0 && h.program <= h.end;
  }

  /** @brief Looks for the address in the table at @p at. @param next Gets where the next table is. */
  MICROFMT_NOINLINE bool find_row(std::uint64_t at, std::uint64_t address, source_frame &f,
                                  std::uint64_t *next = nullptr) const noexcept {
    line_header h;
    read_line_header(at, h);
    RELOCO_UNSAFE("null, or the caller's local") {
      if (next != nullptr) {
        *next = h.end;
      }
    }
    line_row row;
    if (!h.usable || !run(h, address, row)) {
      return false;
    }
    f.line = row.line;
    f.column = row.column;
    name_file_of(h, row.file, f);
    return true;
  }

  /** @brief Runs the program of a table until a row covers @p address. */
  MICROFMT_NOINLINE bool run(const line_header &h, std::uint64_t address, line_row &found) const noexcept {
    cursor c = in(s_.line, h.program);
    line_row now;
    line_row before;
    bool in_sequence = false;
    std::uint64_t start = 0;
    bool have = false; // from code that was thrown away and is at 0 now, unless nothing better comes
    while (c.ok() && c.at() < h.end) {
      const std::uint8_t op = c.u8();
      bool emit = false;
      bool ends = false;
      if (op >= h.opcode_base) {
        const unsigned adjusted = static_cast<unsigned>(op) - h.opcode_base;
        now.address += std::uint64_t{adjusted / h.line_range} * h.minimum_length;
        now.line += static_cast<std::uint32_t>(h.line_base + static_cast<int>(adjusted % h.line_range));
        emit = true;
      } else if (op == 0) {
        const std::uint64_t length = c.uleb();
        const std::uint64_t after = c.at() + length;
        const std::uint8_t extended = length == 0 ? std::uint8_t{0} : c.u8();
        if (extended == 1) {
          emit = ends = true;
        } else if (extended == 2) {
          now.address = c.sized(static_cast<std::size_t>(length - 1));
        }
        c.seek(after);
      } else {
        switch (op) {
        case 1:
          emit = true;
          break;
        case 2:
          now.address += c.uleb() * h.minimum_length;
          break;
        case 3:
          now.line += static_cast<std::uint32_t>(c.sleb());
          break;
        case 4:
          now.file = c.uleb();
          break;
        case 5:
          now.column = static_cast<std::uint32_t>(c.uleb());
          break;
        case 8:
          now.address += std::uint64_t{(255U - h.opcode_base) / h.line_range} * h.minimum_length;
          break;
        case 9:
          now.address += c.u16();
          break;
        case 6:
        case 7:
        case 10:
        case 11:
          break;
        default:
          skip_operands(c, h, op);
          break;
        }
      }
      if (!emit) {
        continue;
      }
      if (!in_sequence) {
        start = now.address;
      } else if (address >= before.address && address < now.address) {
        found = before;
        have = true;
        if (start != 0) {
          return true;
        }
      }
      before = now;
      in_sequence = !ends;
      if (ends) {
        now = line_row();
      }
    }
    return have;
  }
  MICROFMT_NOINLINE void skip_operands(cursor &c, const line_header &h, std::uint8_t op) const noexcept {
    for (std::uint8_t n = in(s_.line, h.opcode_lengths + op - 1U).u8(); n != 0; --n) {
      (void)c.uleb();
    }
  }

  MICROFMT_NOINLINE void name_file(std::uint64_t table, std::uint64_t file, source_frame &f) const noexcept {
    line_header h;
    read_line_header(table, h);
    if (h.usable) {
      name_file_of(h, file, f);
    }
  }
  /** @brief The name of the file number @p file, and of its directory. */
  MICROFMT_NOINLINE void name_file_of(const line_header &h, std::uint64_t file, source_frame &f) const noexcept {
    cursor c = in(s_.line, h.tables);
    if (h.version >= 5) {
      const std::uint64_t directories = c.at();
      (void)name_v5(h, c, ~std::uint64_t{0}, f.directory); // over the directories
      const std::uint64_t directory = name_v5(h, c, file, f.file);
      c.seek(directories);
      (void)name_v5(h, c, directory, f.directory);
      return;
    }
    const std::uint64_t directories = c.at();
    while (!c.text().empty()) {
    }
    std::uint64_t directory = 0;
    for (std::uint64_t i = 1; c.ok(); ++i) {
      const microfmt::string_view name = c.text();
      if (name.empty()) {
        break;
      }
      const std::uint64_t in_directory = c.uleb();
      (void)c.uleb();
      (void)c.uleb();
      if (i == file) {
        f.file = name;
        directory = in_directory;
        break;
      }
    }
    f.directory = {}; // 0 is where the compiler ran
    c.seek(directories);
    for (std::uint64_t i = 1; c.ok() && i <= directory; ++i) {
      const microfmt::string_view name = c.text();
      if (name.empty()) {
        break;
      }
      if (i == directory) {
        f.directory = name;
      }
    }
  }
  /** @brief Reads a table of version 5 to its end. @p name gets the name of number @p wanted, the result its directory.
   */
  MICROFMT_NOINLINE std::uint64_t name_v5(const line_header &h, cursor &c, std::uint64_t wanted,
                                          microfmt::string_view &name) const noexcept {
    const std::uint8_t columns = c.u8();
    const std::uint64_t formats = c.at();
    for (std::uint8_t i = 0; i < columns; ++i) {
      (void)c.uleb();
      (void)c.uleb();
    }
    const std::uint64_t count = c.uleb();
    const value_sizes sizes{h.version, 0, h.wide, true};
    std::uint64_t directory = 0;
    for (std::uint64_t i = 0; i < count && c.ok() && columns != 0; ++i) {
      cursor format = in(s_.line, formats);
      const std::uint64_t before = c.at();
      for (std::uint8_t k = 0; k < columns; ++k) {
        const std::uint64_t what = format.uleb();
        const std::uint64_t form = format.uleb();
        value v;
        if (!read_form(sizes, c, form, v)) {
          c.skip(~std::uint64_t{0});
          return 0;
        }
        if (i == wanted && what == 1) {
          name = text_of(v);
        } else if (i == wanted && what == 2) {
          directory = v.number;
        }
      }
      if (c.at() == before) {
        break; // entries without any bytes: made to keep us busy
      }
    }
    return directory;
  }

  const sections &s_;
};

} // namespace detail::dwarf

MICROFMT_API reloco::result<source_locator>
source_locator::open(microfmt::span<const std::byte> elf RELOCO_LIFETIMEBOUND) noexcept {
  using detail::dwarf::cursor;
  if (elf.size() < 52 || !microfmt::string_view::from_bytes(elf).starts_with("\x7F"
                                                                             "ELF")) {
    return reloco::unexpected(reloco::error::bad_message);
  }
  const bool wide = elf[4] == std::byte{2};
  sections s;
  s.big_endian = elf[5] == std::byte{2};
  cursor in(elf, s.big_endian, wide ? 40 : 32);
  const std::uint64_t table = in.sized(wide ? 8 : 4);
  in.seek(wide ? 58 : 46);
  const std::uint64_t size = in.u16();
  const std::uint64_t count = in.u16();
  const std::uint64_t names = in.u16();
  if (!in.ok() || size < (wide ? 64U : 40U) || table > elf.size()) {
    return reloco::unexpected(reloco::error::bad_message);
  }
  const microfmt::span<const std::byte> texts =
      detail::dwarf::section_at(elf, s.big_endian, wide, table + names * size).bytes;
  for (std::uint64_t i = 0; i < count; ++i) {
    const detail::dwarf::elf_section one = detail::dwarf::section_at(elf, s.big_endian, wide, table + i * size);
    cursor name(texts, s.big_endian, one.name);
    detail::dwarf::keep(s, name.text(), one.bytes);
  }
  if (s.line.empty()) {
    return reloco::unexpected(reloco::error::not_found);
  }
  return source_locator(s);
}

MICROFMT_API microfmt::span<const source_frame>
source_locator::frames(std::uint64_t address, microfmt::span<source_frame> out RELOCO_LIFETIMEBOUND) const noexcept {
  return detail::dwarf::reader(s_).frames(address, out);
}

MICROFMT_API void formatter<source_frame>::format(const source_frame &f, const sink &out) const noexcept {
  out.write(!f.function.empty() ? f.function : !f.linkage_name.empty() ? f.linkage_name : microfmt::string_view("??"));
  if (f.inlined) {
    out.write(" (inlined)");
  }
  if (f.file.empty()) {
    return;
  }
  out.write(" at ");
  if (directory && !f.directory.empty() && f.file.front() != '/') {
    out.write(f.directory);
    out.put('/');
  }
  out.write(f.file);
  if (f.line != 0) {
    microfmt::format_to(out, ":{}", f.line);
    if (f.column != 0) {
      microfmt::format_to(out, ":{}", f.column);
    }
  }
}

} // namespace microfmt
