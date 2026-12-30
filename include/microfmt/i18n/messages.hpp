// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file messages.hpp
 * @brief Messages in the user's language: the format string in the source is the key, its arguments are checked at
 * compile time as always, and the translation comes from a table in the program or from a gettext `.mo` file.
 *
 * @code
 * namespace i18n = microfmt::i18n;
 * constexpr reloco::array<i18n::message, 2> s_polish{{
 *     i18n::translated("Cannot open {}", "Nie można otworzyć {}"),
 *     i18n::translated_plural("{} file", "{} files", "{} plik", "{} pliki", "{} plików"),
 * }};
 * static_assert(i18n::all_fit(s_polish.as_span()));                  // the translations use the same arguments
 * const i18n::message_table polish(s_polish.as_span(), i18n::plural_rule_for("pl"));
 *
 * i18n::translate_to(out, polish, MICROFMT_STRING("Cannot open {}"), path);
 * i18n::translate_plural_to(out, polish, n, MICROFMT_PLURAL("{} file", "{} files"), n);   // 5 plików
 * @endcode
 *
 * With files, for instance one that was mapped or linked in:
 * @code
 * const auto polish = i18n::mo_file::open(bytes);                    // result<mo_file>
 * // xgettext --keyword=MICROFMT_STRING --keyword=MICROFMT_PLURAL:1,2 ... ; msgfmt pl.po -o pl.mo
 * @endcode
 *
 * A translation may put the arguments in another order (`{1} {0}`) and leave some out, but not use one that the source
 * does not have, or with another spec. `translate_to` checks that too, and prints the source text for a translation
 * that does not fit or is missing: a bad file cannot do harm. Nothing is allocated or copied.
 */

#include "../microfmt.hpp"

#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/error.hpp>
#include <reloco/expected.hpp>
#include <reloco/optional.hpp>

