// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

/** @file panic_report.ipp @brief Out-of-line bodies for panic_report.hpp. Included from that header, guarded on
 * MICROFMT_SHARED_PROVIDE_DEFINITIONS (see microfmt/detail/compat.hpp). Never included directly. */

namespace microfmt::panic {

namespace detail {

MICROFMT_API void print_head(const sink &out, const cause &why) noexcept {
  microfmt::format_to(out, "\n==== PANIC: {} ====\n", why.reason);
  if (why.where.has_value()) {
    const reloco::call_location at = why.where.value();
    microfmt::format_to(out, "at {}:{}\n", microfmt::string_view(at.file), at.line);
  }
  microfmt::format_to(out, "cpu {}", why.cpu);
  if (!why.task.empty()) {
    microfmt::format_to(out, ", task {}", why.task);
  }
  if (!why.build.empty()) {
    microfmt::format_to(out, ", build {}", why.build);
  }
  out.put('\n');
}

MICROFMT_API void print_again(const sink &out, const cause &why) noexcept {
  microfmt::format_to(out, "\n==== and again: {} ====\n", why.reason);
}

MICROFMT_API void print_title(const sink &out, microfmt::string_view title, bool failed) noexcept {
  microfmt::format_to(out, "{}-- {}{} --\n", failed ? "\n" : "", title, failed ? ": failed" : "");
}

MICROFMT_NOINLINE inline void print_source(const sink &out, const source_locator &debug, std::uintptr_t pc,
                                           span<source_frame> work) noexcept {
  for (const source_frame &f : debug.frames(pc, work)) {
    microfmt::format_to(out, "        {}\n", f);
  }
}

MICROFMT_NOINLINE inline void print_address(const sink &out, const stack_frame &frame,
                                            const backtrace_data &d) noexcept {
  microfmt::format_to(out, "  #{} pc={}\n", frame.frame_index, remote_fn_ptr(frame.pc, d.resolver, d.symbols));
}
MICROFMT_NOINLINE inline void print_frame(const sink &out, const stack_frame &frame, const backtrace_data &d) noexcept {
  print_address(out, frame, d);
  if (d.debug.has_value() && frame.pc >= d.load_bias) {
    // All but the first are return addresses: the call is before them.
    const std::uintptr_t pc = frame.pc - d.load_bias - (frame.frame_index != 0 && frame.pc > d.load_bias ? 1U : 0U);
    print_source(out, d.debug.value(), pc, d.work);
  }
}

/** @brief With a stack frame of its own, which is not there while a line is printed. */
MICROFMT_NOINLINE inline void to_caller(frame_pointer_iterator &at) noexcept { (void)at.next(); }

MICROFMT_NOINLINE inline void print_frames(const sink &out, const backtrace_data &d) noexcept {
  frame_pointer_iterator at(d.frames);
  if (!at.has_value()) {
    out.write("  none\n");
  }
  for (; at.has_value() && at->frame_index < d.max_depth; to_caller(at)) {
    print_frame(out, *at, d);
  }
}

/** @brief Where @p text has its last @p lines lines; @p lines becomes what is missing. */
[[nodiscard]] inline std::size_t begin_of_last(microfmt::string_view text, std::size_t &lines,
                                               bool ends_here) noexcept {
  std::size_t i = text.size();
  if (ends_here && i != 0 && text[i - 1] == '\n') {
    --i; // the end of the last line, not an empty one after it
  }
  for (; i != 0; --i) {
    if (text[i - 1] == '\n' && --lines == 0) {
      return i;
    }
  }
  return 0;
}

} // namespace detail

MICROFMT_API void backtrace_section::print(const sink &out) const noexcept { detail::print_frames(out, data_); }

MICROFMT_API void stack_section::print(const sink &out) const noexcept {
  reloco::array<std::byte, 32> work{};
  const auto usage = measure_stack_usage(space, region, options, work.as_span());
  if (usage) {
    microfmt::format_to(out, "  {}\n", *usage);
  } else {
    out.write("  cannot be read\n");
  }
}

MICROFMT_API void log_section::print(const sink &out) const noexcept {
  std::size_t missing = lines;
  if (missing == 0) {
    return;
  }
  const std::size_t in_newer = detail::begin_of_last(newer, missing, true);
  if (missing != 0) {
    out.write(older.substr(detail::begin_of_last(older, missing, newer.empty())));
  }
  out.write(newer.substr(in_newer));
  const microfmt::string_view last = newer.empty() ? older : newer;
  if (!last.empty() && last.back() != '\n') {
    out.put('\n');
  }
}

} // namespace microfmt::panic
