// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file live_area.hpp
 * @brief A few lines at the bottom of a terminal that change in place, while other output goes on above them.
 *
 * @code
 * microfmt::terminal_target terminal(reloco::c_fd::out());
 * microfmt::live_area area(terminal);
 * area.set(0, "building {}/{}", done, all);               // the first line
 * area.set(1, "linking {}", name);
 * area.print("warning: {}", text);                        // above them, and stays
 * microfmt::log::live_log_sink log_target(area);          // so does a log: live_log_sink.hpp
 * area.finish();                                          // the lines stay, and output goes on below them
 * @endcode
 *
 * For progress bars see `progress_line.hpp`.
 *
 * - Where the output is no terminal, `set` shows nothing: a file gets what is printed, and the lines as they are at
 *   `finish`.
 * - Lines are cut at the width of the terminal, by columns (`text_width.hpp`). They may have colors. What `set` stores
 *   is cut at `Capacity` bytes.
 * - Lines are drawn some 20 times a second at most. `draw` shows the newest at once. Without a clock
 *   (`reloco::instant`), every `set` draws.
 * - All of it may be used from several threads. Nothing else may write to the terminal meanwhile. A formatter that is
 *   called by `set` or `print` must not use the area.
 *
 * A target has `void write(string_view)` and `unsigned columns()`, 0 if it is no terminal; it knows the sequences of
 * ECMA-48 that move the cursor. It is asked for its columns each time, so it may be resized. One for a serial console
 * may say 80.
 */

#include "../formatters/text_width.hpp"
#include "../microfmt.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reloco/array.hpp>
#include <reloco/c_fd.hpp>
#include <reloco/duration.hpp>
#include <reloco/guarded_mutex.hpp>
#include <reloco/instant.hpp>
#include <reloco/lifetime.hpp>
#include <reloco/mutex.hpp>
#include <reloco/posix/terminal.hpp>
#include <reloco/span.hpp>
#include <utility>

namespace microfmt {

#if RELOCO_HAS_POSIX_OS
/** @brief A terminal behind a descriptor, or whatever else is there. */
class RELOCO_POINTER terminal_target {
public:
  explicit terminal_target(reloco::c_fd fd RELOCO_LIFETIMEBOUND) noexcept : fd_(fd) {}
  void write(microfmt::string_view text) noexcept { (void)fd_.write_all(text); }
  /** @brief 80 for a terminal that does not know. */
  [[nodiscard]] unsigned columns() const noexcept {
    const auto size = reloco::posix::get_terminal_size(fd_);
    if (!size) {
      return 0;
    }
    return size->columns == 0 ? 80 : size->columns;
  }

private:
  reloco::c_fd fd_;
};
#endif

/** @brief See the file comment. The target is borrowed. */
template <typename Target, std::size_t Lines = 4, std::size_t Capacity = 256, typename Mutex = reloco::mutex>
class live_area {
public:
  static constexpr std::size_t line_count = Lines;

  explicit live_area(Target &target RELOCO_LIFETIMEBOUND,
                     reloco::duration interval = reloco::duration::from_millis(50)) noexcept
      : state_(std::in_place, target), interval_(interval) {}
  live_area(const live_area &) = delete;
  live_area &operator=(const live_area &) = delete;
  /** @brief As `finish`. */
  ~live_area() { finish(); }

  /** @brief Changes a line; an empty text makes it go away, if no line follows. */
  template <typename... Args>
  void set(std::size_t line, microfmt::string_view format, const Args &...args) const noexcept {
    update(line, [&](const sink &out) noexcept { microfmt::format_to(out, format, args...); });
  }
  /** @brief Changes a line to what `write(const sink &)` writes. */
  template <typename Write> void update(std::size_t line, const Write &write) const noexcept {
    if (line >= Lines) {
      return;
    }
    const bool now = due();
    auto held = state_.lock();
    state &s = held.get_mut();
    line_text &text = s.lines[line];
    text.size = 0;
    write(text.as_sink());
    if (now) {
      draw(s);
    }
  }
  void clear(std::size_t line) const noexcept {
    update(line, [](const sink &) noexcept {});
  }

  /** @brief Writes a line above the area. */
  template <typename... Args> void print(microfmt::string_view format, const Args &...args) const noexcept {
    auto held = state_.lock();
    state &s = held.get_mut();
    s.hide();
    microfmt::format_to(s.out.as_sink(), format, args...);
    s.out.put("\n");
    draw(s);
  }
  /** @brief Writes text above the area, which is not shown until the text comes to the end of a line. */
  void write(microfmt::string_view text) const noexcept {
    if (text.empty()) {
      return;
    }
    auto held = state_.lock();
    state &s = held.get_mut();
    s.hide();
    s.out.put(text);
    s.open = text.back() != '\n';
    draw(s);
  }
  /** @brief A sink over `write`. */
  [[nodiscard]] sink as_sink() const & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&live_area::write>(*this); }

  /** @brief Shows the lines as they are now. */
  void draw() const noexcept {
    auto held = state_.lock();
    draw(held.get_mut());
  }
  /** @brief Leaves the lines as they are where they are, and begins with empty ones. */
  void finish() const noexcept {
    auto held = state_.lock();
    held.get_mut().finish();
  }
  /** @brief Takes all lines away. */
  void erase() const noexcept {
    auto held = state_.lock();
    state &s = held.get_mut();
    s.hide();
    s.out.flush();
    s.forget();
  }
  /** @brief Whether enough time went by since the lines were drawn, for whoever wants to save the work of making one.
   */
  [[nodiscard]] bool due() const noexcept {
#if RELOCO_DETAIL_INSTANT_HAS_NOW
    return since_start(reloco::instant::now()) >= next_.load(std::memory_order_relaxed);
#else
    return true;
#endif
  }

private:
  struct line_text {
    std::size_t size{0};
    reloco::array<char, Capacity> bytes{};

