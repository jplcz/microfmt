// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

// Packrat memoization: the grammar `A := "(" A ")" "!" | "(" A ")" "?" | "x"` re-parses the inner A for the
// second alternative, so the work doubles with every nesting level. `memoize` remembers the outcome of A at
// each position, which turns the repeat into a lookup. The demo prints how many times the rule body ran.

#include <microfmt/microfmt.hpp>
#include <microfmt/parsing/token_stream.hpp>
#include <microfmt/sinks/stdio.hpp>

namespace {

using microfmt::parse_error;
using microfmt::string_view;
using microfmt::token_kind;
using microfmt::token_stream;

using depth_result = reloco::expected<int, parse_error>;

constexpr reloco::array<string_view, 2> kSuffixes{"!", "?"};

// 64 slots, one result type (nesting depth). A collision only costs a re-parse, never a wrong answer.
using memo_type = microfmt::memo_table<int, 64>;

// The table is not part of the grammar: memoize lends it to the rule it runs, and the rule hands it on to the
// rules it calls (a rule holding the table besides would borrow it twice).
struct grammar {
  bool use_memo{false};
  size_t body_runs{0};

  depth_result group(token_stream &ts, memo_type &memo) {
    if (!use_memo) {
      return body(ts, memo);
    }
    // Rule id 1 identifies this rule in the table; the rule must depend only on the input position.
    return microfmt::memoize(ts, memo, 1, [this](token_stream &s, memo_type &m) { return body(s, m); });
  }

  depth_result wrapped(token_stream &ts, string_view suffix, memo_type &memo) {
    if (auto open = ts.expect(token_kind::punctuation, "(", "expected '('"); !open) {
      return reloco::unexpected<parse_error>(open.error());
    }
    auto inner = group(ts, memo);
    if (!inner) {
      return inner;
    }
    if (auto close = ts.expect(token_kind::punctuation, ")", "expected ')'"); !close) {
      return reloco::unexpected<parse_error>(close.error());
    }
    if (auto tail = ts.expect(token_kind::op, suffix, "expected a suffix"); !tail) {
      return reloco::unexpected<parse_error>(tail.error());
    }
    return inner.value() + 1;
  }

  depth_result body(token_stream &ts, memo_type &memo) {
    ++body_runs;
    // Every alternative needs the grammar and the table, so parse_choice lends them to one at a time.
    struct lent {
      grammar &rules;
      memo_type &memo;
    } both{*this, memo};
    return microfmt::parse_choice(
        ts, both, [](token_stream &s, lent &l) -> depth_result { return l.rules.wrapped(s, "!", l.memo); },
        [](token_stream &s, lent &l) -> depth_result { return l.rules.wrapped(s, "?", l.memo); },
        [](token_stream &s, lent &) -> depth_result {
          if (auto x = s.expect(token_kind::identifier, "x", "expected 'x'"); !x) {
            return reloco::unexpected<parse_error>(x.error());
          }
          return 0;
        });
  }
};

} // namespace

int main() {
  // Depth 17: the `?` alternative matches at every level, so the `!` alternative always fails first.
  constexpr string_view input = "(((((((((((((((((x)?)?)?)?)?)?)?)?)?)?)?)?)?)?)?)?)?";

  microfmt::lexer_rules rules;
  rules.operators = kSuffixes;

  microfmt::buffer_sink<512> out;
  for (const bool use_memo : {false, true}) {
    grammar g;
    g.use_memo = use_memo;
    memo_type memo{};
    token_stream ts{input, rules};
    const depth_result result = g.group(ts, memo);
    microfmt::format_to(out.as_sink(), "{}: depth {}, rule body ran {} times",
                        use_memo ? "with memo   " : "without memo", result ? result.value() : -1, g.body_runs);
    if (use_memo) {
      microfmt::format_to(out.as_sink(), " ({} cache hits)", memo.hits());
    }
    microfmt::format_to(out.as_sink(), "\n");
  }

  microfmt::print("{}", out.view());
}
