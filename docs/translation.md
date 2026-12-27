<!--
SPDX-FileCopyrightText: 2026 Jarosław Pelczar

SPDX-License-Identifier: BSD-2-Clause
-->

# Translated messages

`i18n/messages.hpp` prints messages in the user's language. The text in the source is the key, as with gettext, and its
arguments are checked at compile time as always.

```cpp
namespace i18n = microfmt::i18n;

i18n::translate_to(out, catalog, MICROFMT_STRING("Cannot open {}"), path);
i18n::translate_plural_to(out, catalog, n, MICROFMT_PLURAL("{} file", "{} files"), n);   // 5 plików
```

A catalog is one of:

| Catalog | Use |
|---|---|
| `message_table` | translations as constants in the program; `static_assert(i18n::all_fit(...))` checks them |
| `mo_file` | a gettext `.mo` file that is mapped, embedded or read; its bytes are not trusted |

```console
$ xgettext --keyword=MICROFMT_STRING --keyword=MICROFMT_PLURAL:1,2 -o app.pot src/*.cpp
$ msgfmt pl.po -o pl.mo
```

- **Arguments:** a translation may change their order (`{1} {0}`) or leave some out. If it uses one that the source text
  does not have, or with another spec, the source text is printed instead.
- **Plurals:** `plural_rule_for("pl")` knows the rules of about 40 languages, and uses that of English for others. A
  `mo_file` takes it from its `Language` header; `set_plural_rule` changes it.
- **Memory:** nothing is copied or allocated.