namespace microfmt::i18n {

// ---- plural forms -----------------------------------------------------------------------------------------------

/** @brief Which of a message's forms is for the number @p n, counted from 0 in the order gettext has them. */
using plural_rule = unsigned (*)(std::uint64_t n) noexcept;

/** @brief The most forms a language has. */
inline constexpr std::size_t max_plural_forms = 6;

namespace detail {

[[nodiscard]] constexpr bool within(std::uint64_t n, std::uint64_t low, std::uint64_t high) noexcept {
  return n >= low && n <= high;
}
[[nodiscard]] constexpr unsigned plural_germanic(std::uint64_t n) noexcept { return n == 1 ? 0 : 1; }
[[nodiscard]] constexpr unsigned plural_none(std::uint64_t) noexcept { return 0; }
[[nodiscard]] constexpr unsigned plural_french(std::uint64_t n) noexcept { return n > 1 ? 1 : 0; }
[[nodiscard]] constexpr unsigned plural_east_slavic(std::uint64_t n) noexcept {
  return n % 10 == 1 && n % 100 != 11 ? 0 : within(n % 10, 2, 4) && !within(n % 100, 12, 14) ? 1 : 2;
}
[[nodiscard]] constexpr unsigned plural_polish(std::uint64_t n) noexcept {
  return n == 1 ? 0 : within(n % 10, 2, 4) && !within(n % 100, 12, 14) ? 1 : 2;
}
[[nodiscard]] constexpr unsigned plural_czech(std::uint64_t n) noexcept { return n == 1 ? 0 : within(n, 2, 4) ? 1 : 2; }
[[nodiscard]] constexpr unsigned plural_lithuanian(std::uint64_t n) noexcept {
  return n % 10 == 1 && n % 100 != 11 ? 0 : n % 10 >= 2 && !within(n % 100, 11, 19) ? 1 : 2;
}
[[nodiscard]] constexpr unsigned plural_latvian(std::uint64_t n) noexcept {
  return n % 10 == 1 && n % 100 != 11 ? 0 : n != 0 ? 1 : 2;
}
[[nodiscard]] constexpr unsigned plural_romanian(std::uint64_t n) noexcept {
  return n == 1 ? 0 : n == 0 || within(n % 100, 1, 19) ? 1 : 2;
}
[[nodiscard]] constexpr unsigned plural_slovenian(std::uint64_t n) noexcept {
  return n % 100 == 1 ? 0 : n % 100 == 2 ? 1 : within(n % 100, 3, 4) ? 2 : 3;
}
[[nodiscard]] constexpr unsigned plural_icelandic(std::uint64_t n) noexcept {
  return n % 10 == 1 && n % 100 != 11 ? 0 : 1;
}
[[nodiscard]] constexpr unsigned plural_irish(std::uint64_t n) noexcept {
  return n == 1 ? 0 : n == 2 ? 1 : within(n, 3, 6) ? 2 : within(n, 7, 10) ? 3 : 4;
}
[[nodiscard]] constexpr unsigned plural_arabic(std::uint64_t n) noexcept {
  return n <= 2 ? static_cast<unsigned>(n) : within(n % 100, 3, 10) ? 3 : n % 100 >= 11 ? 4 : 5;
}

struct language_rule {
  microfmt::string_view languages; ///< Two-letter codes with spaces between.
  plural_rule rule;
};
inline constexpr reloco::array<language_rule, 12> language_rules{{{"ja ko zh vi th id ms lo my", &plural_none},
                                                                  {"fr pt oc hy", &plural_french},
                                                                  {"ru uk be sr hr bs", &plural_east_slavic},
                                                                  {"pl", &plural_polish},
                                                                  {"cs sk", &plural_czech},
                                                                  {"lt", &plural_lithuanian},
                                                                  {"lv", &plural_latvian},
                                                                  {"ro", &plural_romanian},
                                                                  {"sl", &plural_slovenian},
                                                                  {"is mk", &plural_icelandic},
                                                                  {"ga", &plural_irish},
                                                                  {"ar", &plural_arabic}}};

} // namespace detail

/** @brief The rule of a language, given as `pl`, `pl_PL` or `pt-BR`; that of English for those not known here. */
[[nodiscard]] constexpr plural_rule plural_rule_for(microfmt::string_view language) noexcept {
  std::size_t size = 0;
  while (size < language.size() && language[size] != '_' && language[size] != '-' && language[size] != '.') {
    ++size;
  }
  if (size == 2) {
    if (language[0] == 'p' && language[1] == 't' && language.size() >= 5 && language[3] == 'P') {
      return &detail::plural_germanic; // in Portugal, not in Brazil
    }
    for (const detail::language_rule &r : detail::language_rules) {
      for (std::size_t i = 0; i + 1 < r.languages.size(); i += 3) {
        if (r.languages[i] == language[0] && r.languages[i + 1] == language[1]) {
          return r.rule;
        }
      }
    }
  }
  return &detail::plural_germanic;
}

// ---- which arguments a text uses --------------------------------------------------------------------------------

namespace detail {

/** @brief Steps through the `{...}` of a format string, as `vformat_to` reads them. */
class RELOCO_POINTER placeholder_scanner {
public:
  constexpr explicit placeholder_scanner(microfmt::string_view text RELOCO_LIFETIMEBOUND) noexcept : text_(text) {}

