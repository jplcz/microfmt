// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <cstdint>
#include <microfmt/inspector/address_space.hpp>
#include <microfmt/inspector/compat32.hpp>
#include <microfmt/sinks/stdio.hpp>

// ============================================================================
// User-Defined Foreign Address Space (e.g., Guest VM / Tracer Sandbox)
// ============================================================================

struct simulated_guest_space_tag {};

// The guest's memory; a guest address is an offset into it.
struct simulated_guest_context {
  uint32_t vm_id;
  microfmt::span<const uint8_t> memory;
};

template <> struct microfmt::address_space_traits<simulated_guest_space_tag> {
  using context_type = simulated_guest_context;

  static bool read_bytes(const context_type &context, uintptr_t addr, microfmt::span<std::byte> dest) noexcept {
    // Boundary check within simulated memory window
    if (addr == 0 || addr > context.memory.size() || dest.size() > context.memory.size() - addr)
      return false;
    dest.copy_from(context.memory.subspan(addr, dest.size()).as_bytes());
    return true;
  }

  static bool read_string(const context_type &context, uintptr_t addr, microfmt::span<char> dest, size_t &out_len,
                          bool &null_term) noexcept {
    if (addr == 0 || dest.empty() || addr >= context.memory.size())
      return false;
    const microfmt::span<const uint8_t> src = context.memory.subspan(addr);
    const size_t limit = dest.size() < src.size() ? dest.size() : src.size();
    for (size_t i = 0; i < limit; ++i) {
      dest[i] = static_cast<char>(src[i]);
      if (dest[i] == '\0') {
        out_len = i;
        null_term = true;
        return true;
      }
    }
    out_len = limit;
    null_term = false;
    return true;
  }
};

// ============================================================================
// Data Structures (Native & 32-bit Compact)
// ============================================================================

struct alignas(8) NativeHostTask {
  uint64_t task_id;
  uint32_t flags;
  uintptr_t name; // an address in the task's space: bytes read from there cannot make a pointer
};
RELOCO_FROM_BYTES(NativeHostTask);

template <> struct microfmt::formatter<NativeHostTask> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const NativeHostTask &task, const sink &out) const noexcept {
    microfmt::format_to(out, "NativeHostTask(id={}, flags={:#x}, name_ptr={:#x})", task.task_id, task.flags, task.name);
  }
};

struct alignas(4) Compat32GuestTask {
  uint32_t task_id;
  uint16_t priority;
  uint16_t state_flags;
  microfmt::compat32_ptr<const char> comm_name;
  microfmt::compat32_ptr<void> stack_base;
};

RELOCO_FROM_BYTES(Compat32GuestTask);

static_assert(sizeof(Compat32GuestTask) == 16, "Compat32GuestTask must be 16 bytes");
static_assert(alignof(Compat32GuestTask) == 4, "Compat32GuestTask must be 4-byte aligned");

template <> struct microfmt::formatter<Compat32GuestTask> {
  constexpr void parse(format_parse_context &) noexcept {}

  void format(const Compat32GuestTask &task, const sink &out) const noexcept {
    microfmt::format_to(out, "Compat32GuestTask(id={}, prio={}, flags={:#x}, comm={}, stack={})", task.task_id,
                        task.priority, task.state_flags, task.comm_name, task.stack_base);
  }
};

// ============================================================================
// Main Demonstration
// ============================================================================

