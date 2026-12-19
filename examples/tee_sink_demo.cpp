// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>
#include <microfmt/sinks/tee_sink.hpp>

int main() {
  microfmt::buffer_sink<32> serial;
  microfmt::buffer_sink<32> trace;
  auto output = microfmt::make_tee(serial.as_sink(), trace.as_sink());

  microfmt::format_to(output.as_sink(), "sensor={}", 42);
  microfmt::println("serial: {}\ntrace:  {}", serial.view(), trace.view());
}