    void write(microfmt::string_view text) noexcept {
      for (const char c : text) {
        if (size == Capacity) {
          return;
        }
        const bool control = (static_cast<unsigned char>(c) < 0x20U && c != '\x1b') || c == '\x7f';
        bytes[size++] = control ? ' ' : c;
      }
    }
    [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&line_text::write>(*this); }
    [[nodiscard]] microfmt::string_view view() const & noexcept RELOCO_LIFETIMEBOUND {
      return microfmt::string_view(bytes.as_span().first(size));
    }
  };

  /** @brief Writes to the target in pieces of the size of a buffer. */
  struct RELOCO_POINTER writer {
    explicit writer(Target &t RELOCO_LIFETIMEBOUND) noexcept : target(t) {}

    [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND { return sink::to<&writer::put>(*this); }
    void put(microfmt::string_view text) noexcept {
      while (!text.empty()) {
        if (used == buffer.size()) {
          flush();
        }
        const std::size_t room = buffer.size() - used;
        const microfmt::string_view part = text.substr(0, room);
        buffer.as_span().subspan(used, part.size()).copy_from(part.as_span());
        used += part.size();
        text = text.substr(part.size());
      }
    }
    void flush() noexcept {
      if (used != 0) {
        target.write(microfmt::string_view(span<const char>(buffer.as_span().first(used))));
        used = 0;
      }
    }

    void put_cut(microfmt::string_view text, std::size_t columns) noexcept {
      terminal_scanner scanner;
      std::size_t used_columns = 0;
      bool styled = false;
      for (const char c : text) {
        const terminal_scanner::piece p = scanner.take(c);
        if (p == terminal_scanner::piece::character) {
          used_columns += static_cast<std::size_t>(scanner.width());
          if (used_columns > columns) {
            break;
          }
          put(scanner.bytes());
        } else if (p == terminal_scanner::piece::invisible) {
          put(scanner.bytes());
          styled = true;
        }
      }
      if (styled) {
        put("\x1b[0m");
      }
    }
    Target &target;
    std::size_t used{0};
    reloco::array<char, 512> buffer{};
  };

  struct RELOCO_POINTER state {
    explicit state(Target &t RELOCO_LIFETIMEBOUND) noexcept : out(t) {}

    /** @brief The number of lines up to the last one that has a text. */
    [[nodiscard]] std::size_t count() const noexcept {
      std::size_t n = Lines;
      while (n != 0 && lines[n - 1].size == 0) {
        --n;
      }
      return n;
    }
    void up() noexcept {
      if (drawn != 0) {
        const buffer_sink<16> move = microfmt::format<16>("\x1b[{}A", drawn);
        out.put(move.view());
      }
    }
    /** @brief Takes the lines off the screen; the cursor is where the first one was. */
    void hide() noexcept {
      if (drawn != 0) {
        up();
        out.put("\x1b[J");
        drawn = 0;
      }
    }
    /** @brief The cursor is at the beginning of a line, and below the area afterwards. */
    MICROFMT_NOINLINE void show(unsigned columns) noexcept {
      const std::size_t n = count();
      up();
      for (std::size_t i = 0; i < n; ++i) {
        out.put_cut(lines[i].view(), columns - 1U); // a full line would wrap on some terminals
        out.put("\x1b[K\n");
      }
      if (n < drawn) {
        out.put("\x1b[J");
      }
      drawn = n;
    }
    void finish() noexcept {
      const unsigned columns = out.target.columns();
      const std::size_t n = count();
      if (open && n != 0) {
        out.put("\n");
      }
      open = false;
      if (columns > 1) {
        show(columns);
      } else {
        for (std::size_t i = 0; i < n; ++i) {
          out.put(lines[i].view());
          out.put("\n");
        }
      }
      out.flush();
      forget();
    }
    void forget() noexcept {
      drawn = 0;
      for (line_text &l : lines) {
        l.size = 0;
      }
    }

    writer out;
    bool open{false};     // whether text above ends in the middle of a line
    std::size_t drawn{0}; // lines on the screen, above the cursor
    reloco::array<line_text, Lines> lines{};
  };

  /** @brief And writes what is in the buffer. */
  void draw(state &s) const noexcept {
    const unsigned columns = s.open ? 0 : s.out.target.columns();
    if (columns > 1) {
      s.show(columns);
    }
    s.out.flush();
#if RELOCO_DETAIL_INSTANT_HAS_NOW
    next_.store(since_start(reloco::instant::now()) + static_cast<std::uint64_t>(interval_.as_millis()),
                std::memory_order_relaxed);
#endif
  }
#if RELOCO_DETAIL_INSTANT_HAS_NOW
  [[nodiscard]] std::uint64_t since_start(reloco::instant now) const noexcept {
    return static_cast<std::uint64_t>(now.duration_since(start_).as_millis());
  }
#endif

  reloco::guarded_mutex<state, Mutex> state_;
  reloco::duration interval_;
#if RELOCO_DETAIL_INSTANT_HAS_NOW
  reloco::instant start_{reloco::instant::now()};
  mutable std::atomic<std::uint64_t> next_{0}; // milliseconds after start_
#endif
};

} // namespace microfmt
