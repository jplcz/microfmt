// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstdint>
#include <cstdio>
#include <microfmt/capture/packet_summary.hpp>
#include <microfmt/formatters/reloco_histogram.hpp>
#include <microfmt/formatters/reloco_http.hpp>
#include <microfmt/formatters/reloco_net.hpp>
#include <microfmt/formatters/table.hpp>
#include <microfmt/formatters/text_diff.hpp>
#include <microfmt/i18n/messages.hpp>
#include <microfmt/inspector/panic_report.hpp>
#include <microfmt/inspector/source_locator.hpp>
#include <microfmt/log/deferred.hpp>
#include <microfmt/log/deferred_decoder.hpp>
#include <microfmt/log/encoders.hpp>
#include <microfmt/log/filter.hpp>
#include <microfmt/log/otlp.hpp>
#include <microfmt/log/scope.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/trace/chrome_trace.hpp>
#include <string_view>

namespace {

struct volatile_sink {
  volatile uint8_t dummy{0};

  void append(microfmt::string_view sv) noexcept {
    for (char c : sv) {
      dummy = static_cast<uint8_t>(c);
    }
  }

  [[nodiscard]] microfmt::sink as_sink() & noexcept RELOCO_LIFETIMEBOUND {
    return microfmt::sink::to<&volatile_sink::append>(*this);
  }
};

} // namespace

// The stack measurement finds the probes by name.
#define MF_PROBE RELOCO_UNSAFE_ATTR("only this file defines it, once") __attribute__((noinline))

extern "C" {

// ============================================================================
// microfmt Probes
// ============================================================================

MF_PROBE void probe_microfmt_0_args(void) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "Fixed panic message\n");
}

MF_PROBE void probe_microfmt_2_integers(uint32_t a, uint64_t b) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "A: 0x{:08x}, B: 0x{:016x}\n", a, b);
}

MF_PROBE void probe_microfmt_4_mixed(uint32_t code, const char *name, uintptr_t pc, void *sp) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "[#{:02x}] {}: PC=0x{:016x} SP={}\n", code, name, pc, sp);
}

MF_PROBE void probe_microfmt_8_context(uint64_t r0, uint64_t r1, uint64_t r2, uint64_t r3, uint64_t r4, uint64_t r5,
                                       uint64_t r6, uint64_t r7) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(),
                      "R0: {:016x} R1: {:016x} R2: {:016x} R3: {:016x} "
                      "R4: {:016x} R5: {:016x} R6: {:016x} R7: {:016x}\n",
                      r0, r1, r2, r3, r4, r5, r6, r7);
}

MF_PROBE void probe_stack_6_mixed_log(uint32_t timestamp, const char *module, char severity, int32_t error_code,
                                      void *caller_pc, bool is_fatal) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "[{}] {}: ({}) err={} pc={} fatal={}\n", timestamp, module, severity, error_code,
                      caller_pc, is_fatal);
}

MF_PROBE void probe_stack_10_mixed_system_state(uint8_t id, int16_t temp, uint32_t voltage, const char *sensor_name,
                                                microfmt::string_view status, bool calibrated, uint64_t uptime,
                                                void *dma_buffer, char rev_letter, uint32_t checksum) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(),
                      "ID:#{:02x} T={} V={}mV S='{}' ST='{}' CAL={} UP={} "
                      "DMA={} REV={} CS=0x{:08x}\n",
                      id, temp, voltage, sensor_name, status, calibrated, uptime, dma_buffer, rev_letter, checksum);
}

// ============================================================================
// microfmt Compile Time String Probes
// ============================================================================

MF_PROBE void probe_microfmt_compiled_0_args(void) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), MICROFMT_STRING("Fixed panic message\n"));
}

MF_PROBE void probe_microfmt_compiled_2_integers(uint32_t a, uint64_t b) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), MICROFMT_STRING("A: 0x{:08x}, B: 0x{:016x}\n"), a, b);
}

MF_PROBE void probe_microfmt_compiled_4_mixed(uint32_t code, const char *name, uintptr_t pc, void *sp) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), MICROFMT_STRING("[#{:02x}] {}: PC=0x{:016x} SP={}\n"), code, name, pc, sp);
}

MF_PROBE void probe_microfmt_compiled_8_context(uint64_t r0, uint64_t r1, uint64_t r2, uint64_t r3, uint64_t r4,
                                                uint64_t r5, uint64_t r6, uint64_t r7) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(),
                      MICROFMT_STRING("R0: {:016x} R1: {:016x} R2: {:016x} R3: {:016x} "
                                      "R4: {:016x} R5: {:016x} R6: {:016x} R7: {:016x}\n"),
                      r0, r1, r2, r3, r4, r5, r6, r7);
}

