// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/detail/assert.hpp>
#include <microfmt/detail/compat.hpp>
#include <microfmt/formatters/ansi.hpp>
#include <microfmt/formatters/base_views.hpp>
#include <microfmt/formatters/binary.hpp>
#include <microfmt/formatters/bintime.hpp>
#include <microfmt/formatters/bitfield.hpp>
#include <microfmt/formatters/can.hpp>
#include <microfmt/formatters/cbor.hpp>
#include <microfmt/formatters/checksum.hpp>
#include <microfmt/formatters/chrono.hpp>
#include <microfmt/formatters/chrono_calendar.hpp>
#include <microfmt/formatters/debug_float.hpp>
#include <microfmt/formatters/engineering.hpp>
#include <microfmt/formatters/errno.hpp>
#include <microfmt/formatters/error.hpp>
#include <microfmt/formatters/escaped.hpp>
#include <microfmt/formatters/exception.hpp>
#include <microfmt/formatters/filter_view.hpp>
#include <microfmt/formatters/fixed_point.hpp>
#include <microfmt/formatters/floating.hpp>
#include <microfmt/formatters/format_helpers.hpp>
#include <microfmt/formatters/grid_view.hpp>
#include <microfmt/formatters/hash.hpp>
#include <microfmt/formatters/hexdump.hpp>
#include <microfmt/formatters/i2c.hpp>
#include <microfmt/formatters/json.hpp>
#include <microfmt/formatters/map_view.hpp>
#include <microfmt/formatters/math.hpp>
#include <microfmt/formatters/monad.hpp>
#include <microfmt/formatters/net.hpp>
#include <microfmt/formatters/numeric_views.hpp>
#include <microfmt/formatters/pointer.hpp>
#include <microfmt/formatters/posix_time.hpp>
#include <microfmt/formatters/ranges.hpp>
#include <microfmt/formatters/register.hpp>
#include <microfmt/formatters/reloco.hpp>
#include <microfmt/formatters/reloco_debug.hpp>
#include <microfmt/formatters/reloco_json.hpp>
#include <microfmt/formatters/repeated_view.hpp>
#include <microfmt/formatters/rfc3339.hpp>
#include <microfmt/formatters/semver.hpp>
#include <microfmt/formatters/sequence_views.hpp>
#include <microfmt/formatters/source_location.hpp>
#include <microfmt/formatters/spi.hpp>
#include <microfmt/formatters/std_complex.hpp>
#include <microfmt/formatters/std_debug.hpp>
#include <microfmt/formatters/std_types.hpp>
#include <microfmt/formatters/string.hpp>
#include <microfmt/formatters/styled.hpp>
#include <microfmt/formatters/text_encoding.hpp>
#include <microfmt/formatters/tuple.hpp>
#include <microfmt/formatters/units.hpp>
#include <microfmt/formatters/uuid.hpp>
#include <microfmt/formatters/variant.hpp>
#include <microfmt/formatters/wide_string.hpp>
#include <microfmt/inspector/address_translator.hpp>
#include <microfmt/inspector/advanced_scanners.hpp>
#include <microfmt/inspector/concrete_metadata_map.hpp>
#include <microfmt/log/rate_limit.hpp>
#include <microfmt/parsing/ast_pool.hpp>
#include <microfmt/parsing/lexer.hpp>
#include <microfmt/parsing/lexer_formatters.hpp>
#include <microfmt/parsing/lexer_rules_presets.hpp>
#include <microfmt/parsing/number_parse.hpp>
#include <microfmt/parsing/number_parse_float.hpp>
#include <microfmt/parsing/operator_table.hpp>
#include <microfmt/parsing/parse_error.hpp>
#include <microfmt/parsing/stream_window.hpp>
#include <microfmt/parsing/string_pool.hpp>
#include <microfmt/parsing/string_pool_ref.hpp>
#include <microfmt/parsing/token_stream.hpp>
#include <microfmt/parsing/token_stream_formatters.hpp>
#include <microfmt/printf.hpp>
#include <microfmt/printf_stdio.hpp>
#include <microfmt/scan.hpp>
#include <microfmt/scan_float.hpp>
#include <microfmt/scan_reloco.hpp>
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
#include <microfmt/inspector/dl_elf_enumerator.hpp>
#include <microfmt/inspector/dl_symbol_resolver.hpp>
#endif
#include <microfmt/formatters/human.hpp>
#include <microfmt/formatters/redact.hpp>
#include <microfmt/formatters/text_graphics.hpp>
#include <microfmt/inspector/gdb_decoders.hpp>
#include <microfmt/inspector/gdb_encoders.hpp>
#include <microfmt/inspector/gdb_packet_metadata.hpp>
#include <microfmt/inspector/gdb_packet_recognizer.hpp>
#include <microfmt/inspector/gdb_packet_types.hpp>
#include <microfmt/inspector/gdb_register_array.hpp>
#include <microfmt/inspector/gdb_registers.hpp>
#include <microfmt/inspector/gdb_stream.hpp>
#include <microfmt/inspector/lockup_watchdog.hpp>
#include <microfmt/inspector/memory_classifier.hpp>
#include <microfmt/inspector/memory_diff.hpp>
#include <microfmt/inspector/memory_pattern_scanner.hpp>
#include <microfmt/inspector/memory_scanner.hpp>
#include <microfmt/inspector/metadata_map.hpp>
#include <microfmt/inspector/register_context.hpp>
#include <microfmt/inspector/register_view.hpp>
#include <microfmt/inspector/register_xml_printer.hpp>
#include <microfmt/inspector/remote_basic_string.hpp>
#include <microfmt/inspector/remote_binary_tree.hpp>
#include <microfmt/inspector/remote_container.hpp>
#include <microfmt/inspector/remote_forward_list.hpp>
#include <microfmt/inspector/remote_hash_table.hpp>
#include <microfmt/inspector/remote_layout_accessor.hpp>
#include <microfmt/inspector/remote_memory_diff.hpp>
#include <microfmt/inspector/remote_object.hpp>
#include <microfmt/inspector/remote_page_table_walker.hpp>
#include <microfmt/inspector/remote_smart_ptr.hpp>
#include <microfmt/inspector/remote_vector.hpp>
#include <microfmt/inspector/stack_usage.hpp>
#include <microfmt/inspector/structured.hpp>
#include <microfmt/inspector/task.hpp>
#include <microfmt/inspector/thread.hpp>
#include <microfmt/inspector/wait_graph.hpp>
#include <microfmt/markdown.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/microfmt_config.hpp>
#include <microfmt/reloco.hpp>
#include <microfmt/scratch_allocator.hpp>
#include <microfmt/sink_provider.hpp>
#include <microfmt/sinks/container_sink.hpp>
#include <microfmt/sinks/pmr_sink.hpp>
#include <microfmt/sinks/ring_buffer_sink.hpp>
#include <microfmt/sinks/stdio.hpp>
#include <microfmt/sinks/styled_sink.hpp>
#include <microfmt/sinks/tee_sink.hpp>
#include <microfmt/test.hpp>
#include <microfmt/test_main.hpp>

