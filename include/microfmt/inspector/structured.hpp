// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

/** @file structured.hpp
 * @brief Writes inspector data (`metadata_map`, `thread_info`, `task_info`) as JSON or CBOR, through reloco's
 * writers, for debugger scripts and CI to read.
 *
 * Each `write_*` function takes a `reloco::json_writer` or a `reloco::cbor_writer` and a caller-provided
 * `scratch` buffer (one property value is printed into it at a time; 128 bytes suits the built-in properties).
 * Check the writer's `finish()` afterwards for errors.
 *
 * Property values come from their `print_fn`, which prints text. The text becomes a typed value when it is a JSON
 * scalar: a number, a quoted string (decoded), `true`, `false` or `null`. Anything else, such as a state printed
 * as `RUNNING`, becomes a string. In CBOR, a number that is not a 64-bit integer stays a string. A value that
 * does not fit `scratch` is written as its truncated text.
 *
 * @code
 * microfmt::sink_data_target target(uart.as_sink());
 * reloco::json_writer w(target);
 * reloco::array<char, 128> scratch{};
 * microfmt::write_task_data(w, task, scratch.as_span());
 * // {"team_id":7,"name":"init","state":"RUNNING",...,"threads":[{"thread_id":1,...}]}
 * (void)w.finish();
 * @endcode
 *
 * The task's threads come from its thread generator, which `write_task_data` runs to the end.
 */

#include "../formatters/reloco_json.hpp"
#include "metadata_map.hpp"
#include "task.hpp"
#include "thread.hpp"

#include <reloco/cbor.hpp>
#include <reloco/json.hpp>

#include <cstddef>
#include <type_traits>

namespace microfmt {

namespace detail {

template <typename W> void write_property_text(W &w, microfmt::string_view text) noexcept {
  if (text.is_valid_utf8()) {
    w.string(text);
  } else {
    w.bytes(text.as_bytes());
  }
}

/** @brief Writes @p entry's value: its printed text, typed when it is a JSON scalar. */
template <typename W> void write_property_value(W &w, const property_entry &entry, span<char> scratch) noexcept {
  if (entry.print_fn == nullptr || !entry.val_ptr) {
    w.null();
    return;
  }
  span_sink printed(scratch);
  entry.format_value(printed.as_sink());
  const microfmt::string_view text = printed.view();
  if (printed.available() == 0) {
    write_property_text(w, text); // possibly truncated: not worth parsing
    return;
  }
  reloco::json_reader r(text);
  const auto e = r.next();
  const bool scalar = e && e->kind != reloco::data_kind::begin_array && e->kind != reloco::data_kind::begin_object;
  if (!scalar) {
    write_property_text(w, text);
    return;
  }
  const reloco::data_event value = *e;
  const auto after = r.next();
  if (!after || after->kind != reloco::data_kind::end) {
    write_property_text(w, text);
    return;
  }
  switch (value.kind) {
  case reloco::data_kind::null:
    w.null();
    return;
  case reloco::data_kind::boolean:
    w.boolean(value.boolean);
    return;
  case reloco::data_kind::integer:
    w.integer(value.as_int64());
    return;
  case reloco::data_kind::unsigned_integer:
    w.unsigned_integer(value.value);
    return;
  case reloco::data_kind::number_text:
    if constexpr (std::is_same_v<W, reloco::json_writer>) {
      w.number_text(value.text());
    } else {
      w.string(value.text());
    }
    return;
  case reloco::data_kind::text:
    if (!value.encoded) {
      w.string(value.text());
      return;
    }
    break;
  default:
    break;
  }
  // An escaped string: decode it into the part of scratch after the printed text.
  const span<char> rest = scratch.subspan(text.size());
  if (value.kind == reloco::data_kind::text) {
    if (const auto n = reloco::json_reader::decode_string(value, rest)) {
      w.string(microfmt::string_view(rest.data(), *n));
      return;
    }
  }
  write_property_text(w, text);
}

template <typename W> void write_metadata_entries(W &w, const metadata_map &map, span<char> scratch) noexcept {
  property_entry entry;
  while (map.get_next(entry)) {
    w.key(entry.key);
    write_property_value(w, entry, scratch);
  }
}

} // namespace detail

/** @brief Writes @p map as one object of its properties. */
template <typename W> void write_metadata_data(W &w, const metadata_map &map, span<char> scratch) noexcept {
  w.begin_object();
  detail::write_metadata_entries(w, map, scratch);
  w.end_object();
}

/** @brief Writes @p thread as one object: its fields, then its extended metadata. */
template <typename W> void write_thread_data(W &w, const thread_info &thread, span<char> scratch) noexcept {
  thread_info::metadata_state state;
  write_metadata_data(w, thread.make_metadata_view(state), scratch);
}

/**
 * @brief Writes @p task as one object: its fields, its extended metadata, then `threads`, an array of its
 * threads (each as `write_thread_data` writes it).
 */
template <typename W> void write_task_data(W &w, const task_info &task, span<char> scratch) noexcept {
  w.begin_object();
  task_info::metadata_state state;
  detail::write_metadata_entries(w, task.make_metadata_view(state), scratch);
  w.key("threads").begin_array();
  thread_info thread;
  while (task.get_next_thread(thread)) {
    write_thread_data(w, thread, scratch);
    thread = thread_info();
  }
  w.end_array();
  w.end_object();
}

} // namespace microfmt
