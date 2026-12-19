// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// The lexer under every preset, and `parse_expression` over a small integer grammar.
//
// Input: one byte picking the preset and its whitespace/comment flags, then the source text.
// Checks beyond "no crash":
//  * lexer: every token's text is the source bytes at its offset; offsets only grow; each token but `end` consumes
//    at least one byte, so the stream ends within size + 1 tokens; lines only move forward; `peek()` gives the
//    token `next()` then returns.
//  * expressions: parsing ends (depth limit), errors point inside the source, and a successful parse of a stream
//    reports the same value when the source is parsed again.

#include "fuzz_common.hpp"

#include <microfmt/parsing/lexer.hpp>
#include <microfmt/parsing/lexer_rules_presets.hpp>
#include <microfmt/parsing/number_parse.hpp>
#include <microfmt/parsing/token_stream.hpp>

#include <cstdint>

namespace {

void lex(microfmt::string_view source, const microfmt::lexer_rules &rules) {
  microfmt::lexer lx(source, rules);
  std::size_t end_of_last = 0;
  std::uint32_t line = 1;
  for (std::size_t count = 0;; ++count) {
    microfmt_fuzz::check(count <= source.size() + 1, "the lexer ends within size + 1 tokens");
    const microfmt::token ahead = lx.peek();
    const microfmt::token t = lx.next();
    microfmt_fuzz::check(ahead.kind == t.kind && ahead.offset == t.offset && ahead.text.size() == t.text.size(),
                         "peek gives the next token");
    if (t.kind == microfmt::token_kind::end) {
      break;
    }
    microfmt_fuzz::check(t.offset >= end_of_last, "tokens move forward");
    microfmt_fuzz::check(t.offset + t.text.size() <= source.size(), "a token lies inside the source");
    microfmt_fuzz::check(t.text == source.substr(t.offset, t.text.size()), "a token's text is the source's");
    microfmt_fuzz::check(!t.text.empty(), "a token consumes at least one byte");
    microfmt_fuzz::check(t.line >= line, "lines only grow");
    line = t.line;
    end_of_last = t.offset + t.text.size();
  }
}

using calc_result = reloco::expected<std::uint64_t, microfmt::parse_error>;

constexpr microfmt::string_view kOperators[] = {"+", "-", "*", "/", "^", "%", "<<", "?", ":", "!", "[", "]"};
constexpr microfmt::binary_op kBinary[] = {{"+", 10}, {"-", 10}, {"*", 20}, {"/", 20},
                                           {"%", 20}, {"<<", 5}, {"^", 40, microfmt::assoc::right}};
constexpr microfmt::prefix_op kPrefix[] = {{"-", 30}, {"!", 30}};

// Wrapping arithmetic on unsigned values: the fuzzer may write any numbers.
calc_result evaluate(microfmt::string_view source) {
  microfmt::lexer_rules rules;
  rules.operators = kOperators;
  microfmt::token_stream ts{source, rules};
  auto primary = [](microfmt::token_stream &s) -> calc_result {
    if (!s.check(microfmt::token_kind::integer)) {
      return reloco::unexpected<microfmt::parse_error>(s.error_here("expected a number"));
    }
    const auto value = microfmt::parse<std::uint64_t>(s.peek().text);
    if (!value) {
      return reloco::unexpected<microfmt::parse_error>(s.error_here("number out of range"));
    }
    s.next();
    return *value;
  };
  auto binary = [](const microfmt::binary_op &op, std::uint64_t l, std::uint64_t r) -> calc_result {
    switch (op.text[0]) {
    case '+':
      return l + r;
    case '-':
      return l - r;
    case '*':
      return l * r;
    case '/':
      return r == 0 ? 0 : l / r;
    case '%':
      return r == 0 ? 0 : l % r;
    case '<':
      return l << (r % 64);
    default:
      return l ^ r;
    }
  };
  auto prefix = [](const microfmt::prefix_op &op, std::uint64_t v) -> calc_result {
    return op.text[0] == '-' ? 0 - v : ~v;
  };
  calc_result result = microfmt::parse_expression<std::uint64_t>(ts, kBinary, kPrefix, primary, binary, prefix, 48);
  if (!result) {
    microfmt_fuzz::check(result.error().at.offset <= source.size(), "an error points inside the source");
  }
  return result;
}

void run(microfmt::string_view bytes) {
  microfmt_fuzz::input in(bytes);
  const std::uint8_t pick = in.byte();
  const microfmt::string_view source = in.rest();

  const microfmt::lexer_rules *presets[] = {&microfmt::rules::c,   &microfmt::rules::cpp,    &microfmt::rules::c_like,
                                            &microfmt::rules::lua, &microfmt::rules::sql,    &microfmt::rules::toml,
                                            &microfmt::rules::ini, &microfmt::rules::config, &microfmt::rules::config_kv,
                                            &microfmt::rules::json};
  microfmt::lexer_rules rules = *presets[pick % 10];
  rules.skip_whitespace = (pick & 0x10) != 0;
  rules.skip_comments = (pick & 0x20) != 0;
  lex(source, rules);

  const calc_result first = evaluate(source);
  const calc_result second = evaluate(source);
  microfmt_fuzz::check(first.has_value() == second.has_value(), "parsing is deterministic");
  if (first) {
    microfmt_fuzz::check(*first == *second, "parsing gives the same value");
  }
}

} // namespace

MICROFMT_FUZZ_ENTRY(run)