MF_PROBE void probe_stack_compiled_6_mixed_log(uint32_t timestamp, const char *module, char severity,
                                               int32_t error_code, void *caller_pc, bool is_fatal) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), MICROFMT_STRING("[{}] {}: ({}) err={} pc={} fatal={}\n"), timestamp, module,
                      severity, error_code, caller_pc, is_fatal);
}

MF_PROBE void probe_stack_compiled_10_mixed_system_state(uint8_t id, int16_t temp, uint32_t voltage,
                                                         const char *sensor_name, microfmt::string_view status,
                                                         bool calibrated, uint64_t uptime, void *dma_buffer,
                                                         char rev_letter, uint32_t checksum) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(),
                      MICROFMT_STRING("ID:#{:02x} T={} V={}mV S='{}' ST='{}' CAL={} UP={} "
                                      "DMA={} REV={} CS=0x{:08x}\n"),
                      id, temp, voltage, sensor_name, status, calibrated, uptime, dma_buffer, rev_letter, checksum);
}

// ============================================================================
// libc snprintf Probes (Identical Scenarios)
// ============================================================================

MF_PROBE void probe_libc_snprintf_0_args(void) {
  // The libc baseline the microfmt probes are measured against: snprintf as C code calls it.
  RELOCO_UNSAFE("snprintf writes at most sizeof(buf) bytes, terminator included") {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Fixed panic message\n");
  }
}

MF_PROBE void probe_libc_snprintf_2_integers(uint32_t a, uint64_t b) {
  // The libc baseline the microfmt probes are measured against: snprintf as C code calls it.
  RELOCO_UNSAFE("snprintf writes at most sizeof(buf) bytes, terminator included") {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "A: 0x%08x, B: 0x%016llx\n", static_cast<unsigned int>(a),
                  static_cast<unsigned long long>(b));
  }
}

MF_PROBE void probe_libc_snprintf_4_mixed(uint32_t code, const char *name, uintptr_t pc, void *sp) {
  // The libc baseline the microfmt probes are measured against: snprintf as C code calls it.
  RELOCO_UNSAFE("snprintf writes at most sizeof(buf) bytes, terminator included") {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "[#%02x] %s: PC=0x%016llx SP=%p\n", static_cast<unsigned int>(code), name,
                  static_cast<unsigned long long>(pc), sp);
  }
}

MF_PROBE void probe_libc_snprintf_8_context(uint64_t r0, uint64_t r1, uint64_t r2, uint64_t r3, uint64_t r4,
                                            uint64_t r5, uint64_t r6, uint64_t r7) {
  // The libc baseline the microfmt probes are measured against: snprintf as C code calls it.
  RELOCO_UNSAFE("snprintf writes at most sizeof(buf) bytes, terminator included") {
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "R0: %016llx R1: %016llx R2: %016llx R3: %016llx "
                  "R4: %016llx R5: %016llx R6: %016llx R7: %016llx\n",
                  static_cast<unsigned long long>(r0), static_cast<unsigned long long>(r1),
                  static_cast<unsigned long long>(r2), static_cast<unsigned long long>(r3),
                  static_cast<unsigned long long>(r4), static_cast<unsigned long long>(r5),
                  static_cast<unsigned long long>(r6), static_cast<unsigned long long>(r7));
  }
}

MF_PROBE void probe_libc_snprintf_6_mixed_log(uint32_t timestamp, const char *module, char severity, int32_t error_code,
                                              void *caller_pc, bool is_fatal) {
  // The libc baseline the microfmt probes are measured against: snprintf as C code calls it.
  RELOCO_UNSAFE("snprintf writes at most sizeof(buf) bytes, terminator included") {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "[%u] %s: (%c) err=%d pc=%p fatal=%s\n", timestamp, module, severity, error_code,
                  caller_pc, is_fatal ? "true" : "false");
  }
}

MF_PROBE void probe_libc_snprintf_10_mixed_system_state(uint8_t id, int16_t temp, uint32_t voltage,
                                                        const char *sensor_name, const char *status_cstr,
                                                        bool calibrated, uint64_t uptime, void *dma_buffer,
                                                        char rev_letter, uint32_t checksum) {
  // The libc baseline the microfmt probes are measured against: snprintf as C code calls it.
  RELOCO_UNSAFE("snprintf writes at most sizeof(buf) bytes, terminator included") {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "ID:#%02x T=%d V=%umV S='%s' ST='%s' CAL=%s UP=%llu DMA=%p "
                  "REV=%c CS=0x%08x\n",
                  id, temp, voltage, sensor_name, status_cstr, calibrated ? "true" : "false",
                  static_cast<unsigned long long>(uptime), dma_buffer, rev_letter, checksum);
  }
}