  /** @brief To the next one. @return False if there is none. */
  [[nodiscard]] constexpr bool next() noexcept {
    while (at_ < text_.size()) {
      if (text_[at_] != '{') {
        ++at_;
        continue;
      }
      if (at_ + 1 < text_.size() && text_[at_ + 1] == '{') {
        at_ += 2;
        continue;
      }
      std::size_t end = at_ + 1;
      while (end < text_.size() && text_[end] != '}') {
        ++end;
      }
      if (end == text_.size()) {
        at_ = end;
        return false; // printed as it is
      }
      const microfmt::string_view inside = text_.substr(at_ + 1, end - at_ - 1);
      const std::size_t colon = inside.find(':');
      name_ = inside.substr(0, colon);
      spec_ = colon == microfmt::string_view::npos ? microfmt::string_view() : inside.substr(colon + 1);
      index_ = 0;
      if (microfmt::detail::parse_positional_index(name_, index_)) {
        name_ = {};
      } else if (!microfmt::detail::is_identifier(name_)) {
        name_ = {};
        index_ = automatic_++;
      }
      at_ = end + 1;
      return true;
    }
    return false;
  }
  [[nodiscard]] constexpr bool same_as(const placeholder_scanner &o) const noexcept {
    return name_ == o.name_ && index_ == o.index_ && spec_ == o.spec_;
  }

private:
  microfmt::string_view text_;
  microfmt::string_view name_{};
  microfmt::string_view spec_{};
  std::size_t at_{0};
  std::size_t index_{0};
  std::size_t automatic_{0};
};

/** @brief Whether @p source has the argument at which @p used stands. */
[[nodiscard]] MICROFMT_NOINLINE constexpr bool uses(microfmt::string_view source,
                                                    const placeholder_scanner &used) noexcept {
  placeholder_scanner known(source);
  while (known.next()) {
    if (known.same_as(used)) {
      return true;
    }
  }
  return false;
}

} // namespace detail

/** @brief Whether @p translation uses only arguments that @p source uses, each with a spec it has there. */
[[nodiscard]] constexpr bool fits(microfmt::string_view source, microfmt::string_view translation) noexcept {
  detail::placeholder_scanner used(translation);
  while (used.next()) {
    if (!detail::uses(source, used)) {
      return false;
    }
  }
  return true;
}

// ---- translations in the program --------------------------------------------------------------------------------

/** @brief A message with its translation; made by `translated` and `translated_plural`. */
struct RELOCO_POINTER message {
  microfmt::string_view source{};
  microfmt::string_view source_plural{};
  reloco::array<microfmt::string_view, max_plural_forms> forms{};
};

[[nodiscard]] constexpr message translated(microfmt::string_view source RELOCO_LIFETIMEBOUND,
                                           microfmt::string_view translation RELOCO_LIFETIMEBOUND) noexcept {
  return {source, {}, {{translation}}};
}
/** @brief @p forms are in the order of the language's rule. */
template <typename... Forms>
[[nodiscard]] constexpr message translated_plural(microfmt::string_view one RELOCO_LIFETIMEBOUND,
                                                  microfmt::string_view many RELOCO_LIFETIMEBOUND,
                                                  const Forms &...forms RELOCO_LIFETIMEBOUND) noexcept {
  static_assert(sizeof...(Forms) >= 1 && sizeof...(Forms) <= max_plural_forms, "i18n: one to six plural forms");
  return {one, many, {{microfmt::detail::text_arg(forms)...}}};
}

/** @brief Whether every translation fits its source, for a `static_assert`. */
[[nodiscard]] constexpr bool all_fit(microfmt::span<const message> messages) noexcept {
  for (const message &m : messages) {
    for (const microfmt::string_view form : m.forms) {
      if (!fits(m.source_plural.empty() ? m.source : m.source_plural, form)) {
        return false;
      }
    }
  }
  return true;
}

/** @brief A catalog of `message`s, which it borrows. It looks at one after the other. */
class RELOCO_POINTER message_table {
public:
  constexpr explicit message_table(microfmt::span<const message> messages RELOCO_LIFETIMEBOUND,
                                   plural_rule rule = &detail::plural_germanic) noexcept
      : messages_(messages), rule_(rule) {}

  /** @brief The translation of @p source in the form @p form, if there is one. */
  [[nodiscard]] constexpr reloco::optional<microfmt::string_view> find(microfmt::string_view source,
                                                                       unsigned form) const noexcept {
    for (const message &m : messages_) {
      if (m.source == source && form < max_plural_forms && !m.forms[form].empty()) {
        return m.forms[form];
      }
    }
    return {};
  }
  [[nodiscard]] constexpr unsigned form_for(std::uint64_t n) const noexcept { return rule_(n); }

private:
  microfmt::span<const message> messages_;
  plural_rule rule_;
};

// ---- translations in a file -------------------------------------------------------------------------------------

/** @brief A catalog in a gettext `.mo` file, whose bytes it borrows. They are not trusted: what points outside the file
 * is not found. */
class RELOCO_POINTER mo_file {
public:
  /** @brief `bad_message` if @p bytes is no such file. The rule for plurals follows from the file's `Language`. */
  [[nodiscard]] MICROFMT_API static reloco::result<mo_file>
  open(microfmt::span<const std::byte> bytes RELOCO_LIFETIMEBOUND) noexcept;

  /** @brief A field of the file's header, such as `Language`; empty if it is not there. */
  RELOCO_LT_RETURN(file)
  [[nodiscard]] MICROFMT_API microfmt::string_view header(microfmt::string_view name) const noexcept;
  void set_plural_rule(plural_rule rule) noexcept { rule_ = rule; }