int main() {
  microfmt::println("=========================================================="
                    "======================");
  microfmt::println("         microfmt Type-Erased Address Space & Compat32 Demo");
  microfmt::println("=========================================================="
                    "======================");

  // --------------------------------------------------------------------------
  // Scenario A: Stateless Local Host Address Space
  // --------------------------------------------------------------------------
  // The local space reads any host address it is given: the demo hands it addresses of its own live objects.
  RELOCO_UNSAFE("reads the demo's own live objects through the local address space") {
    constexpr microfmt::string_view local_task_name = "kworker/u16:2"; // a literal: NUL-terminated
    const NativeHostTask local_task{10024, 0x0004'0001, reinterpret_cast<uintptr_t>(local_task_name.data())};

    microfmt::address_space_ref host_space(microfmt::local_space_tag{});

    alignas(alignof(NativeHostTask)) microfmt::array<std::byte, sizeof(NativeHostTask)> host_task_scratch{};
    microfmt::array<char, 32> host_str_scratch{};

    microfmt::remote_ref<NativeHostTask> host_task_ref(reinterpret_cast<uintptr_t>(&local_task), host_space,
                                                       microfmt::span<std::byte>(host_task_scratch));
    microfmt::remote_string_view host_name_ref(reinterpret_cast<uintptr_t>(local_task_name.data()), host_space,
                                               microfmt::span<char>(host_str_scratch));

    microfmt::println("\n[1. Host Local Space (Stateless)]");
    microfmt::println("Task Object  : {}", host_task_ref);
    microfmt::println("Task Comm    : {}", host_name_ref);
  }

  // --------------------------------------------------------------------------
  // Scenario B: Stateful Foreign Simulated Guest Space with 32-bit Types
  // --------------------------------------------------------------------------

  alignas(16) microfmt::array<uint8_t, 1024> simulated_ram{};
  const microfmt::span<uint8_t> ram(simulated_ram);

  // Place guest string, with its terminator, at guest relative address 0x0000'0080
  constexpr microfmt::string_view guest_comm = "init_service32";
  ram.subspan(0x80, guest_comm.size()).as_writable_bytes().copy_from(microfmt::span<const char>(guest_comm).as_bytes());

  // Place 32-bit guest struct at guest relative address 0x0000'0100
  Compat32GuestTask guest_task{};
  guest_task.task_id = 1;
  guest_task.priority = 100;
  guest_task.state_flags = 0x0002;
  guest_task.comm_name = microfmt::compat32_ptr<const char>(0x0000'0080);
  guest_task.stack_base = microfmt::compat32_ptr<void>(0x0040'0000);
  ram.subspan(0x100, sizeof(guest_task)).as_writable_bytes().copy_from(reloco::from_ref(guest_task).as_bytes());

  const simulated_guest_context guest_ctx{.vm_id = 42, .memory = ram};
  microfmt::address_space_ref guest_space(simulated_guest_space_tag{}, guest_ctx);

  alignas(alignof(Compat32GuestTask)) microfmt::array<std::byte, sizeof(Compat32GuestTask)> guest_task_scratch{};
  microfmt::array<char, 16> guest_str_scratch{}; // Small 16-byte chunk buffer

  microfmt::remote_ref<Compat32GuestTask> guest_task_ref(0x100, guest_space,
                                                         microfmt::span<std::byte>(guest_task_scratch));

  microfmt::println("\n[2. Simulated Guest Space (Stateful & Compat32)]");
  microfmt::println("Guest Struct : {}", guest_task_ref);

  // Dereference the 32-bit string pointer loaded from guest struct
  auto staged_guest_task = guest_task_ref.load();
  if (staged_guest_task) {
    auto remote_comm_view = microfmt::make_remote_string32(staged_guest_task->comm_name, guest_space,
                                                           microfmt::span<char>(guest_str_scratch));
    microfmt::println("Resolved Comm: {}", remote_comm_view);
  }

  // --------------------------------------------------------------------------
  // Scenario C: Fault Handling & Safety Boundaries
  // --------------------------------------------------------------------------
  microfmt::println("\n[3. Fault & Boundary Protections]");

  // Null pointer inspect
  microfmt::remote_ref<Compat32GuestTask> null_task_ref(0, guest_space, microfmt::span<std::byte>(guest_task_scratch));
  microfmt::remote_string_view null_str_ref(0, guest_space, microfmt::span<char>(guest_str_scratch));
  microfmt::println("Null Struct  : {}", null_task_ref);
  microfmt::println("Null String  : {}", null_str_ref);

  // Out of bounds address inspect (limit is 1024)
  microfmt::remote_ref<Compat32GuestTask> fault_task_ref(0x2000, guest_space,
                                                         microfmt::span<std::byte>(guest_task_scratch));
  microfmt::remote_string_view fault_str_ref(0x2000, guest_space, microfmt::span<char>(guest_str_scratch));
  microfmt::println("Fault Struct : {}", fault_task_ref);
  microfmt::println("Fault String : {}", fault_str_ref);

  return 0;
}
