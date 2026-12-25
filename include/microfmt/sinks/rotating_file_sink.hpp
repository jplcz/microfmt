// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file rotating_file_sink.hpp
 * @brief File sink that rotates to numbered backups once a size limit is reached.
 *
 * Why: a log file that only grows eventually fills the disk. Rotation keeps
 * the newest `max_files` generations: `app.log` is the current file,
 * `app.log.1` the previous one, `app.log.2` the one before, and so on; the
 * oldest is overwritten.
 *
 * How: construct with a path, a size limit in bytes and the number of backups
 * to keep, then write through `as_sink()`. Before a write that would push the
 * current file past the limit, the sink closes it, renames the backups
 * (`.1` -> `.2`, ...) and opens a fresh file. A single write larger than the
 * limit is written whole into a fresh file, never split. Writes go through
 * `basic_fd_sink`, so it inherits its short-write and drop accounting.
 * Not thread-safe: wrap it in a lock if several threads write.
 *
 * `basic_rotating_file_sink<System>` uses the system traits of `reloco::basic_c_fd` (see `reloco/c_fd.hpp`), plus
 * two more calls a kernel or a test can supply:
 *
 * @code
 * // Renames from to to, replacing to (both NUL-terminated). May be RELOCO_UNSAFE (it takes raw pointers).
 * static reloco::result<void> rename(const char *from, const char *to) noexcept;
 * // The size of the open file fd in bytes.
 * static reloco::result<std::size_t> file_size(int fd) noexcept;
 * @endcode
 *
 * `rotating_file_sink` is the POSIX one (`RELOCO_HAS_POSIX_FD`).
 */

#include "../microfmt.hpp"
#include "posix_fd_sink.hpp"
#include <cstddef>
#include <cstdint>
#include <reloco/c_fd.hpp>
#include <reloco/optional.hpp>

#if RELOCO_HAS_POSIX_FD
#include <cerrno>
#include <cstdio>
#include <reloco/error_errno.hpp>
#include <sys/stat.h>
#endif

namespace microfmt {

#if RELOCO_HAS_POSIX_FD
/** @brief The POSIX system for `basic_rotating_file_sink`: `posix_fd_system`, `rename(3)` and `fstat(2)`. */
struct rotating_posix_system : reloco::posix_fd_system {
  RELOCO_UNSAFE("callers pass NUL-terminated paths")
  static reloco::result<void> rename(const char *from, const char *to) noexcept {
    RELOCO_UNSAFE("callers pass NUL-terminated paths") {
      if (std::rename(from, to) != 0) {
        return reloco::unexpected(reloco::from_errno(errno));
      }
      return {};
    }
  }

  static reloco::result<std::size_t> file_size(int fd) noexcept {
    struct stat st{};
    int status = 0;
    RELOCO_UNSAFE("fstat fills st") { status = ::fstat(fd, &st); }
    if (status != 0) {
      return reloco::unexpected(reloco::from_errno(errno));
    }
    return static_cast<std::size_t>(st.st_size);
  }
};
#endif

/** @brief Size-rotating file sink; @p PathCapacity bounds the path length (backup suffix included). */
template <typename System, std::size_t PathCapacity = 256> class basic_rotating_file_sink {
  static_assert(PathCapacity > 16, "PathCapacity must hold a path plus a numeric suffix");

public:
  using owned_fd_type = reloco::basic_owned_c_fd<System>;

  /**
   * @param path File to write; truncated if longer than `PathCapacity - 12`.
   * @param max_bytes Rotate before a write that would exceed this many bytes (non-zero).
   * @param max_backups Number of numbered backups to keep (at least 1).
   */
  basic_rotating_file_sink(string_view path, std::size_t max_bytes, unsigned max_backups) noexcept
      : max_bytes_(max_bytes), max_backups_(max_backups == 0 ? 1U : max_backups) {
    base_.as_sink().write(path.substr(0, PathCapacity - 12));
    open_current();
  }

  basic_rotating_file_sink(const basic_rotating_file_sink &) = delete;
  basic_rotating_file_sink &operator=(const basic_rotating_file_sink &) = delete;
  ~basic_rotating_file_sink() = default;

  /** @brief Returns a type-erased `microfmt::sink` view over this instance. */
  [[nodiscard]] sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return sink::to<&basic_rotating_file_sink::write>(*this);
  }

  /** @brief Appends @p data, rotating first when it would exceed the size limit. */
  void write(string_view data) noexcept {
    if (data.empty()) {
      return;
    }
    if (file_ && size_ > 0 && size_ + data.size() > max_bytes_) {
      rotate();
    }
    if (!file_) {
      dropped_ += data.size();
      return;
    }
    basic_fd_sink<System> out(file_->borrow());
    out.write(data);
    dropped_ += out.dropped_bytes();
    size_ += data.size() - out.dropped_bytes();
  }

  /** @brief True while a file is open for writing. */
  [[nodiscard]] bool is_open() const noexcept { return file_.has_value(); }

  /** @brief Bytes lost to write errors or to a file that could not be opened. */
  [[nodiscard]] std::size_t dropped_bytes() const noexcept { return dropped_; }

  /** @brief Bytes in the current file. */
  [[nodiscard]] std::size_t current_size() const noexcept { return size_; }

private:
  // Fills @p out with "<base>" or "<base>.<n>" and a terminating NUL; false when that does not fit.
  [[nodiscard]] bool name_for(unsigned n, buffer_sink<PathCapacity> &out) const noexcept {
    const auto s = out.as_sink();
    s.write(base_.view());
    if (n > 0) {
      microfmt::format_to(s, ".{}", n);
    }
    s.write(string_view("\0", 1));
    const string_view name = out.view();
    return !name.empty() && name.back() == '\0';
  }

  void open_current() noexcept {
    file_.reset();
    size_ = 0;
    buffer_sink<PathCapacity> name;
    if (!name_for(0, name)) {
      return;
    }
    reloco::fd_open_options options;
    options.append = true;
    options.create = true;
    options.permissions = 0644;
    reloco::result<int> fd = reloco::unexpected(reloco::error::io_error);
    RELOCO_UNSAFE("name_for ended the name with a NUL inside the buffer, which outlives the call") {
      fd = System::open(name.view().data(), options);
    }
    if (!fd) {
      return;
    }
    RELOCO_UNSAFE("System::open returned a new descriptor that only file_ will close") {
      file_.emplace(owned_fd_type::from_raw(*fd));
    }
    const reloco::result<std::size_t> size = System::file_size(*fd);
    size_ = size ? *size : 0;
  }

  void rotate() noexcept {
    file_.reset(); // closes the current file
    for (unsigned n = max_backups_; n >= 1; --n) {
      buffer_sink<PathCapacity> from;
      buffer_sink<PathCapacity> to;
      if (!name_for(n - 1, from) || !name_for(n, to)) {
        continue;
      }
      RELOCO_UNSAFE("name_for ended both names with a NUL inside their buffers, which outlive the call") {
        (void)System::rename(from.view().data(), to.view().data()); // a missing generation is fine
      }
    }
    open_current();
  }

  buffer_sink<PathCapacity> base_;
  std::size_t max_bytes_{0};
  unsigned max_backups_{1};
  reloco::optional<owned_fd_type> file_;
  std::size_t size_{0};
  std::size_t dropped_{0};
};

#if RELOCO_HAS_POSIX_FD
/** @brief `basic_rotating_file_sink` over POSIX files. */
template <std::size_t PathCapacity = 256>
using rotating_file_sink = basic_rotating_file_sink<rotating_posix_system, PathCapacity>;
#endif

} // namespace microfmt