  RELOCO_LT_RETURN(file)
  [[nodiscard]] MICROFMT_API reloco::optional<microfmt::string_view> find(microfmt::string_view source,
                                                                          unsigned form) const noexcept;
  [[nodiscard]] unsigned form_for(std::uint64_t n) const noexcept { return rule_(n); }

private:
  explicit mo_file(microfmt::string_view bytes RELOCO_LIFETIMEBOUND) noexcept : bytes_(bytes) {}

  [[nodiscard]] MICROFMT_API std::uint32_t u32(std::size_t at) const noexcept;
  /** @brief The text number @p i of the table at @p table. */
  RELOCO_LT_RETURN(file)
  [[nodiscard]] MICROFMT_API microfmt::string_view text(std::uint32_t table, std::uint32_t i) const noexcept;
  [[nodiscard]] static microfmt::string_view until_nul(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept {
    return s.substr(0, s.find('\0'));
  }
  /** @brief In the order of the file: by unsigned bytes. */
  [[nodiscard]] MICROFMT_API static bool less(microfmt::string_view a, microfmt::string_view b) noexcept;

  microfmt::string_view bytes_ RELOCO_LT(file);
  std::uint32_t count_{0};
  std::uint32_t sources_{0};
  std::uint32_t translations_{0};
  plural_rule rule_{&detail::plural_germanic};
  bool swapped_{false};
};

// ---- printing ---------------------------------------------------------------------------------------------------

/** @brief Two format strings, for one and for many; made by `MICROFMT_PLURAL`. */
template <typename One, typename Many> struct plural_format {
  One one;
  Many many;
};
template <typename One, typename Many> plural_format(One, Many) -> plural_format<One, Many>;

/** @brief The format strings of a message with a number, both checked at compile time. */
#define MICROFMT_PLURAL(one, many) (::microfmt::i18n::plural_format{MICROFMT_STRING(one), MICROFMT_STRING(many)})

namespace detail {
template <typename Provider>
[[nodiscard]] constexpr microfmt::string_view text_of(const compile_string_holder<Provider> &) noexcept {
  return Provider::get();
}
[[nodiscard]] constexpr microfmt::string_view text_of(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept {
  return s;
}
/** @brief The translation, or nothing if there is none that fits. */
template <typename Catalog>
[[nodiscard]] MICROFMT_NOINLINE microfmt::string_view look_up(const Catalog &catalog RELOCO_LIFETIMEBOUND,
                                                              microfmt::string_view source, unsigned form,
                                                              microfmt::string_view arguments) noexcept {
  const reloco::optional<microfmt::string_view> t = catalog.find(source, form);
  return t && fits(arguments, *t) ? *t : microfmt::string_view();
}
} // namespace detail

/** @brief Prints @p source, a `MICROFMT_STRING`, in the language of @p catalog. A catalog has the functions
 * `find(source, form)` and `form_for(n)`. */
template <typename Catalog, typename Format, typename... Args>
void translate_to(const sink &out, const Catalog &catalog, const Format &source, const Args &...args) noexcept {
  const microfmt::string_view text = detail::text_of(source);
  const microfmt::string_view t = detail::look_up(catalog, text, 0, text);
  if (!t.empty()) {
    microfmt::format_to(out, t, args...);
  } else {
    microfmt::format_to(out, source, args...);
  }
}

/** @brief Prints the form for @p n of @p source, a `MICROFMT_PLURAL`. @p n is only what decides: give it once more
 * among @p args to print it. */
template <typename Catalog, typename One, typename Many, typename... Args>
void translate_plural_to(const sink &out, const Catalog &catalog, std::uint64_t n,
                         const plural_format<One, Many> &source, const Args &...args) noexcept {
  const microfmt::string_view t =
      detail::look_up(catalog, detail::text_of(source.one), catalog.form_for(n), detail::text_of(source.many));
  if (!t.empty()) {
    microfmt::format_to(out, t, args...);
  } else if (n == 1) {
    microfmt::format_to(out, source.one, args...);
  } else {
    microfmt::format_to(out, source.many, args...);
  }
}

} // namespace microfmt::i18n

#if MICROFMT_SHARED_PROVIDE_DEFINITIONS
#include "messages.ipp"
#endif
