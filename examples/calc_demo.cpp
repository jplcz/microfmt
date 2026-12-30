// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// A small integer calculator: operator tables + parse_expression, with errors shown by error_report.

#include <cstdint>

#include <microfmt/microfmt.hpp>
#include <microfmt/parsing/number_parse.hpp>
#include <microfmt/parsing/token_stream_formatters.hpp>
#include <microfmt/sinks/stdio.hpp>
#include <reloco/int_ops.hpp>

namespace {

using calc_result = reloco::expected<int64_t, microfmt::parse_error>;

// Operator spellings the lexer must emit as `op` tokens.
constexpr reloco::array<reloco::string_view, 5> kOperators{"+", "-", "*", "/", "^"};

// Higher precedence binds tighter; `^` is right associative so 2^3^2 == 2^(3^2).
constexpr reloco::array<microfmt::binary_op, 5> kBinary{
    {{"+", 10}, {"-", 10}, {"*", 20}, {"/", 20}, {"^", 40, microfmt::assoc::right}}};

// Unary minus binds tighter than `*` but looser than `^`, so -2^2 == -(2^2).
constexpr reloco::array<microfmt::prefix_op, 1> kPrefix{{{"-", 30}}};

/** What an operator gives, or an error where that does not fit. */
calc_result in_range(const reloco::result<int64_t> &value, const microfmt::token_stream &s) {
  if (!value) {
    return reloco::unexpected<microfmt::parse_error>(s.error_here("the result is too large"));
  }
  return *value;
}

calc_result evaluate(microfmt::string_view text RELOCO_LIFETIMEBOUND) {
  microfmt::lexer_rules rules;
  rules.operators = kOperators;
  microfmt::token_stream ts{text, rules};

  // Parses the leaves of the expression; "(" expr ")" never reaches this callback.
  auto primary = [](microfmt::token_stream &s) -> calc_result {
    if (!s.check(microfmt::token_kind::integer)) {
      return reloco::unexpected<microfmt::parse_error>(s.error_here("expected a number"));
    }
    return microfmt::parse<int64_t>(s.next().text).value();
  };

  // Combines two already-evaluated operands; build an AST node here instead to get a tree. The parser hands over
  // the stream to locate errors: capturing `ts` would alias the stream the parser is advancing.
  auto binary = [](const microfmt::binary_op &op, int64_t l, int64_t r,
                   const microfmt::token_stream &s) -> calc_result {
    switch (op.text[0]) {
    case '+':
      return in_range(reloco::checked_add(l, r), s);
    case '-':
      return in_range(reloco::checked_sub(l, r), s);
    case '*':
      return in_range(reloco::checked_mul(l, r), s);
    case '/':
      if (r == 0) {
        return reloco::unexpected<microfmt::parse_error>(s.error_here("division by zero"));
      }
      return l / r;
    default: {
      int64_t result = 1;
      for (int64_t i = 0; i < r; ++i) {
        const auto next = in_range(reloco::checked_mul(result, l), s);
        if (!next) {
          return next;
        }
        result = *next;
      }
      return result;
    }
    }
  };

  auto prefix = [](const microfmt::prefix_op &, int64_t v) -> calc_result { return -v; };

  auto result = microfmt::parse_expression<int64_t>(ts, kBinary, kPrefix, primary, binary, prefix);
  if (result && !ts.at_end()) {
    return reloco::unexpected<microfmt::parse_error>(ts.error_here("unexpected input after the expression"));
  }
  return result;
}

} // namespace

int main() {
  constexpr reloco::array<reloco::string_view, 5> inputs{"1 + 2 * 3", "-(2 + 3) ^ 2", "2 ^ 3 ^ 2", "4 * (3 +", "7 7"};

  microfmt::buffer_sink<1024> out;
  for (const microfmt::string_view input : inputs) {
    const calc_result r = evaluate(input);
    if (r) {
      microfmt::format_to(out.as_sink(), "{} = {}\n", input, r.value());
    } else {
      microfmt::format_to(out.as_sink(), "{}\n", microfmt::report(r.error(), input));
    }
  }

  microfmt::println("{}", out.view());
}
