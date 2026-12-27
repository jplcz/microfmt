// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file filter.hpp
 * @brief Log levels per module, from a text such as `warn,net=debug,usb.*=off` (Rust's `RUST_LOG`), changeable while
 * the program runs.
 *
 * @code
 * microfmt::log::level_filter<> filter;                        // everything at info
 * if (auto r = filter.set("warn,net=debug,net.arp=info"); !r) { ... }   // on an error nothing changes
 *
 * // Every record through the filter; the loggers let everything pass:
 * microfmt::log::filtered_log_sink filtered(filter, console.as_sink());
 * microfmt::log::logger net("net.tcp", filtered.as_sink());
 * net.set_level(microfmt::log::level::trace);
 *
 * // Or set the level of a logger once, which costs nothing afterwards:
 * filter.apply_to(net);
 * @endcode
 *
 * The text is a list of rules separated by commas. A rule is `level`, for loggers that no other rule names;
 * `module=level`; or `module`, which stands for `module=trace`. The levels are `trace`, `debug`, `info`, `warn`,
 * `error` (`err`), `critical` and `off`, in any case.
 *
 * A module means the logger of that name and those below it: `net` is also for `net.tcp`, `net::tcp` and `net/tcp`, not
 * for `network`. A `*` stands for any characters. Of several rules that fit, the one with the most characters (without
 * `*`) counts, and of equal ones the last.
 */

#include "../microfmt.hpp"
#include "log_msg.hpp"
#include "sink.hpp"

#include <reloco/array.hpp>
#include <reloco/error.hpp>
#include <reloco/expected.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/mutex.hpp>
#include <reloco/optional.hpp>

#include <cstddef>
#include <cstdint>

namespace microfmt::log {

namespace detail {
struct level_name {
  microfmt::string_view name;
  level lvl;
};
inline constexpr reloco::array<level_name, 10> level_names{{{"trace", level::trace},
                                                            {"debug", level::debug},
                                                            {"info", level::info},
                                                            {"warn", level::warn},
                                                            {"warning", level::warn},
                                                            {"err", level::err},
                                                            {"error", level::err},
                                                            {"critical", level::critical},
                                                            {"crit", level::critical},
                                                            {"off", level::off}}};
} // namespace detail

/** @brief The level called @p name (`warn`, `ERROR`, `err`, ...), if there is one. */
[[nodiscard]] constexpr reloco::optional<level> parse_level(microfmt::string_view name) noexcept {
  for (const detail::level_name &e : detail::level_names) {
    bool same = e.name.size() == name.size();
    for (std::size_t i = 0; same && i < name.size(); ++i) {
      const char c = name[i] >= 'A' && name[i] <= 'Z' ? static_cast<char>(name[i] - 'A' + 'a') : name[i];
      same = c == e.name[i];
    }
    if (same) {
      return e.lvl;
    }
  }
  return {};
}

namespace detail {

/** @brief Whether @p pattern, where `*` is any characters, fits the module @p name or one that contains it. */
[[nodiscard]] constexpr bool module_matches(microfmt::string_view pattern, microfmt::string_view name) noexcept {
  std::size_t p = 0;
  std::size_t n = 0;
  std::size_t star = microfmt::string_view::npos; // after the last `*`, and the name's end of what it stands for
  std::size_t retry = 0;
  for (;;) {
    if (p < pattern.size() && pattern[p] == '*') {
      star = ++p;
      retry = n;
      continue;
    }
    if (p == pattern.size() && (n == name.size() || name[n] == '.' || name[n] == ':' || name[n] == '/')) {
      return true;
    }
    if (p < pattern.size() && n < name.size() && pattern[p] == name[n]) {
      ++p;
      ++n;
      continue;
    }
    if (star == microfmt::string_view::npos || retry >= name.size()) {
      return false;
    }
    p = star;
    n = ++retry;
  }
}

} // namespace detail

/**
 * @brief Rules for the level of each logger (see the file comment), shared by threads: `set` replaces them all at once.
 *
 * @tparam MaxRules The most rules.
 * @tparam TextCapacity Bytes for the names in them.
 * @tparam Mutex Guards the rules; `detail::null_mutex` for one thread, a spin lock where records come from interrupts.
 */
template <std::size_t MaxRules = 16, std::size_t TextCapacity = 256, typename Mutex = reloco::mutex>
class level_filter {
  static_assert(TextCapacity <= 0xFFFF, "level_filter: TextCapacity is at most 65535");

public:
  /** @brief Every logger at @p fallback. */
  explicit level_filter(level fallback = level::info) noexcept : initial_(fallback) {
    rules_.lock().get_mut().fallback = fallback;
  }

  /** @brief Replaces the rules with those in @p text; the level it does not mention for others is the constructor's.
   * `invalid_argument` for an unknown level or an empty name, `capacity_exceeded` for too much; nothing changes then.
   */
  [[nodiscard]] reloco::result<void> set(microfmt::string_view text) const noexcept {
    // First only counting, then for real: nothing changes if something is wrong, and no second table is needed.
    std::size_t count = 0;
    std::size_t used = 0;
    const auto check = for_each_rule(text, [&count, &used](const parsed_rule &r) noexcept {
      count += r.name.empty() ? 0U : 1U;
      used += r.name.size();
    });
    if (!check) {
      return check;
    }
    if (count > MaxRules || used > TextCapacity) {
      return reloco::unexpected(reloco::error::capacity_exceeded);
    }
    auto held = rules_.lock();
    rules &now = held.get_mut();
    now.fallback = initial_;
    now.count = 0;
    now.used = 0;
    return for_each_rule(text, [&now](const parsed_rule &r) noexcept { now.add(r); });
  }

  /** @brief The level from which the logger called @p name prints. */
  [[nodiscard]] level level_for(microfmt::string_view name) const noexcept {
    const auto held = rules_.lock();
    return held->find(name);
  }
  [[nodiscard]] bool enabled(microfmt::string_view name, level lvl) const noexcept {
    return lvl != level::off && lvl >= level_for(name);
  }
  /** @brief Gives @p target the level its name has now. A later `set` does not reach it. */
  template <typename Logger> void apply_to(const Logger &target) const noexcept {
    target.set_level(level_for(target.name()));
  }

private:
  struct rule {
    std::uint16_t begin{0};
    std::uint16_t size{0};
    std::uint16_t weight{0}; ///< Characters other than `*`.
    level lvl{level::info};
  };
  struct RELOCO_POINTER parsed_rule {
    microfmt::string_view name; ///< Empty for the level of all others.
    level lvl;
  };
  struct rules {
    reloco::array<char, TextCapacity> names{};
    reloco::array<rule, MaxRules> list{};
    std::size_t used{0};
    std::size_t count{0};
    level fallback{level::info};

    [[nodiscard]] microfmt::string_view name_of(const rule &r) const noexcept RELOCO_LIFETIMEBOUND {
      return microfmt::string_view(names.as_span().subspan(r.begin, r.size));
    }
    /** @brief There is room. */
    void add(const parsed_rule &from) noexcept {
      if (from.name.empty()) {
        fallback = from.lvl;
        return;
      }
      rule &r = list[count++];
      r.begin = static_cast<std::uint16_t>(used);
      r.size = static_cast<std::uint16_t>(from.name.size());
      r.weight = 0;
      r.lvl = from.lvl;
      for (const char c : from.name) {
        names[used++] = c;
        r.weight = static_cast<std::uint16_t>(r.weight + (c == '*' ? 0 : 1));
      }
    }
    [[nodiscard]] level find(microfmt::string_view name) const noexcept {
      level best = fallback;
      bool found = false;
      std::uint16_t weight = 0;
      for (const rule &r : list.as_span().first(count)) {
        if ((!found || r.weight >= weight) && detail::module_matches(name_of(r), name)) {
          found = true;
          weight = r.weight;
          best = r.lvl;
        }
      }
      return best;
    }
  };

  [[nodiscard]] static reloco::result<parsed_rule>
  parse_rule(microfmt::string_view text RELOCO_LIFETIMEBOUND) noexcept {
    const std::size_t eq = text.find('=');
    const microfmt::string_view name = trim(text.substr(0, eq));
    if (eq == microfmt::string_view::npos) {
      const auto alone = parse_level(name);
      return alone ? parsed_rule{{}, *alone} : parsed_rule{name, level::trace};
    }
    const auto parsed = parse_level(trim(text.substr(eq + 1)));
    if (!parsed || name.empty()) {
      return reloco::unexpected(reloco::error::invalid_argument);
    }
    return parsed_rule{name, *parsed};
  }
  template <typename F>
  [[nodiscard]] static reloco::result<void> for_each_rule(microfmt::string_view text, F &&f) noexcept {
    while (!text.empty()) {
      const std::size_t comma = text.find(',');
      const microfmt::string_view one = trim(text.substr(0, comma));
      text = comma == microfmt::string_view::npos ? microfmt::string_view() : text.substr(comma + 1);
      if (one.empty()) {
        continue;
      }
      const auto r = parse_rule(one);
      if (!r) {
        return reloco::unexpected(r.error());
      }
      f(*r);
    }
    return {};
  }

  [[nodiscard]] static microfmt::string_view trim(microfmt::string_view s RELOCO_LIFETIMEBOUND) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
      s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
      s = s.substr(0, s.size() - 1);
    }
    return s;
  }

  reloco::guarded_mutex<rules, Mutex> rules_{};
  level initial_;
};

template <typename Filter> struct filtered_log_sink_tag {};

/** @brief Passes on to another sink the records that a `level_filter` lets through. */
template <typename Filter = level_filter<>> class RELOCO_POINTER filtered_log_sink {
public:
  filtered_log_sink(const Filter &filter RELOCO_LIFETIMEBOUND, sync_log_sink target RELOCO_LIFETIMEBOUND) noexcept
      : filter_(filter), target_(target) {}

  [[nodiscard]] sync_log_sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND {
    return sync_log_sink(filtered_log_sink_tag<Filter>{}, *this);
  }
  void log_impl(const log_msg &msg) const noexcept {
    if (filter_.enabled(msg.logger_name, msg.lvl)) {
      target_.log(msg);
    }
  }
  void flush() const noexcept { target_.flush(); }

private:
  const Filter &filter_;
  sync_log_sink target_;
};

template <typename Filter> struct log_sink_traits<filtered_log_sink_tag<Filter>> {
  using context_type = filtered_log_sink<Filter>;
  static void log(const context_type &ctx, const log_msg &msg) noexcept { ctx.log_impl(msg); }
  static void flush(const context_type &ctx) noexcept { ctx.flush(); }
};

} // namespace microfmt::log