// ============================================================================
// Larger features: their buffers belong to the caller or to an object, not to the stack
// ============================================================================

using probe_histogram = reloco::histogram<3, 32>;

MF_PROBE void probe_microfmt_histogram(const probe_histogram &h) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "{} {:db}\n", h, h);
}

MF_PROBE void probe_microfmt_table(reloco::span<const reloco::string_view> names) {
  volatile_sink vs;
  static constexpr reloco::array<microfmt::table_column, 2> columns{{{"n"}, {"name"}}};
  const auto view = microfmt::table(
      columns, names, [](const reloco::string_view &row, std::size_t c, const microfmt::sink &out) noexcept {
        if (c == 0) {
          microfmt::format_to(out, "{}", row.size());
        } else {
          out.write(row);
        }
      });
  microfmt::format_to(vs.as_sink(), "{:u}", view);
}

MF_PROBE void probe_microfmt_text_diff(const microfmt::text_diff &diff) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "{} {:s30}", diff, diff);
}

MF_PROBE void probe_microfmt_packet(reloco::span<const std::byte> bytes) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "{} {}", microfmt::capture::ethernet_summary(bytes),
                      microfmt::capture::usb_setup_summary(bytes));
}

MF_PROBE std::size_t probe_microfmt_encoders(reloco::span<char> out, const microfmt::log::log_msg &msg,
                                             microfmt::log::wall_clock clock) {
  const microfmt::log::syslog5424_encoder syslog{};
  return microfmt::log::line_encoder{clock}(out, msg).size() + microfmt::log::json_encoder{}(out, msg).size() +
         microfmt::log::cbor_encoder{}(out, msg).size() + syslog(out, msg).size() +
         microfmt::log::encode_otlp_record(out, msg, clock).size();
}

MF_PROBE bool probe_microfmt_filter(const microfmt::log::level_filter<> &filter, reloco::string_view text) {
  return filter.set(text).has_value() && filter.enabled(text, microfmt::log::level::info);
}

MF_PROBE void probe_microfmt_trace(microfmt::trace::chrome_trace<> &trace, reloco::instant at,
                                   reloco::string_view name) {
  trace.begin(at, {1, 2}, name, microfmt::log::field("a", 1), microfmt::log::field("b", name));
  trace.end(at, {1, 2});
}

MF_PROBE void probe_microfmt_source_frames(const microfmt::source_locator &debug, std::uint64_t address,
                                           reloco::span<microfmt::source_frame> work) {
  volatile_sink vs;
  for (const microfmt::source_frame &f : debug.frames(address, work)) {
    microfmt::format_to(vs.as_sink(), "{:d}", f);
  }
}

MF_PROBE void probe_microfmt_translate(const microfmt::i18n::mo_file &catalog, unsigned n) {
  volatile_sink vs;
  microfmt::i18n::translate_plural_to(vs.as_sink(), catalog, n, MICROFMT_PLURAL("{} file", "{} files"), n);
}

// Runs when little stack may be left.
MF_PROBE bool probe_microfmt_panic(const microfmt::sink &out, const microfmt::panic::progress &state,
                                   reloco::string_view why, const microfmt::panic::backtrace_section &trace,
                                   const microfmt::panic::stack_section &stack,
                                   const microfmt::panic::log_section &log) {
  return microfmt::panic::print_report(out, state, {why}, trace, stack, log);
}

struct probe_output {
  void write(microfmt::string_view s) const noexcept {
    volatile_sink vs;
    vs.as_sink().write(s);
  }
};
MF_PROBE void probe_microfmt_deferred(const microfmt::log::deferred_logger<probe_output> &log, int a, double b,
                                      const char *c) {
  MICROFMT_DEFER_INFO(log, "{} {} {}", a, b, c);
}
MF_PROBE bool probe_microfmt_deferred_decode(const microfmt::log::deferred_messages &messages,
                                             const microfmt::log::deferred_frame &frame,
                                             microfmt::log::deferred_record &record) {
  volatile_sink vs;
  microfmt::format_to(vs.as_sink(), "{:l}", record);
  return messages.read(frame, record).has_value();
}

} // extern "C"
