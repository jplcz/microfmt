// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// microfmt-decode PROGRAM [LOG]: prints what a device sent by log/deferred.hpp. PROGRAM is the ELF file that runs on
// the device; LOG is a file or a device, standard input without it.

#include <microfmt/log/deferred_decoder.hpp>
#include <microfmt/sinks/stdio.hpp>
#include <reloco/array.hpp>
#include <reloco/c_file.hpp>
#include <reloco/string.hpp>
#include <reloco/vector.hpp>

#include <cstdio>

namespace {

namespace log = microfmt::log;

microfmt::sink errors() { return microfmt::stderr_sink(); }

reloco::result<reloco::owned_c_file> open_file(microfmt::string_view path) {
  const auto name = reloco::string::try_create(path);
  if (!name) {
    return reloco::unexpected(name.error());
  }
  return reloco::owned_c_file::open(*name, reloco::c_file_mode::read);
}

/** Reads up to the next zero, which ends each record: to wait for more would hold records of a device back. */
reloco::result<microfmt::string_view> read_some(reloco::c_file from, reloco::span<char> buffer RELOCO_LIFETIMEBOUND) {
  std::size_t n = 0;
  while (n < buffer.size()) {
    const auto got = from.read(buffer.subspan(n, 1).as_writable_bytes()); // stdio has a buffer of its own
    if (!got) {
      return reloco::unexpected(got.error());
    }
    if (*got == 0 || buffer[n++] == '\0') {
      break;
    }
  }
  return microfmt::string_view(reloco::span<const char>(buffer.first(n)));
}

int decode(microfmt::string_view program, reloco::c_file input) {
  const auto elf = open_file(program);
  if (!elf) {
    microfmt::println(errors(), "microfmt-decode: cannot open {}", program);
    return 1;
  }
  reloco::vector<char> file;
  const bool complete = elf->borrow().read_to_end(file).has_value();
  const auto bytes = reloco::span<const char>(file).as_bytes();
  reloco::vector<log::deferred_entry> index;
  if (!complete || !index.try_resize(log::deferred_messages::count(bytes))) {
    microfmt::println(errors(), "microfmt-decode: cannot read {}", program);
    return 1;
  }
  const auto messages = log::deferred_messages::open(bytes, reloco::span<log::deferred_entry>(index));
  if (!messages) {
    microfmt::println(errors(), "microfmt-decode: {}: {}", program,
                      messages.error() == reloco::error::not_found
                          ? "has no deferred messages"
                          : "two messages have the same id: change one a little");
    return 1;
  }

  reloco::array<char, 512> buffer{};
  log::deferred_stream stream;
  log::deferred_record record;
  std::size_t damaged = 0;
  const reloco::c_file terminal = reloco::c_file::out();
  for (;;) {
    const auto part = read_some(input, buffer.as_span());
    if (!part || part->empty()) {
      return part ? 0 : 1;
    }
    stream.feed(*part, [&](const log::deferred_frame &f) {
      const microfmt::sink out = microfmt::stdout_sink();
      if (f.missing != 0) {
        microfmt::println(out, "--- {} records are missing ---", f.missing);
      }
      if (messages->read(f, record)) {
        microfmt::println(out, "{:l}", record);
      } else {
        microfmt::println(out, "--- a record of another program: is {} the one that runs? ---", program);
      }
    });
    if (stream.damaged() != damaged) {
      damaged = stream.damaged();
      microfmt::println(errors(), "microfmt-decode: damaged data");
    }
    (void)terminal.flush();
  }
}

} // namespace

int main(int argc, char **argv) {
  RELOCO_UNSAFE("argv has argc strings, and stdin is open") {
    if (argc != 2 && argc != 3) {
      microfmt::println(errors(), "usage: microfmt-decode PROGRAM [LOG]\n"
                                  "Prints the log that a device sent by microfmt/log/deferred.hpp. PROGRAM is its ELF\n"
                                  "file; the log is read from standard input if LOG is not given.");
      return 2;
    }
    const microfmt::string_view program(argv[1]);
    if (argc == 2) {
      return decode(program, reloco::c_file::from_raw(stdin));
    }
    const auto input = open_file(argv[2]);
    if (!input) {
      microfmt::println(errors(), "microfmt-decode: cannot open {}", argv[2]);
      return 1;
    }
    return decode(program, input->borrow());
  }
}
