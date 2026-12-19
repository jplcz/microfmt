// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/inspector/remote_object.hpp>
#include <microfmt/microfmt.hpp>
#include <microfmt/sinks/stdio.hpp>

struct RemoteProcessInfo {
  uint32_t pid;
  microfmt::string32_ptr name;
  int32_t state;
  microfmt::compat32_ptr<uint32_t> user_flags;
};

// Define the remote structure layout
MICROFMT_REMOTE_STRUCT_BEGIN(RemoteProcessInfo)
MICROFMT_REMOTE_FIELD(pid, uint32_t)
MICROFMT_REMOTE_FIELD(name, microfmt::string32_ptr)
MICROFMT_REMOTE_FIELD(state, int32_t)
MICROFMT_REMOTE_FIELD(user_flags, microfmt::compat32_ptr<uint32_t>)
MICROFMT_REMOTE_STRUCT_END()

// Define a custom stateful address space context representing "foreign
// memory"
struct SimulatedMemorySpace {
  reloco::span<const std::byte> struct_bytes; // what reads at 0x10002000 see
  uintptr_t string_addr{0};
  reloco::string_view string_data; // what string reads at string_addr see

  struct tag {};
};

// Provide address space traits specialization
namespace microfmt {
template <> struct address_space_traits<SimulatedMemorySpace::tag> {
  using context_type = SimulatedMemorySpace;

  static bool read_bytes(const context_type &context, uintptr_t addr, microfmt::span<std::byte> dest) noexcept {
    // If reading the struct address
    if (addr == 0x10002000 && dest.size() <= context.struct_bytes.size()) {
      dest.copy_from(context.struct_bytes.first(dest.size()));
      return true;
    }
    return false;
  }

  static bool read_string(const context_type &context, uintptr_t addr, microfmt::span<char> dest, size_t &out_len,
                          bool &null_term) noexcept {
    if (addr == context.string_addr && !context.string_data.empty()) {
      const size_t len = context.string_data.size();
      const size_t copy_n = (len < dest.size()) ? len : dest.size();
      dest.first(copy_n).copy_from(reloco::span<const char>(context.string_data).first(copy_n));
      if (copy_n < dest.size()) {
        dest[copy_n] = '\0';
        out_len = copy_n;
        null_term = true;
      } else {
        out_len = dest.size();
        null_term = false;
      }
      return true;
    }
    return false;
  }
};
} // namespace microfmt

int main() {
  // Populate mock remote data layout (simulating 32-bit layout on a host)
  struct RawRemoteStruct {
    uint32_t pid;
    uint32_t name_ptr32;
    int32_t state;
    uint32_t flags_ptr32;
  } remote_instance{42,
                    0x50001000, // 32-bit pointer to string
                    1,          // Running
                    0x50002000};

  const SimulatedMemorySpace memory_sim{reloco::from_ref(remote_instance).as_bytes(), 0x50001000, "database_daemon"};

  // Create a type-erased address space reference bound to our simulated memory
  auto space = microfmt::address_space_ref::make<SimulatedMemorySpace::tag>(memory_sim);

  // Provide a scratch/work buffer (must be large enough to hold
  // sizeof(StructName) + chunk work buffer)
  reloco::array<std::byte, 256> scratch_buffer{};

  // Instantiate the non-templated remote object view using the type tag
  microfmt::remote_object_view remote_obj(0x10002000, // Remote address of the struct
                                          space, microfmt::type_tag<RemoteProcessInfo>{},
                                          reloco::span<std::byte>(scratch_buffer));

  // Format and print directly using microfmt!
  microfmt::println(MICROFMT_STRING("Process Details: {}"), remote_obj);

  // Output: Process Details: { pid: 42, name: database_daemon, state: 1,
  // user_flags: 0x50002000 }

  return 0;
}