#if MICROFMT_HEADER_CHECK_STANDARD >= 20
#include <microfmt/coredump/arch_aarch64.hpp>
#include <microfmt/coredump/arch_arm32.hpp>
#include <microfmt/coredump/arch_arm_cortex_a.hpp>
#include <microfmt/coredump/arch_arm_cortex_m.hpp>
#include <microfmt/coredump/arch_riscv.hpp>
#include <microfmt/coredump/arch_x86_32.hpp>
#include <microfmt/coredump/arch_x86_64.hpp>
#include <microfmt/coredump/elf_core_writer.hpp>
#include <microfmt/coredump/elf_format.hpp>
#include <microfmt/coredump/framed_sink.hpp>
#include <microfmt/coredump/register_sets.hpp>
#include <microfmt/hw/itm_sink.hpp>
#include <microfmt/hw/rtt_sink.hpp>
#include <microfmt/hw/uart_sink.hpp>
#include <microfmt/log/extended_logger.hpp>
#include <microfmt/log/logger.hpp>
#include <microfmt/log/macros.hpp>
#include <microfmt/log/sink_adapter.hpp>
#include <microfmt/log/structured_sink.hpp>
#include <microfmt/sinks/android_log_sink.hpp>
#include <microfmt/sinks/async_queue_sink.hpp>
#include <microfmt/sinks/chunked_sink.hpp>
#include <microfmt/sinks/journald_native_sink.hpp>
#include <microfmt/sinks/posix_fd_sink.hpp>
#include <microfmt/sinks/ring_buffer_sink_protocol_sink.hpp>
#include <microfmt/sinks/rotating_file_sink.hpp>
#include <microfmt/sinks/socket_sink.hpp>
#include <microfmt/sinks/tizen_dlog_sink.hpp>
#include <microfmt/sinks/win_debug_sink.hpp>
#if defined(MICROFMT_COMPILE_WITH_SYSLOG)
#include <microfmt/sinks/syslog_sink.hpp>
#endif
#if defined(MICROFMT_COMPILE_WITH_SYSTEMD)
#include <microfmt/sinks/systemd_sink.hpp>
#endif
#if defined(MICROFMT_COMPILE_WITH_BOOST_ASIO)
#include <microfmt/sinks/asio_coroutine.hpp>
#include <microfmt/sinks/asio_sink.hpp>
#endif
#endif

#if defined(MICROFMT_COMPILE_WITH_BOOST_DESCRIBE)
#include <microfmt/formatters/boost_describe.hpp>
#endif

#if defined(MICROFMT_COMPILE_WITH_BOOST)
#include <microfmt/formatters/boost_containers.hpp>
#include <microfmt/formatters/boost_monad.hpp>
#include <microfmt/formatters/boost_net.hpp>
#include <microfmt/formatters/boost_system.hpp>
#include <microfmt/formatters/boost_time.hpp>
#include <microfmt/formatters/boost_values.hpp>
#endif

#if MICROFMT_HEADER_CHECK_STANDARD == 17
static_assert(RELOCO_CXX17 && !RELOCO_CXX20, "The C++17 header check must use C++17 mode.");
#elif MICROFMT_HEADER_CHECK_STANDARD == 20
static_assert(RELOCO_CXX20 && !RELOCO_CXX23, "The C++20 header check must use C++20 mode.");
#elif MICROFMT_HEADER_CHECK_STANDARD == 23
static_assert(RELOCO_CXX23, "The C++23 header check must use C++23 mode.");
#else
#error "MICROFMT_HEADER_CHECK_STANDARD must name the selected C++ standard."
#endif

#if MICROFMT_HAS_BOOST_SOURCE_LOCATION
namespace {
[[maybe_unused]] void verify_boost_source_location_formatter() {
  microfmt::buffer_sink<256> output;
  const auto location = BOOST_CURRENT_LOCATION;
  microfmt::format_to(output.as_sink(), "{} {}", location, microfmt::source_loc(location));
}
} // namespace
#endif
