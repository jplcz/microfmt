// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// A multi-error checker for `key = value;` scripts: parse_statements keeps going after each
// mistake and error_list collects them all, so the user sees every problem in one run.

#include <microfmt/microfmt.hpp>
#include <microfmt/parsing/token_stream_formatters.hpp>
#include <microfmt/sinks/stdio.hpp>

namespace {

using microfmt::token_kind;

constexpr reloco::array<reloco::string_view, 1> kOperators{"="};

// Where to resume after a broken statement: the next ';'.
constexpr reloco::array<microfmt::token_sync, 1> kStatementEnd{{{token_kind::punctuation, ";"}}};

// Recovery treats `{ ... }` as one unit, so a ';' inside a block never ends it early.
constexpr reloco::array<microfmt::bracket_pair, 1> kBraces{
    {{token_kind::punctuation, "{", token_kind::punctuation, "}"}}};

// setting := identifier '=' ( integer | string | identifier ) ';'
reloco::expected<void, microfmt::parse_error> setting(microfmt::token_stream &ts) {
  if (auto key = ts.expect(token_kind::identifier, "expected a setting name"); !key) {
    return reloco::unexpected<microfmt::parse_error>(key.error());
  }
  if (auto eq = ts.expect(token_kind::op, "=", "expected '='"); !eq) {
    return reloco::unexpected<microfmt::parse_error>(eq.error());
  }
  // A value is one of three token kinds; the message lists them all.
  constexpr reloco::array<token_kind, 3> kValueKinds{token_kind::integer, token_kind::string, token_kind::identifier};
  if (auto value = microfmt::expect_one_of(ts, kValueKinds, "expected an integer, string or identifier"); !value) {
    return reloco::unexpected<microfmt::parse_error>(value.error());
  }
  if (auto semi = ts.expect(token_kind::punctuation, ";", "expected ';'"); !semi) {
    return reloco::unexpected<microfmt::parse_error>(semi.error());
  }
  return {};
}

// A block rule records the errors of its body in the statement loop's error list, which the loop lends it for
// each statement (parse_statements passes it to a statement that takes it). Recovery stays inside the block:
// parse_statements_until stops at the matching '}', so the outer loop never resumes in the middle of the block.
// block := identifier '{' setting* '}'
reloco::expected<void, microfmt::parse_error> block(microfmt::token_stream &ts, microfmt::error_list<8> &errors) {
  if (auto name = ts.expect(token_kind::identifier, "expected a block name"); !name) {
    return reloco::unexpected<microfmt::parse_error>(name.error());
  }
  auto open = ts.expect(token_kind::punctuation, "{", "expected '{'");
  if (!open) {
    return reloco::unexpected<microfmt::parse_error>(open.error());
  }
  // A closure, not the function itself: the analyzer sees its body, so the errors it returns borrow the source text,
  // not the stream (a call through a function reference is opaque, as a Rust `fn` pointer needs its signature).
  (void)microfmt::parse_statements_until(ts, token_kind::punctuation, "}", kStatementEnd, kBraces, errors,
                                         [](microfmt::token_stream &s) { return setting(s); });
  if (auto close = ts.expect(token_kind::punctuation, "}", "expected '}'"); !close) {
    // The missing '}' is only noticed at the end; the note points back at the '{' that needs it.
    return reloco::unexpected<microfmt::parse_error>(
        microfmt::with_note(close.error(), "block opened here", open.value()));
  }
  return {};
}

} // namespace

int main() {
  constexpr microfmt::string_view source =
      "name = \"demo\";\nretries 3;\nport = ;\ndebug = on;\nlevel = 2 2;\nnet { port = 80; host = local; }\nnet2 { a = "
      "; b = 2; c d; e = 5; }\nlast { z = 1;\n";

  microfmt::lexer_rules rules;
  rules.operators = kOperators;
  microfmt::token_stream ts{source, rules};

  // Room for 8 errors; any more are only counted (overflowed() reports that).
  microfmt::error_list<8> errors;

  // statement := setting | block. Setting goes first: when both fail at the same token the
  // earlier alternative's message wins, and "expected '='" is the better hint for `retries 3;`.
  auto statement = [](microfmt::token_stream &s,
                      microfmt::error_list<8> &list) -> reloco::expected<void, microfmt::parse_error> {
    return microfmt::parse_choice(
        s, [](microfmt::token_stream &t) { return setting(t); },
        [&list](microfmt::token_stream &t) { return block(t, list); });
  };
  const size_t good = microfmt::parse_statements(ts, kStatementEnd, kBraces, errors, statement);

  microfmt::buffer_sink<1024> out;
  microfmt::format_to(out.as_sink(), "{} statements ok, {} errors\n", good, errors.total());
  const auto stored = errors.errors();
  for (size_t i = 0; i < stored.size(); ++i) {
    microfmt::format_to(out.as_sink(), "{}\n", microfmt::report(stored[i], source));
  }

  microfmt::print("{}", out.view());
}
