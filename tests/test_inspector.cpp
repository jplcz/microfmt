// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>
#include <microfmt/inspector/address_translator.hpp>
#include <microfmt/inspector/elf_enumerator.hpp>
#include <microfmt/inspector/exception_frame.hpp>
#include <microfmt/inspector/fp_unwinder.hpp>
#include <reloco/cell.hpp>
#include <microfmt/inspector/hybrid_unwinder.hpp>
#include <microfmt/inspector/memory_classifier.hpp>
#include <microfmt/inspector/memory_scanner.hpp>
#include <microfmt/inspector/register_context.hpp>
#include <microfmt/inspector/register_view.hpp>
#include <microfmt/inspector/remote_binary_tree.hpp>
#include <microfmt/inspector/remote_diagnostics.hpp>
#include <microfmt/inspector/remote_forward_list.hpp>
#include <microfmt/inspector/remote_hash_table.hpp>
#include <microfmt/inspector/remote_smart_ptr.hpp>
#include <microfmt/inspector/remote_vector.hpp>
#include <microfmt/inspector/symbol_resolver.hpp>
#include <microfmt/inspector/unwind_hint.hpp>
#include <reloco/unique_ptr.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

// An object's address, and the address of a span's first element (Rust's `ptr as usize`).
template <typename T> uintptr_t address_of(const T &object) noexcept {
  return reinterpret_cast<uintptr_t>(std::addressof(object));
}
template <typename T> uintptr_t data_address(microfmt::span<T> items) noexcept {
  return reinterpret_cast<uintptr_t>(items.data());
}
// Counts a call through a shared context.
template <typename T> void bump(const reloco::cell<T> &counter) noexcept { counter.set(counter.get() + 1); }

struct stateless_translator_tag {};
struct stateful_translator_tag {};
struct stateless_classifier_tag {};
struct stateful_classifier_tag {};
struct scanner_space_tag {};
struct writable_space_tag {};
struct scanner_symbol_tag {};
struct test_exception_frame_tag {};

struct test_exception_frame_context {
  uintptr_t pc;
  reloco::cell<size_t> decode_calls{0};
};

struct translator_context {
  uintptr_t virtual_base;
  uintptr_t physical_base;
  size_t size;
  uint8_t space_id;
  reloco::cell<size_t> calls{0};
  reloco::cell<uintptr_t> last_virtual_address{0};
};

struct classifier_context {
  microfmt::span<const microfmt::memory_region_info> regions;
  reloco::cell<size_t> calls{0};
  reloco::cell<uintptr_t> last_virtual_address{0};
};

struct scanner_space_context {
  uintptr_t virtual_base;
  microfmt::span<const uint8_t> data;
  reloco::cell<size_t> read_calls{0};
  reloco::cell<size_t> largest_read{0};
  reloco::cell<uintptr_t> last_read_address{0};
  uintptr_t expected_read_buffer{0};
  reloco::cell<bool> used_external_read_buffer{true};
};

struct writable_space_context {
  uintptr_t virtual_base;
  microfmt::span<uint8_t> data;
  reloco::cell<bool> reject_writes{false};
  reloco::cell<size_t> write_calls{0};
};

struct address_sequence {
  microfmt::span<const uintptr_t> addresses;
  reloco::cell<size_t> index{0};
};

struct scanner_symbol_context {
  uintptr_t data_address;
  uintptr_t code_address;
  uintptr_t expected_scratch;
  size_t expected_scratch_size;
  uintptr_t expected_raw_symbol;
  reloco::cell<size_t> calls{0};
  reloco::cell<bool> used_external_scratch{true};
  reloco::cell<bool> used_external_raw_symbol{true};
};

struct stateful_list_tag {};

struct stateful_list_context {
  uintptr_t head;
  int adjustment;
  reloco::cell<size_t> head_calls{0};
  reloco::cell<size_t> next_calls{0};
  reloco::cell<size_t> format_calls{0};
};

template <> struct microfmt::remote_forward_list_traits<stateful_list_tag> {
  using context_type = stateful_list_context;

  static bool get_head_node(const context_type &context, uintptr_t, microfmt::address_space_ref,
                            microfmt::span<std::byte>, uintptr_t &out_node) noexcept {
    bump(context.head_calls);
    out_node = context.head;
    return true;
  }

  static bool get_next_node(const context_type &context, microfmt::address_space_ref space, microfmt::span<std::byte>,
                            uintptr_t node, uintptr_t &out_next) noexcept {
    bump(context.next_calls);
    return static_cast<bool>(space.read(node, out_next));
  }

  static bool format_node_element(const context_type &context, microfmt::address_space_ref space,
                                  microfmt::span<std::byte>, uintptr_t node, const microfmt::sink &out) noexcept {
    bump(context.format_calls);
    int value = 0;
    if (!space.read(node + sizeof(uintptr_t), value))
      return false;
    microfmt::formatter<int>().format(value + context.adjustment, out);
    return true;
  }
};

struct test_hint_registry_tag {};
struct test_hint_registry_context {
  microfmt::unwind_hint hint;
  reloco::cell<size_t> calls{0};
};

template <> struct microfmt::unwind_hint_registry_traits<test_hint_registry_tag> {
  using context_type = test_hint_registry_context;

  static bool find_hint(const context_type &context, uintptr_t pc, microfmt::unwind_hint &out_hint) noexcept {
    bump(context.calls);
    if (!context.hint.contains(pc))
      return false;
    out_hint = context.hint;
    return true;
  }
};

struct test_elf_enumerator_tag {};
struct test_elf_enumerator_context {
  microfmt::elf_image_info image;
  reloco::cell<size_t> enumerate_calls{0};
  reloco::cell<size_t> find_calls{0};
};

template <> struct microfmt::elf_image_enumerator_traits<test_elf_enumerator_tag> {
  using context_type = test_elf_enumerator_context;

  static bool enumerate(const context_type &context, microfmt::span<microfmt::elf_image_info> output,
                        size_t &count) noexcept {
    bump(context.enumerate_calls);
    count = 0;
    if (output.empty())
      return true;
    output.front() = context.image;
    count = 1;
    return true;
  }

  static bool find_by_pc(const context_type &context, uintptr_t pc, microfmt::elf_image_info &out_info) noexcept {
    bump(context.find_calls);
    if (!context.image.contains(pc))
      return false;
    out_info = context.image;
    return true;
  }
};

struct test_exception_matcher_tag {};
struct test_exception_matcher_context {
  uintptr_t expected_pc;
  uintptr_t trap_frame;
  reloco::cell<size_t> calls{0};
};

template <> struct microfmt::exception_matcher_traits<test_exception_matcher_tag> {
  using context_type = test_exception_matcher_context;

  static bool match_trap_frame(const context_type &context, uintptr_t, uintptr_t pc, uintptr_t &out_address) noexcept {
    bump(context.calls);
    if (pc != context.expected_pc)
      return false;
    out_address = context.trap_frame;
    return true;
  }
};

static_assert(!std::is_constructible_v<microfmt::unwind_hint_registry_ref, test_hint_registry_tag,
                                       test_hint_registry_context &&>);
static_assert(!std::is_constructible_v<microfmt::elf_image_enumerator_ref, test_elf_enumerator_tag,
                                       test_elf_enumerator_context &&>);
static_assert(!std::is_constructible_v<microfmt::exception_matcher_ref, test_exception_matcher_tag,
                                       test_exception_matcher_context &&>);
bool next_address(const address_sequence &context, uintptr_t &out_address) noexcept {
  const size_t i = context.index.get();
  if (i >= context.addresses.size())
    return false;
  out_address = context.addresses[i];
  context.index.set(i + 1);
  return true;
}

struct address_sequence_tag {};

template <> struct microfmt::address_source_traits<address_sequence_tag> {
  using context_type = address_sequence;

  static bool next(const context_type &context, uintptr_t &out_address) noexcept {
    return next_address(context, out_address);
  }
};

static_assert(!std::is_constructible_v<microfmt::address_source_ref, address_sequence_tag, address_sequence &&>);

template <typename T, typename = void> struct has_rvalue_ref_accessor : std::false_type {};

template <typename T>
struct has_rvalue_ref_accessor<T, std::void_t<decltype(std::declval<T &&>().ref())>> : std::true_type {};

template <typename T, typename = void> struct has_rvalue_container_view : std::false_type {};

template <typename T>
struct has_rvalue_container_view<
    T, std::void_t<decltype(std::declval<T &&>().view(std::declval<microfmt::address_space_ref>(),
                                                      std::declval<microfmt::span<std::byte>>()))>> : std::true_type {};

static_assert(!has_rvalue_ref_accessor<microfmt::unwind_hint_registry<test_hint_registry_tag>>::value);
static_assert(!has_rvalue_ref_accessor<microfmt::elf_image_enumerator<test_elf_enumerator_tag>>::value);
static_assert(!has_rvalue_ref_accessor<microfmt::exception_matcher<test_exception_matcher_tag>>::value);
static_assert(!has_rvalue_ref_accessor<microfmt::address_source<address_sequence_tag>>::value);
static_assert(!has_rvalue_container_view<microfmt::remote_forward_list<stateful_list_tag>>::value);

template <> struct microfmt::address_translator_traits<stateless_translator_tag> {
  using context_type = void;

  static bool translate(uintptr_t virtual_address, microfmt::translation_attributes &attributes) noexcept {
    if (virtual_address < 0x1000 || virtual_address >= 0x2000)
      return false;
    attributes = {.physical_address = virtual_address + 0x8000,
                  .space_id = 1,
                  .is_secure = false,
                  .readable = true,
                  .writable = false,
                  .executable = true,
                  .user_accessible = true};
    return true;
  }
};

template <> struct microfmt::address_translator_traits<stateful_translator_tag> {
  using context_type = translator_context;

  static bool translate(const context_type &context, uintptr_t virtual_address,
                        microfmt::translation_attributes &attributes) noexcept {
    bump(context.calls);
    context.last_virtual_address.set(virtual_address);

    if (virtual_address < context.virtual_base)
      return false;
    const uintptr_t offset = virtual_address - context.virtual_base;
    if (offset >= context.size)
      return false;

    attributes = {.physical_address = context.physical_base + offset,
                  .space_id = context.space_id,
                  .is_secure = true,
                  .readable = true,
                  .writable = true,
                  .executable = false,
                  .user_accessible = false};
    return true;
  }
};

template <> struct microfmt::memory_classifier_traits<stateless_classifier_tag> {
  using context_type = void;

  static bool classify_address(uintptr_t virtual_address, microfmt::memory_region_info &info) noexcept {
    if (virtual_address < 0x8000 || virtual_address >= 0x9000)
      return false;
    info = {.start_address = 0x8000,
            .end_address = 0x9000,
            .type = microfmt::memory_region_type::device_mmio,
            .space_id = 0,
            .readable = true,
            .writable = true,
            .executable = false};
    return true;
  }
};

template <> struct microfmt::memory_classifier_traits<stateful_classifier_tag> {
  using context_type = classifier_context;

  static bool classify_address(const context_type &context, uintptr_t virtual_address,
                               microfmt::memory_region_info &info) noexcept {
    bump(context.calls);
    context.last_virtual_address.set(virtual_address);

    for (const microfmt::memory_region_info &region : context.regions) {
      if (region.contains(virtual_address)) {
        info = region;
        return true;
      }
    }
    return false;
  }
};

template <> struct microfmt::address_space_traits<scanner_space_tag> {
  using context_type = scanner_space_context;

  static bool read_bytes(const context_type &context, uintptr_t address,
                         microfmt::span<std::byte> destination) noexcept {
    bump(context.read_calls);
    if (destination.size() > context.largest_read.get())
      context.largest_read.set(destination.size());
    context.last_read_address.set(address);
    if (context.expected_read_buffer != 0 && data_address(destination) != context.expected_read_buffer)
      context.used_external_read_buffer.set(false);

    if (destination.size() > 16 || address < context.virtual_base)
      return false;
    const uintptr_t offset = address - context.virtual_base;
    if (offset > context.data.size() || destination.size() > context.data.size() - offset)
      return false;
    destination.copy_from(context.data.subspan(offset, destination.size()).as_bytes());
    return true;
  }

  static bool read_string(const context_type &, uintptr_t, microfmt::span<char>, size_t &, bool &) noexcept {
    return false;
  }
};

template <> struct microfmt::address_space_traits<writable_space_tag> {
  using context_type = writable_space_context;

  static bool read_bytes(const context_type &context, uintptr_t address,
                         microfmt::span<std::byte> destination) noexcept {
    if (!destination.data())
      return false;
    if (address < context.virtual_base)
      return false;
    const uintptr_t offset = address - context.virtual_base;
    if (offset > context.data.size() || destination.size() > context.data.size() - offset)
      return false;
    destination.copy_from(context.data.subspan(offset, destination.size()).as_bytes());
    return true;
  }

  static bool write_bytes(const context_type &context, uintptr_t address,
                          microfmt::span<const std::byte> source) noexcept {
    bump(context.write_calls);
    if (context.reject_writes.get() || address < context.virtual_base)
      return false;
    const uintptr_t offset = address - context.virtual_base;
    if (offset > context.data.size() || source.size() > context.data.size() - offset)
      return false;
    context.data.subspan(offset, source.size()).as_writable_bytes().copy_from(source);
    return true;
  }

  static bool read_string(const context_type &, uintptr_t, microfmt::span<char>, size_t &, bool &) noexcept {
    return false;
  }
};

template <> struct microfmt::symbol_resolver_traits<scanner_symbol_tag> {
  using context_type = scanner_symbol_context;

  static bool resolve(const context_type &context, uintptr_t address,
                      microfmt::span<char> scratch RELOCO_LIFETIME_CAPTURE_BY(symbol),
                      microfmt::raw_resolved_symbol &symbol) noexcept {
    bump(context.calls);
    if (data_address(scratch) != context.expected_scratch || scratch.size() != context.expected_scratch_size)
      context.used_external_scratch.set(false);
    if (address_of(symbol) != context.expected_raw_symbol)
      context.used_external_raw_symbol.set(false);

    microfmt::string_view name;
    if (address == context.data_address) {
      name = "global_data";
    } else if (address == context.code_address) {
      name = "kernel_entry";
    } else {
      return false;
    }
    if (scratch.size() < name.size())
      return false;

    const microfmt::span<char> copied = scratch.first(name.size());
    copied.copy_from(microfmt::span<const char>(name));
    symbol.symbol_name = microfmt::string_view(copied);
    symbol.symbol_base = address;
    symbol.is_exact = true;
    return true;
  }
};

template <> struct microfmt::exception_frame_traits<test_exception_frame_tag> {
  using context_type = test_exception_frame_context;

  static bool decode(const context_type &context, uintptr_t trap_frame_address, microfmt::trap_context &trap) noexcept {
    bump(context.decode_calls);
    trap.trap_frame_addr = trap_frame_address;
    trap.pc = context.pc;
    return true;
  }

  static bool next_trap_frame(const context_type &, uintptr_t, uintptr_t &) noexcept { return false; }

  static microfmt::string_view describe_reason(const context_type &, uint64_t) noexcept { return "test"; }
};

static_assert(!has_rvalue_ref_accessor<microfmt::address_space<scanner_space_tag>>::value);
static_assert(!has_rvalue_ref_accessor<microfmt::address_translator<stateful_translator_tag>>::value);
static_assert(!has_rvalue_ref_accessor<microfmt::memory_classifier<stateful_classifier_tag>>::value);
static_assert(!has_rvalue_ref_accessor<microfmt::symbol_resolver<scanner_symbol_tag>>::value);
static_assert(!has_rvalue_ref_accessor<microfmt::exception_frame<test_exception_frame_tag>>::value);
static_assert(!std::is_constructible_v<microfmt::address_space_ref, scanner_space_tag, scanner_space_context &&>);
static_assert(
    !std::is_constructible_v<microfmt::address_translator_ref, stateful_translator_tag, translator_context &&>);
static_assert(
    !std::is_constructible_v<microfmt::memory_classifier_ref, stateful_classifier_tag, classifier_context &&>);
static_assert(!std::is_constructible_v<microfmt::symbol_resolver_ref, scanner_symbol_tag, scanner_symbol_context &&>);
static_assert(
    !std::is_constructible_v<microfmt::exception_frame_ref, test_exception_frame_tag, test_exception_frame_context &&>);

struct blob_space_tag {};

struct blob_space_context {
  uintptr_t virtual_base;
  microfmt::span<const std::byte> data;
};

// A target whose addresses are unrelated to the host's, so reading a host address through it always fails.
template <> struct microfmt::address_space_traits<blob_space_tag> {
  using context_type = blob_space_context;

  static bool read_bytes(const context_type &context, uintptr_t address,
                         microfmt::span<std::byte> destination) noexcept {
    if (address < context.virtual_base)
      return false;
    const uintptr_t offset = address - context.virtual_base;
    if (offset > context.data.size() || destination.size() > context.data.size() - offset)
      return false;
    destination.copy_from(context.data.subspan(offset, destination.size()).as_bytes());
    return true;
  }

  static bool read_string(const context_type &, uintptr_t, microfmt::span<char>, size_t &, bool &) noexcept {
    return false;
  }
};

struct smart_pointer_holder {
  uint32_t id;
  microfmt::remote_unique_ptr<int> unique;
  microfmt::remote_intrusive_ptr<int> intrusive;
  microfmt::remote_shared_ptr<int> shared;
};

MICROFMT_REMOTE_STRUCT_BEGIN(smart_pointer_holder)
MICROFMT_REMOTE_FIELD(id, uint32_t)
MICROFMT_REMOTE_FIELD(unique, microfmt::remote_unique_ptr<int>)
MICROFMT_REMOTE_FIELD(intrusive, microfmt::remote_intrusive_ptr<int>)
MICROFMT_REMOTE_FIELD(shared, microfmt::remote_shared_ptr<int>)
MICROFMT_REMOTE_STRUCT_END()

struct alignas(8) remote_ref_object {
  uint64_t value;
};
RELOCO_FROM_BYTES(remote_ref_object);

namespace {

RELOCO_UNSAFE("reads any host address it is given") microfmt::address_space_ref local_space() {
  RELOCO_UNSAFE("the caller promises the addresses") {
    return microfmt::address_space_ref(microfmt::local_space_tag{});
  }
}

TEST(AddressSpaceRef, ReturnsTypedReadErrorsAndValues) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    microfmt::address_space_ref empty;
    uint32_t value = 0;

    auto invalid_handle = empty.read_bytes(0x1000, reloco::bytes_of_mut(value));
    ASSERT_FALSE(invalid_handle);
    EXPECT_EQ(invalid_handle.error(), microfmt::address_space_error::invalid_handle);

    auto invalid_address = local_space().read_bytes(0, reloco::bytes_of_mut(value));
    ASSERT_FALSE(invalid_address);
    EXPECT_EQ(invalid_address.error(), microfmt::address_space_error::invalid_address);

    const uint32_t source = 0x12345678;
    auto loaded = local_space().read<uint32_t>(address_of(source));
    ASSERT_TRUE(loaded);
    EXPECT_EQ(*loaded, source);

    const microfmt::array<uint8_t, 4> data{{}};
    microfmt::address_space<scanner_space_tag> owner{scanner_space_context{.virtual_base = 0x1000, .data = data}};
    auto scanner = owner.ref();
    auto failed_read = scanner.read_bytes(0x2000, reloco::bytes_of_mut(value));
    ASSERT_FALSE(failed_read);
    EXPECT_EQ(failed_read.error(), microfmt::address_space_error::read_failed);
    EXPECT_EQ(owner.context().read_calls.get(), 1U);
  }
}

TEST(ExceptionFrameRef, OwningWrapperRetainsAndDispatchesContext) {
  microfmt::exception_frame<test_exception_frame_tag> owner{test_exception_frame_context{0x1234}};
  auto decoder = owner.ref();
  microfmt::trap_context trap;
  EXPECT_TRUE(decoder.decode(0x8000, trap));
  EXPECT_EQ(trap.trap_frame_addr, 0x8000U);
  EXPECT_EQ(trap.pc, 0x1234U);
  EXPECT_EQ(owner.context().decode_calls.get(), 1U);
  EXPECT_EQ(decoder.describe_reason(0), "test");
}

TEST(AddressSpaceRef, WritesBytesAndTypedValues) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    auto space = local_space();
    EXPECT_TRUE(space.can_write());

    uint32_t destination = 0;
    const uint32_t value = 0x12345678;
    auto typed_write = space.write(address_of(destination), value);
    ASSERT_TRUE(typed_write);
    EXPECT_EQ(destination, value);

    const uint16_t replacement = 0xabcd;
    auto byte_write = space.write_bytes(address_of(destination), reloco::from_ref(replacement).as_bytes());
    ASSERT_TRUE(byte_write);
    EXPECT_EQ(static_cast<uint16_t>(destination), replacement);

    microfmt::address_space_ref empty;
    auto invalid_handle = empty.write(address_of(destination), value);
    ASSERT_FALSE(invalid_handle);
    EXPECT_EQ(invalid_handle.error(), microfmt::address_space_error::invalid_handle);

    auto invalid_address = space.write(0, value);
    ASSERT_FALSE(invalid_address);
    EXPECT_EQ(invalid_address.error(), microfmt::address_space_error::invalid_address);

    const microfmt::array<uint8_t, 4> data{{}};
    scanner_space_context context{.virtual_base = 0x1000, .data = data};
    microfmt::address_space_ref read_only(scanner_space_tag{}, context);
    EXPECT_FALSE(read_only.can_write());
    auto unsupported = read_only.write(0x1000, value);
    ASSERT_FALSE(unsupported);
    EXPECT_EQ(unsupported.error(), microfmt::address_space_error::write_unsupported);

    microfmt::array<uint8_t, 8> writable_data{{}};
    writable_space_context writable_context{.virtual_base = 0x4000, .data = writable_data};
    microfmt::address_space_ref writable(writable_space_tag{}, writable_context);
    EXPECT_TRUE(writable.can_write());
    ASSERT_TRUE(writable.write<uint32_t>(0x4000, value));
    uint32_t stored = 0;
    reloco::bytes_of_mut(stored).copy_from(
        microfmt::span<const uint8_t>(writable_data).first(sizeof(stored)).as_bytes());
    EXPECT_EQ(stored, value);
    EXPECT_EQ(writable_context.write_calls.get(), 1U);

    writable_context.reject_writes.set(true);
    auto rejected = writable.write<uint32_t>(0x4000, value);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error(), microfmt::address_space_error::write_failed);
    EXPECT_EQ(writable_context.write_calls.get(), 2U);
  }
}

TEST(AddressSpaceRef, ReturnsStringChunkMetadataAndErrors) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    const microfmt::array<char, 4> source{{'a', 'b', 'c', '\0'}};
    microfmt::array<char, 8> scratch{{}};

    auto chunk = local_space().read_string_chunk(address_of(source), scratch);
    ASSERT_TRUE(chunk);
    EXPECT_EQ(chunk->length, 3U);
    EXPECT_TRUE(chunk->null_terminated);
    EXPECT_EQ(scratch[0], 'a');
    EXPECT_EQ(scratch[1], 'b');
    EXPECT_EQ(scratch[2], 'c');
    EXPECT_EQ(scratch[3], '\0');

    auto empty_buffer = local_space().read_string_chunk(address_of(source), microfmt::span<char>{});
    ASSERT_FALSE(empty_buffer);
    EXPECT_EQ(empty_buffer.error(), microfmt::address_space_error::empty_buffer);
  }
}

TEST(RemoteRef, ReturnsPreciseLoadErrors) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    using object = remote_ref_object;

    const object source{0x123456789abcdef0ULL};
    alignas(object) microfmt::array<std::byte, sizeof(object)> scratch{{}};
    microfmt::remote_ref<object> valid(address_of(source), local_space(), scratch);

    auto loaded = valid.load();
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->value, source.value);

    microfmt::remote_ref<object> null_ref(0, local_space(), scratch);
    auto null_result = null_ref.load();
    ASSERT_FALSE(null_result);
    EXPECT_EQ(null_result.error(), microfmt::remote_load_error::null_address);

    microfmt::array<std::byte, sizeof(object) - 1> small_scratch{{}};
    microfmt::remote_ref<object> too_small(address_of(source), local_space(), small_scratch);
    auto small_result = too_small.load();
    ASSERT_FALSE(small_result);
    EXPECT_EQ(small_result.error(), microfmt::remote_load_error::scratch_too_small);

    alignas(object) microfmt::array<std::byte, sizeof(object) + 1> misaligned_storage{{}};
    microfmt::remote_ref<object> misaligned(address_of(source), local_space(),
                                            microfmt::span<std::byte>(misaligned_storage).subspan(1, sizeof(object)));
    auto misaligned_result = misaligned.load();
    ASSERT_FALSE(misaligned_result);
    EXPECT_EQ(misaligned_result.error(), microfmt::remote_load_error::scratch_misaligned);

    microfmt::remote_ref<object> invalid_space(address_of(source), {}, scratch);
    auto invalid_space_result = invalid_space.load();
    ASSERT_FALSE(invalid_space_result);
    EXPECT_EQ(invalid_space_result.error(), microfmt::remote_load_error::invalid_address_space);
  }
}

TEST(AddressTranslatorRef, ReportsAttributeValidity) {
  microfmt::translation_attributes attributes;
  EXPECT_FALSE(attributes.is_valid());

  attributes.readable = true;
  EXPECT_TRUE(attributes.is_valid());
  attributes.readable = false;
  attributes.writable = true;
  EXPECT_TRUE(attributes.is_valid());
  attributes.writable = false;
  attributes.executable = true;
  EXPECT_TRUE(attributes.is_valid());
}

TEST(AddressTranslatorRef, HandlesEmptyAndStatelessTranslators) {
  microfmt::address_translator_ref empty;
  EXPECT_FALSE(empty);

  microfmt::translation_attributes attributes{.physical_address = 0x55, .readable = true};
  EXPECT_FALSE(empty.translate(0x1000, attributes));
  EXPECT_EQ(attributes.physical_address, 0x55u);

  microfmt::address_translator_ref translator(stateless_translator_tag{});
  EXPECT_TRUE(translator);
  EXPECT_TRUE(translator.translate(0x1234, attributes));
  EXPECT_EQ(attributes.physical_address, 0x9234u);
  EXPECT_EQ(attributes.space_id, 1u);
  EXPECT_FALSE(attributes.is_secure);
  EXPECT_TRUE(attributes.readable);
  EXPECT_FALSE(attributes.writable);
  EXPECT_TRUE(attributes.executable);
  EXPECT_TRUE(attributes.user_accessible);

  auto made = microfmt::address_translator_ref::make<stateless_translator_tag>();
  attributes = {};
  EXPECT_TRUE(made.translate(0x1fff, attributes));
  EXPECT_EQ(attributes.physical_address, 0x9fffu);
  EXPECT_FALSE(made.translate(0x2000, attributes));
}

TEST(AddressTranslatorRef, ForwardsStateAndPropagatesFailures) {
  microfmt::address_translator<stateful_translator_tag> owner{
      translator_context{.virtual_base = 0x4000, .physical_base = 0x100000, .size = 0x2000, .space_id = 7}};
  auto translator = owner.ref();
  const auto &context = std::as_const(owner).context();
  EXPECT_TRUE(translator);

  microfmt::translation_attributes attributes;
  EXPECT_TRUE(translator.translate(0x5234, attributes));
  EXPECT_EQ(context.calls.get(), 1u);
  EXPECT_EQ(context.last_virtual_address.get(), 0x5234u);
  EXPECT_EQ(attributes.physical_address, 0x101234u);
  EXPECT_EQ(attributes.space_id, 7u);
  EXPECT_TRUE(attributes.is_secure);
  EXPECT_TRUE(attributes.readable);
  EXPECT_TRUE(attributes.writable);
  EXPECT_FALSE(attributes.executable);
  EXPECT_FALSE(attributes.user_accessible);

  attributes = {.physical_address = 0xabc};
  EXPECT_FALSE(translator.translate(0x3fff, attributes));
  EXPECT_EQ(attributes.physical_address, 0xabcu);
  EXPECT_FALSE(translator.translate(0x6000, attributes));
  EXPECT_EQ(context.calls.get(), 3u);

  auto made = owner.ref();
  EXPECT_TRUE(made.translate(0x4000, attributes));
  EXPECT_EQ(attributes.physical_address, 0x100000u);
}

TEST(MemoryClassifierRef, ChecksHalfOpenRegionBounds) {
  constexpr microfmt::memory_region_info region{
      .start_address = 0x1000, .end_address = 0x2000, .type = microfmt::memory_region_type::kernel_data};

  static_assert(region.contains(0x1000));
  static_assert(region.contains(0x1fff));
  static_assert(!region.contains(0x0fff));
  static_assert(!region.contains(0x2000));
  EXPECT_TRUE(region.contains(0x1800));
}

TEST(MemoryClassifierRef, HandlesEmptyAndStatelessClassifiers) {
  microfmt::memory_classifier_ref empty;
  EXPECT_FALSE(empty);

  microfmt::memory_region_info info{
      .start_address = 1, .end_address = 2, .type = microfmt::memory_region_type::guard_page};
  EXPECT_FALSE(empty.classify_address(0x8000, info));
  EXPECT_EQ(info.type, microfmt::memory_region_type::guard_page);

  microfmt::memory_classifier_ref classifier(stateless_classifier_tag{});
  EXPECT_TRUE(classifier);
  EXPECT_TRUE(classifier.classify_address(0x8123, info));
  EXPECT_EQ(info.start_address, 0x8000u);
  EXPECT_EQ(info.end_address, 0x9000u);
  EXPECT_EQ(info.type, microfmt::memory_region_type::device_mmio);
  EXPECT_TRUE(info.readable);
  EXPECT_TRUE(info.writable);
  EXPECT_FALSE(info.executable);
  EXPECT_TRUE(info.contains(0x8fff));
  EXPECT_FALSE(info.contains(0x9000));

  auto made = microfmt::memory_classifier_ref::make<stateless_classifier_tag>();
  EXPECT_TRUE(made.classify_address(0x8fff, info));
  EXPECT_FALSE(made.classify_address(0x9000, info));
}

TEST(MemoryClassifierRef, ForwardsStateAndClassifiesConfiguredRegions) {
  constexpr microfmt::array<microfmt::memory_region_info, 2> regions{
      {{.start_address = 0x1000,
        .end_address = 0x2000,
        .type = microfmt::memory_region_type::user_code,
        .space_id = 42,
        .readable = true,
        .writable = false,
        .executable = true},
       {.start_address = 0x7000,
        .end_address = 0x8000,
        .type = microfmt::memory_region_type::process_stack,
        .space_id = 42,
        .readable = true,
        .writable = true,
        .executable = false}}};
  microfmt::memory_classifier<stateful_classifier_tag> owner{classifier_context{regions}};
  auto classifier = owner.ref();
  const auto &context = std::as_const(owner).context();
  EXPECT_TRUE(classifier);

  microfmt::memory_region_info info;
  EXPECT_TRUE(classifier.classify_address(0x7123, info));
  EXPECT_EQ(context.calls.get(), 1u);
  EXPECT_EQ(context.last_virtual_address.get(), 0x7123u);
  EXPECT_EQ(info.type, microfmt::memory_region_type::process_stack);
  EXPECT_EQ(info.space_id, 42u);
  EXPECT_TRUE(info.readable);
  EXPECT_TRUE(info.writable);
  EXPECT_FALSE(info.executable);

  info = {.start_address = 0xaaaa, .type = microfmt::memory_region_type::unknown};
  EXPECT_FALSE(classifier.classify_address(0x3000, info));
  EXPECT_EQ(info.start_address, 0xaaaau);
  EXPECT_EQ(context.calls.get(), 2u);

  auto made = owner.ref();
  EXPECT_TRUE(made.classify_address(0x1000, info));
  EXPECT_EQ(info.type, microfmt::memory_region_type::user_code);
  EXPECT_EQ(info.end_address, 0x2000u);
}

TEST(MemoryScanner, ScansRawAddressesAndSuppressesUnsafeRegions) {
  microfmt::array<uint8_t, 256> data{};
  uint8_t next = 0;
  for (uint8_t &byte : data)
    byte = next++;
  constexpr uintptr_t data_address = 0x100000;
  constexpr uintptr_t code_address = 0x200000;
  scanner_space_context space_context{.virtual_base = data_address, .data = data};
  const microfmt::array<microfmt::memory_region_info, 2> regions{{{.start_address = data_address,
                                                                   .end_address = data_address + data.size(),
                                                                   .type = microfmt::memory_region_type::user_data,
                                                                   .space_id = 3,
                                                                   .readable = true,
                                                                   .writable = true,
                                                                   .executable = false},
                                                                  {.start_address = code_address,
                                                                   .end_address = code_address + 0x1000,
                                                                   .type = microfmt::memory_region_type::kernel_code,
                                                                   .space_id = 0,
                                                                   .readable = true,
                                                                   .writable = false,
                                                                   .executable = true}}};
  classifier_context classifier_state{regions};
  microfmt::memory_classifier_ref classifier(stateful_classifier_tag{}, classifier_state);
  const microfmt::array<uintptr_t, 3> addresses{{data_address, code_address, 0}};
  microfmt::buffer_sink<1024> output;
  microfmt::array<char, 32> symbol_scratch{};
  microfmt::symbol_resolver<scanner_symbol_tag> symbol_owner{
      scanner_symbol_context{.data_address = data_address,
                             .code_address = code_address,
                             .expected_scratch = address_of(symbol_scratch),
                             .expected_scratch_size = 32,
                             .expected_raw_symbol = 0}}; // set below: what scans borrows this
  auto scanner_context = reloco::unique_ptr<microfmt::memory_scanner_context>::try_create().value();
  space_context.expected_read_buffer = address_of(scanner_context->dump_line_buffer);
  symbol_owner.context().expected_raw_symbol = address_of(scanner_context->raw_symbol);
  const auto resolver = symbol_owner.ref();
  scanner_context->options.dump_bytes = 96;
  scanner_context->options.symbol_resolver = resolver;
  scanner_context->symbol_scratch = symbol_scratch;
  scanner_context->options.demangle_symbols = false;
  const microfmt::address_space_ref space(scanner_space_tag{}, space_context);

  microfmt::memory_scanner::scan_and_dump<microfmt::x86_64_abi_traits>(
      space, classifier, microfmt::register_context_ref{}, addresses, *scanner_context, output.as_sink());

  const auto rendered = output.view();
  const auto data_type_position = rendered.find("type=user_data");
  const auto data_symbol_position = rendered.find("symbol=global_data");
  const auto data_dump_position = rendered.find("00 01 02 03");
  EXPECT_NE(data_type_position, microfmt::string_view::npos);
  EXPECT_NE(data_symbol_position, microfmt::string_view::npos);
  EXPECT_NE(data_dump_position, microfmt::string_view::npos);
  EXPECT_LT(data_type_position, data_symbol_position);
  EXPECT_LT(data_symbol_position, data_dump_position);
  EXPECT_NE(rendered.find("00 01 02 03 04 05 06 07  08 09 0a 0b 0c 0d 0e 0f "
                          " |................|"),
            microfmt::string_view::npos);
  EXPECT_NE(rendered.find("40 41 42 43 44 45 46 47  48 49 4a 4b 4c 4d 4e 4f "
                          " |@ABCDEFGHIJKLMNO|"),
            microfmt::string_view::npos);
  EXPECT_EQ(rendered.find("50 51 52 53"), microfmt::string_view::npos);
  EXPECT_NE(rendered.find("type=kernel_code"), microfmt::string_view::npos);
  EXPECT_NE(rendered.find("symbol=kernel_entry"), microfmt::string_view::npos);
  EXPECT_EQ(rendered.find("aa bb cc dd"), microfmt::string_view::npos);
  EXPECT_NE(rendered.find("type=unknown/unmapped"), microfmt::string_view::npos);
  EXPECT_EQ(symbol_owner.context().calls.get(), 2u);
  EXPECT_TRUE(symbol_owner.context().used_external_scratch.get());
  EXPECT_TRUE(symbol_owner.context().used_external_raw_symbol.get());
  EXPECT_EQ(scanner_context->region_info.type, microfmt::memory_region_type::unknown);
  EXPECT_EQ(space_context.read_calls.get(), 5u);
  EXPECT_EQ(space_context.largest_read.get(), 16u);
  EXPECT_EQ(space_context.last_read_address.get(), data_address + 64);
  EXPECT_TRUE(space_context.used_external_read_buffer.get());
}

TEST(MemoryScanner, ScansOrderedAddressRegistersAndAbstractSources) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct register_values {
      uintptr_t fp;
      uintptr_t x0;
      uintptr_t sp;
    } values{0x1111, 0x2222, 0x3333};
    const auto read_register = [](const register_values &state, microfmt::address_space_ref, uint32_t index,
                                  microfmt::span<std::byte> out_value) noexcept {
      if (out_value.size() != sizeof(uintptr_t))
        return false;
      uintptr_t value = 0;
      if (index == microfmt::dwarf::aarch64::fp)
        value = state.fp;
      else if (index == microfmt::dwarf::aarch64::x0)
        value = state.x0;
      else if (index == microfmt::dwarf::aarch64::sp)
        value = state.sp;
      else
        return false;
      out_value.copy_from(reloco::from_ref(value).as_bytes());
      return true;
    };
    microfmt::array<std::byte, sizeof(uintptr_t)> scratch{{}};
    auto registers = microfmt::make_read_only_register_context_ref<read_register>(values, local_space(), scratch);
    microfmt::buffer_sink<512> register_output;
    auto scanner_context = reloco::unique_ptr<microfmt::memory_scanner_context>::try_create().value();
    scanner_context->options.dump_bytes = 0;

    microfmt::memory_scanner::scan_and_dump<microfmt::aarch64_abi_traits>({}, {}, registers, {}, *scanner_context,
                                                                          register_output.as_sink());

    const auto register_text = register_output.view();
    EXPECT_NE(register_text.find("[FP] ->"), microfmt::string_view::npos);
    EXPECT_NE(register_text.find("[X0] ->"), microfmt::string_view::npos);
    EXPECT_LT(register_text.find("[FP] ->"), register_text.find("[X0] ->"));
    EXPECT_EQ(register_text.find("[SP] ->"), microfmt::string_view::npos);

    const microfmt::array<uintptr_t, 2> source_addresses{{0x4444, 0x5555}};
    address_sequence sequence{source_addresses};
    microfmt::address_source_ref source(address_sequence_tag{}, sequence);
    microfmt::buffer_sink<512> source_output;
    microfmt::memory_scanner::scan_and_dump({}, {}, source, *scanner_context, source_output.as_sink());
    EXPECT_EQ(sequence.index.get(), 2u);
    EXPECT_NE(source_output.view().find("addr=0x0000000000004444"), microfmt::string_view::npos);
    EXPECT_NE(source_output.view().find("addr=0x0000000000005555"), microfmt::string_view::npos);

    microfmt::address_source_ref empty_source;
    microfmt::buffer_sink<32> empty_output;
    microfmt::memory_scanner::scan_and_dump({}, {}, empty_source, *scanner_context, empty_output.as_sink());
    EXPECT_TRUE(empty_output.view().empty());
  }
}

struct fake_register_state {
  uint64_t value{0};
  uintptr_t probe_address{0};
  int expected_probe{0};
  bool read_succeeds{true};
  bool write_succeeds{true};
  reloco::cell<size_t> read_calls{0};
  size_t write_calls{0};
  reloco::cell<uint32_t> last_read_index{0};
  uint32_t last_write_index{0};
  reloco::cell<size_t> last_read_size{0};
  size_t last_write_size{0};
  reloco::cell<bool> read_space_forwarded{false};
  bool write_space_forwarded{false};
};

bool read_fake_register(const fake_register_state &state, microfmt::address_space_ref space, uint32_t dwarf_reg_index,
                        microfmt::span<std::byte> out_value) noexcept {
  const size_t value_size = out_value.size();
  bump(state.read_calls);
  state.last_read_index.set(dwarf_reg_index);
  state.last_read_size.set(value_size);

  int probe = 0;
  state.read_space_forwarded.set(space.read(state.probe_address, probe) && probe == state.expected_probe);
  if (!state.read_succeeds || value_size > sizeof(state.value))
    return false;

  out_value.copy_from(reloco::from_ref(state.value).as_bytes().first(value_size));
  return true;
}

bool write_fake_register(fake_register_state &state, microfmt::address_space_ref space, uint32_t dwarf_reg_index,
                         microfmt::span<const std::byte> in_value) noexcept {
  const size_t value_size = in_value.size();
  ++state.write_calls;
  state.last_write_index = dwarf_reg_index;
  state.last_write_size = value_size;

  int probe = 0;
  state.write_space_forwarded = space.read(state.probe_address, probe) && probe == state.expected_probe;
  if (!state.write_succeeds || value_size > sizeof(state.value))
    return false;

  reloco::from_ref(state.value).as_writable_bytes().first(value_size).copy_from(in_value);
  return true;
}

using fake_read_only_tag = microfmt::read_only_register_context_tag<fake_register_state, read_fake_register>;
using fake_register_owner = microfmt::register_context<fake_read_only_tag>;
static_assert(!std::is_constructible_v<microfmt::register_context_ref, fake_read_only_tag, fake_register_state &&,
                                       microfmt::address_space_ref, microfmt::span<std::byte>>);
static_assert(!has_rvalue_ref_accessor<fake_register_owner>::value);

struct sparse_register_state {
  uint32_t index;
  uint64_t value;
  size_t value_size;
};

bool read_sparse_register(const sparse_register_state &state, microfmt::address_space_ref, uint32_t dwarf_reg_index,
                          microfmt::span<std::byte> out_value) noexcept {
  if (dwarf_reg_index != state.index || out_value.size() != state.value_size || out_value.size() > sizeof(state.value))
    return false;
  out_value.copy_from(reloco::from_ref(state.value).as_bytes().first(out_value.size()));
  return true;
}

struct register_range_state {
  uint32_t last_index;
  uint64_t value;
  size_t value_size;
};

bool read_register_range(const register_range_state &state, microfmt::address_space_ref, uint32_t dwarf_reg_index,
                         microfmt::span<std::byte> out_value) noexcept {
  if (dwarf_reg_index > state.last_index || out_value.size() != state.value_size ||
      out_value.size() > sizeof(state.value))
    return false;
  out_value.copy_from(reloco::from_ref(state.value).as_bytes().first(out_value.size()));
  return true;
}

template <typename CandidateArray, typename RegisterArray>
constexpr bool address_candidates_are_unique_gprs(const CandidateArray &candidates,
                                                  const RegisterArray &registers) noexcept {
  for (size_t i = 0; i < candidates.size(); ++i) {
    bool found = false;
    for (const auto &reg : registers) {
      if (reg.index == candidates[i].index && reg.name == candidates[i].name) {
        found = true;
        break;
      }
    }
    if (!found)
      return false;

    for (size_t j = i + 1; j < candidates.size(); ++j) {
      if (candidates[i].index == candidates[j].index)
        return false;
    }
  }
  return true;
}

TEST(DwarfRegisterTraits, DefinesAllArchitectureRegisterCatalogs) {
  using arm_traits = microfmt::dwarf::arm32::register_traits;
  using aarch64_traits = microfmt::dwarf::aarch64::register_traits;
  using x86_traits = microfmt::dwarf::x86::register_traits;
  using x86_64_traits = microfmt::dwarf::x86_64::register_traits;
  using riscv_traits = microfmt::dwarf::riscv::register_traits;

  static_assert(arm_traits::gpr_registers.size() == 16);
  static_assert(aarch64_traits::gpr_registers.size() == 33);
  static_assert(x86_traits::gpr_registers.size() == 9);
  static_assert(x86_64_traits::gpr_registers.size() == 17);
  static_assert(riscv_traits::gpr_registers.size() == 33);
  static_assert(static_cast<uint32_t>(microfmt::dwarf::arm32::cntfrq) ==
                static_cast<uint32_t>(microfmt::dwarf::generic_timer::cntfrq));
  static_assert(static_cast<uint32_t>(microfmt::dwarf::aarch64::cntfrq_el0) ==
                static_cast<uint32_t>(microfmt::dwarf::generic_timer::cntfrq));
  static_assert(static_cast<uint32_t>(microfmt::dwarf::aarch64::cnthvs_cval_el2) ==
                static_cast<uint32_t>(microfmt::dwarf::generic_timer::cnthvs_cval));
  static_assert(address_candidates_are_unique_gprs(arm_traits::address_registers(), arm_traits::gpr_registers));
  static_assert(address_candidates_are_unique_gprs(aarch64_traits::address_registers(), aarch64_traits::gpr_registers));
  static_assert(address_candidates_are_unique_gprs(x86_traits::address_registers(), x86_traits::gpr_registers));
  static_assert(address_candidates_are_unique_gprs(x86_64_traits::address_registers(), x86_64_traits::gpr_registers));
  static_assert(address_candidates_are_unique_gprs(riscv_traits::address_registers(), riscv_traits::gpr_registers));

  EXPECT_EQ(arm_traits::gpr_registers.front().name, "R0");
  EXPECT_EQ(arm_traits::gpr_registers.back().name, "PC");
  EXPECT_EQ(aarch64_traits::gpr_registers.front().index, microfmt::dwarf::aarch64::x0);
  EXPECT_EQ(aarch64_traits::gpr_registers.back().index, microfmt::dwarf::aarch64::pc);
  EXPECT_GT(arm_traits::system_registers.size(), 40u);
  EXPECT_GT(aarch64_traits::system_registers.size(), 60u);
  EXPECT_EQ(x86_traits::system_registers.back().name, "CR4");
  EXPECT_EQ(x86_64_traits::system_registers.back().name, "DR7");
  EXPECT_EQ(riscv_traits::system_registers.front().name, "sstatus");
  EXPECT_EQ(riscv_traits::gpr_registers[28].name, "t3");

  constexpr auto arm_addresses = arm_traits::address_registers();
  constexpr auto aarch64_addresses = aarch64_traits::address_registers();
  constexpr auto x86_addresses = x86_traits::address_registers();
  constexpr auto x86_64_addresses = x86_64_traits::address_registers();
  constexpr auto riscv_addresses = riscv_traits::address_registers();
  EXPECT_EQ(arm_addresses[0].index, microfmt::dwarf::arm32::fp);
  EXPECT_EQ(arm_addresses[0].name, "FP");
  EXPECT_EQ(aarch64_addresses[0].index, microfmt::dwarf::aarch64::fp);
  EXPECT_EQ(x86_addresses[0].index, microfmt::dwarf::x86::fp);
  EXPECT_EQ(x86_64_addresses[0].index, microfmt::dwarf::x86_64::fp);
  EXPECT_EQ(riscv_addresses[0].index, microfmt::dwarf::riscv::fp);

  const auto contains = [](const auto &registers, uint32_t index) noexcept {
    for (const auto &candidate : registers) {
      if (candidate.index == index)
        return true;
    }
    return false;
  };
  EXPECT_FALSE(contains(arm_addresses, microfmt::dwarf::arm32::sp));
  EXPECT_FALSE(contains(arm_addresses, microfmt::dwarf::arm32::lr));
  EXPECT_FALSE(contains(arm_addresses, microfmt::dwarf::arm32::pc));
  EXPECT_FALSE(contains(aarch64_addresses, microfmt::dwarf::aarch64::sp));
  EXPECT_FALSE(contains(aarch64_addresses, microfmt::dwarf::aarch64::lr));
  EXPECT_FALSE(contains(aarch64_addresses, microfmt::dwarf::aarch64::pc));
  EXPECT_FALSE(contains(x86_addresses, microfmt::dwarf::x86::sp));
  EXPECT_FALSE(contains(x86_addresses, microfmt::dwarf::x86::pc));
  EXPECT_FALSE(contains(x86_64_addresses, microfmt::dwarf::x86_64::sp));
  EXPECT_FALSE(contains(x86_64_addresses, microfmt::dwarf::x86_64::pc));
  EXPECT_FALSE(contains(riscv_addresses, microfmt::dwarf::riscv::zero));
  EXPECT_FALSE(contains(riscv_addresses, microfmt::dwarf::riscv::sp));
  EXPECT_FALSE(contains(riscv_addresses, microfmt::dwarf::riscv::ra));
  EXPECT_FALSE(contains(riscv_addresses, microfmt::dwarf::riscv::pc));
}

TEST(RegisterContextView, UsesArchitectureSystemRegisterTraits) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    microfmt::array<std::byte, 8> scratch{{}};

    sparse_register_state arm_state{microfmt::dwarf::arm32::cntvct, 0x1234, 4};
    auto arm_context =
        microfmt::make_read_only_register_context_ref<read_sparse_register>(arm_state, local_space(), scratch);
    {
      const auto result18 =
          microfmt::format<64>("{}", microfmt::register_context_view<microfmt::arm_abi_traits>(arm_context));
      EXPECT_EQ(result18.view(), "CNTVCT=0x00001234");
    }

    sparse_register_state aarch64_state{microfmt::dwarf::aarch64::cnthctl_el2, UINT64_C(0x1122334455667788), 8};
    auto aarch64_context =
        microfmt::make_read_only_register_context_ref<read_sparse_register>(aarch64_state, local_space(), scratch);
    {
      const auto result17 =
          microfmt::format<64>("{}", microfmt::register_context_view<microfmt::aarch64_abi_traits>(aarch64_context));
      EXPECT_EQ(result17.view(), "CNTHCTL_EL2=0x1122334455667788");
    }

    sparse_register_state x86_state{microfmt::dwarf::x86::cr3, 0x12345000, 4};
    auto x86_context =
        microfmt::make_read_only_register_context_ref<read_sparse_register>(x86_state, local_space(), scratch);
    {
      const auto result16 =
          microfmt::format<64>("{}", microfmt::register_context_view<microfmt::x86_abi_traits>(x86_context));
      EXPECT_EQ(result16.view(), "CR3=0x12345000");
    }

    sparse_register_state riscv_state{microfmt::dwarf::riscv::satp, UINT64_C(0x8000000000012345), 8};
    auto riscv_context =
        microfmt::make_read_only_register_context_ref<read_sparse_register>(riscv_state, local_space(), scratch);
    {
      const auto result15 =
          microfmt::format<64>("{}", microfmt::register_context_view<microfmt::riscv64_abi_traits>(riscv_context));
      EXPECT_EQ(result15.view(), "satp=0x8000000000012345");
    }
  }
}

TEST(RegisterContextView, GroupsRegistersByArchitectureWidth) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    microfmt::array<std::byte, 8> scratch{{}};

    register_range_state arm_state{microfmt::dwarf::arm32::r3, 1, 4};
    auto arm_context =
        microfmt::make_read_only_register_context_ref<read_register_range>(arm_state, local_space(), scratch);
    {
      const auto result14 =
          microfmt::format<128>("{}", microfmt::register_context_view<microfmt::arm_abi_traits>(arm_context));
      EXPECT_EQ(result14.view(), "R0=0x00000001  R1=0x00000001  R2=0x00000001\nR3=0x00000001");
    }

    register_range_state aarch64_state{microfmt::dwarf::aarch64::x2, 1, 8};
    auto aarch64_context =
        microfmt::make_read_only_register_context_ref<read_register_range>(aarch64_state, local_space(), scratch);
    {
      const auto result13 =
          microfmt::format<128>("{}", microfmt::register_context_view<microfmt::aarch64_abi_traits>(aarch64_context));
      EXPECT_EQ(result13.view(), "X0=0x0000000000000001  X1=0x0000000000000001\n"
                                 "X2=0x0000000000000001");
    }
  }
}

TEST(RegisterContextRef, ReportsNullAndSupportedOperations) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    microfmt::register_context_ref empty;
    EXPECT_TRUE(empty.is_null());
    EXPECT_FALSE(empty);

    fake_register_state state;
    microfmt::array<std::byte, 8> scratch{{}};
    const auto space = local_space();

    microfmt::register_context_ref no_operations(microfmt::empty_register_context_tag<fake_register_state>{}, state,
                                                 space, scratch);
    EXPECT_TRUE(no_operations.is_null());
    EXPECT_FALSE(no_operations);

    microfmt::register_context_ref read_only(
        microfmt::read_only_register_context_tag<fake_register_state, read_fake_register>{}, state, space, scratch);
    EXPECT_FALSE(read_only.is_null());
    EXPECT_TRUE(read_only);
    EXPECT_FALSE(read_only.write(1, uint32_t{42}));
    EXPECT_FALSE(read_only.write_raw(1, microfmt::span<const std::byte>(scratch)));

    microfmt::register_context_ref write_only(
        microfmt::write_only_register_context_tag<fake_register_state, write_fake_register>{}, state, space, scratch);
    EXPECT_FALSE(write_only.is_null());
    EXPECT_TRUE(write_only);
    uint32_t value = 0;
    EXPECT_FALSE(write_only.read(1, value));
    EXPECT_FALSE(write_only.read(1, value));

    microfmt::register_context_ref null_state;
    EXPECT_TRUE(null_state.is_null());
    EXPECT_FALSE(null_state);
  }
}

TEST(RegisterContextRef, DispatchesTypedAndRawReadsAndWrites) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    int probe = 73;
    fake_register_state state;
    state.value = UINT64_C(0x1122334455667788);
    state.probe_address = address_of(probe);
    state.expected_probe = probe;
    microfmt::array<std::byte, 16> scratch{{}};
    const auto space = local_space();
    microfmt::register_context_ref context(
        microfmt::read_write_register_context_tag<fake_register_state, read_fake_register, write_fake_register>{},
        state, space, scratch);

    uint64_t typed_value = 0;
    EXPECT_TRUE(context.read(17, typed_value));
    EXPECT_EQ(typed_value, UINT64_C(0x1122334455667788));
    EXPECT_EQ(state.read_calls.get(), 1u);
    EXPECT_EQ(state.last_read_index.get(), 17u);
    EXPECT_EQ(state.last_read_size.get(), sizeof(typed_value));
    EXPECT_TRUE(state.read_space_forwarded.get());

    const uint32_t replacement = UINT32_C(0xaabbccdd);
    EXPECT_TRUE(context.write(18, replacement));
    EXPECT_EQ(state.write_calls, 1u);
    EXPECT_EQ(state.last_write_index, 18u);
    EXPECT_EQ(state.last_write_size, sizeof(replacement));
    EXPECT_TRUE(state.write_space_forwarded);

    std::array<std::byte, sizeof(replacement)> raw_value{};
    EXPECT_TRUE(context.read_raw(19, raw_value));
    uint32_t read_back = 0;
    reloco::bytes_of_mut(read_back).copy_from(microfmt::span<const std::byte>(raw_value));
    EXPECT_EQ(read_back, replacement);
    EXPECT_EQ(state.last_read_index.get(), 19u);
    EXPECT_EQ(state.last_read_size.get(), raw_value.size());

    const std::array<std::byte, 2> raw_replacement{std::byte{0x34}, std::byte{0x12}};
    EXPECT_TRUE(context.write_raw(20, raw_replacement));
    EXPECT_EQ(state.last_write_index, 20u);
    EXPECT_EQ(state.last_write_size, raw_replacement.size());
    EXPECT_EQ(state.value & UINT64_C(0xffff), UINT64_C(0x1234));

    EXPECT_TRUE(context.space());
    const auto context_scratch = context.scratch();
    EXPECT_EQ(data_address(context_scratch), address_of(scratch));
    EXPECT_EQ(context_scratch.size(), scratch.size());
  }
}

TEST(RegisterContextRef, TypedOwnerRetainsTraitContextState) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    int probe = 23;
    fake_register_state initial;
    initial.value = 41;
    initial.probe_address = address_of(probe);
    initial.expected_probe = probe;
    microfmt::array<std::byte, 8> scratch{{}};
    using tag = microfmt::read_write_register_context_tag<fake_register_state, read_fake_register, write_fake_register>;
    microfmt::register_context<tag> owner(initial, local_space(), scratch);
    auto context = owner.ref();

    uint64_t value = 0;
    EXPECT_TRUE(context.read(3, value));
    EXPECT_EQ(value, 41U);
    EXPECT_TRUE(context.write(4, uint64_t{99}));
    EXPECT_EQ(owner.context().value, 99U);
    EXPECT_EQ(owner.context().read_calls.get(), 1U);
    EXPECT_EQ(owner.context().write_calls, 1U);
  }
}

TEST(RegisterContextRef, PropagatesCallbackFailuresAndSupportsConstState) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    int probe = 11;
    fake_register_state state;
    state.value = 42;
    state.probe_address = address_of(probe);
    state.expected_probe = probe;
    state.read_succeeds = false;
    state.write_succeeds = false;
    microfmt::array<std::byte, 8> scratch{{}};
    microfmt::register_context_ref context(
        microfmt::read_write_register_context_tag<fake_register_state, read_fake_register, write_fake_register>{},
        state, local_space(), scratch);

    uint64_t value = 0;
    EXPECT_FALSE(context.read(1, value));
    EXPECT_FALSE(context.read(2, value));
    EXPECT_FALSE(context.write(3, value));
    EXPECT_FALSE(context.write(4, value));
    EXPECT_EQ(state.read_calls.get(), 2u);
    EXPECT_EQ(state.write_calls, 2u);

    const fake_register_state const_state{UINT64_C(0xfeedface), address_of(probe), probe};
    microfmt::register_context_ref const_context(
        microfmt::read_only_register_context_tag<fake_register_state, read_fake_register>{}, const_state, local_space(),
        scratch);
    uint64_t const_value = 0;
    EXPECT_TRUE(const_context.read(5, const_value));
    EXPECT_EQ(const_value, UINT64_C(0xfeedface));
  }
}

TEST(InspectorProviderTraits, RetainsUnwindHintRegistryContext) {
  microfmt::unwind_hint_registry<test_hint_registry_tag> registry(
      test_hint_registry_context{{0x1000, 0x1100, nullptr}});
  auto ref = registry.ref();
  microfmt::unwind_hint hint;

  EXPECT_TRUE(ref.find_hint(0x1080, hint));
  EXPECT_EQ(hint.pc_start, 0x1000U);
  EXPECT_FALSE(ref.find_hint(0x2000, hint));
  EXPECT_EQ(registry.context().calls.get(), 2U);
}

TEST(InspectorProviderTraits, RetainsElfEnumeratorContext) {
  microfmt::elf_image_enumerator<test_elf_enumerator_tag> enumerator(
      test_elf_enumerator_context{{"image", 0x4000, 0x100, 0, 0, 0, 0}});
  auto ref = enumerator.ref();
  microfmt::array<microfmt::elf_image_info, 1> images{{}};
  size_t count = 0;
  microfmt::elf_image_info found;

  EXPECT_TRUE(ref.enumerate(images, count));
  EXPECT_EQ(count, 1U);
  EXPECT_EQ(images[0].image_name, "image");
  EXPECT_TRUE(ref.find_by_pc(0x4040, found));
  EXPECT_FALSE(ref.find_by_pc(0x5000, found));
  EXPECT_EQ(enumerator.context().enumerate_calls.get(), 1U);
  EXPECT_EQ(enumerator.context().find_calls.get(), 2U);
}

TEST(InspectorProviderTraits, RetainsExceptionMatcherContext) {
  microfmt::exception_matcher<test_exception_matcher_tag> matcher(test_exception_matcher_context{0x1234, 0x5678});
  auto ref = matcher.ref();
  uintptr_t trap_frame = 0;

  EXPECT_TRUE(ref.match_trap_frame(0, 0x1234, trap_frame));
  EXPECT_EQ(trap_frame, 0x5678U);
  EXPECT_FALSE(ref.match_trap_frame(0, 0x9999, trap_frame));
  EXPECT_EQ(matcher.context().calls.get(), 2U);
}

TEST(InspectorContainer, InvokesTypeErasedContextAndReportsFailures) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    alignas(std::max_align_t) microfmt::array<std::byte, 32> scratch{{}};
    reloco::cell<bool> invoked{false};
    microfmt::container_options options;
    options.open_bracket = "[";
    options.close_bracket = "]";
    options.entry_separator = "|";

    auto context = microfmt::make_container_context(
        7, [&invoked](int &state, const microfmt::container_options &opts, microfmt::address_space_ref,
                      microfmt::span<std::byte>, const microfmt::sink &out) noexcept {
          invoked.set(true); // the context calls its formatter through shared access (Rust: Fn, so a Cell)
          microfmt::format_to(out, "{}{}{}{}", opts.open_bracket, state, opts.entry_separator, opts.close_bracket);
          return true;
        });
    int container = 0;
    microfmt::remote_container_view view(address_of(container), local_space(), scratch, context, options);

    EXPECT_TRUE(view);
    EXPECT_FALSE(view.is_null());
    EXPECT_EQ(view.container_address(), address_of(container));
    EXPECT_EQ(view.options().entry_separator, "|");
    EXPECT_EQ(view.scratch().size(), sizeof(scratch));

    microfmt::buffer_sink<32> out;
    EXPECT_TRUE(view.format(out.as_sink()));
    EXPECT_TRUE(invoked.get());
    EXPECT_EQ(out.view(), "[7|]");
    {
      const auto result12 = microfmt::format<32>("{}", view);
      EXPECT_EQ(result12.view(), "[7|]");
    }

    auto failing_context = microfmt::make_container_context(
        0, [](int &, const microfmt::container_options &, microfmt::address_space_ref, microfmt::span<std::byte>,
              const microfmt::sink &) noexcept { return false; });
    microfmt::remote_container_view failing_view(address_of(container), local_space(), scratch, failing_context);
    EXPECT_FALSE(failing_view.format(out.as_sink()));
    {
      const auto result11 = microfmt::format<32>("{}", failing_view);
      EXPECT_EQ(result11.view(), "<fault>");
    }

    microfmt::remote_container_view empty_view;
    EXPECT_FALSE(empty_view);
    EXPECT_TRUE(empty_view.is_null());
    {
      const auto result10 = microfmt::format<32>("{}", empty_view);
      EXPECT_EQ(result10.view(), "<null>");
    }
  }
}

TEST(InspectorVector, RendersVectorAndCArrayLayoutsAndHandlesReadFaults) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct vector_storage {
      uintptr_t data;
      size_t size;
      size_t capacity;
    };

    microfmt::array<int, 3> elements{{10, 20, 30}};
    vector_storage storage{address_of(elements), 3, 3};
    alignas(std::max_align_t) microfmt::array<std::byte, 64> scratch{{}};
    const auto space = local_space();
    auto vector = microfmt::make_remote_vector<int>(address_of(storage), offsetof(vector_storage, data),
                                                    offsetof(vector_storage, size), offsetof(vector_storage, capacity));

    microfmt::container_options options;
    options.max_print = 2;
    auto vector_view = vector.view(space, scratch, options);
    {
      const auto result9 = microfmt::format<64>("{}", vector_view);
      EXPECT_EQ(result9.view(), "{10, 20, ...}");
    }

    microfmt::array<int, 2> carray{{4, 5}};
    auto carray_container = microfmt::make_remote_carray<int>(address_of(carray), 2);
    microfmt::container_options carray_options;
    carray_options.open_bracket = "[";
    carray_options.close_bracket = "]";
    auto carray_view = carray_container.view(space, scratch, carray_options);
    {
      const auto result8 = microfmt::format<32>("{}", carray_view);
      EXPECT_EQ(result8.view(), "[4, 5]");
    }

    vector_storage unreadable_elements{0, 1, 1};
    auto fault_container = microfmt::make_remote_vector<int>(
        address_of(unreadable_elements), offsetof(vector_storage, data), offsetof(vector_storage, size));
    auto fault_view = fault_container.view(space, scratch);
    {
      const auto result7 = microfmt::format<32>("{}", fault_view);
      EXPECT_EQ(result7.view(), "{<fault>}");
    }
  }
}

TEST(InspectorForwardList, TraversesNodesAndHandlesElementReadFaults) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct node {
      uintptr_t next;
      int value;
    };
    struct list {
      uintptr_t head;
    };

    node second{0, 22};
    node first{address_of(second), 11};
    list storage{address_of(first)};
    alignas(std::max_align_t) microfmt::array<std::byte, 64> scratch{{}};
    auto container = microfmt::make_remote_forward_list<int>(address_of(storage), offsetof(list, head),
                                                             offsetof(node, next), offsetof(node, value));
    auto view = container.view(local_space(), scratch);
    {
      const auto result6 = microfmt::format<32>("{}", view);
      EXPECT_EQ(result6.view(), "{11, 22}");
    }

    alignas(std::max_align_t) microfmt::array<std::byte, 1> too_small{{}};
    auto fault_container = microfmt::make_remote_forward_list<int>(address_of(storage), offsetof(list, head),
                                                                   offsetof(node, next), offsetof(node, value));
    auto fault_view = fault_container.view(local_space(), too_small);
    {
      const auto result5 = microfmt::format<32>("{}", fault_view);
      EXPECT_EQ(result5.view(), "{<fault>}");
    }
  }
}

TEST(InspectorHashTable, TraversesBucketsAndCollisionChains) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct node {
      uintptr_t next;
      int key;
      int value;
    };
    struct table {
      uintptr_t buckets;
      size_t bucket_count;
    };

    node collision_tail{0, 2, 20};
    node collision_head{address_of(collision_tail), 1, 10};
    node separate{0, 3, 30};
    microfmt::array<uintptr_t, 2> buckets{{address_of(collision_head), address_of(separate)}};
    table storage{address_of(buckets), 2};
    alignas(std::max_align_t) microfmt::array<std::byte, 64> scratch{{}};
    auto container = microfmt::make_remote_hash_table<int, int>(address_of(storage), offsetof(table, buckets),
                                                                offsetof(table, bucket_count), offsetof(node, next),
                                                                offsetof(node, key), offsetof(node, value));
    auto view = container.view(local_space(), scratch);
    {
      const auto result4 = microfmt::format<64>("{}", view);

      EXPECT_EQ(result4.view(), "{1: 10, 2: 20, 3: 30}");
    }
  }
}

TEST(InspectorBinaryTree, RendersOrderedEntriesAndBoundsOrFaults) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct node {
      uintptr_t left;
      uintptr_t right;
      int key;
      int value;
    };
    struct tree {
      uintptr_t root;
    };

    node left{0, 0, 1, 10};
    node right{0, 0, 3, 30};
    node root{address_of(left), address_of(right), 2, 20};
    tree storage{address_of(root)};
    alignas(std::max_align_t) microfmt::array<std::byte, 128> scratch{{}};
    auto container =
        microfmt::make_remote_binary_tree<int, int>(address_of(storage), offsetof(tree, root), offsetof(node, left),
                                                    offsetof(node, right), offsetof(node, key), offsetof(node, value));

    microfmt::container_options options;
    options.max_print = 2;
    auto view = container.view(local_space(), scratch, options);
    {
      const auto result3 = microfmt::format<64>("{}", view);
      EXPECT_EQ(result3.view(), "{1: 10, 2: 20, ...}");
    }

    alignas(std::max_align_t) microfmt::array<std::byte, 16> too_small{{}};
    auto fault_container =
        microfmt::make_remote_binary_tree<int, int>(address_of(storage), offsetof(tree, root), offsetof(node, left),
                                                    offsetof(node, right), offsetof(node, key), offsetof(node, value));
    auto fault_view = fault_container.view(local_space(), too_small);
    {
      const auto result2 = microfmt::format<32>("{}", fault_view);
      EXPECT_EQ(result2.view(), "{<fault>}");
    }
  }
}

TEST(InspectorForwardList, DispatchesTraitsAndRetainsContextState) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct node {
      uintptr_t next;
      int value;
    };

    node second{0, 8};
    node first{address_of(second), 5};
    stateful_list_context initial{address_of(first), 10};
    auto container = microfmt::make_remote_forward_list<stateful_list_tag>(address_of(first), initial);
    alignas(std::max_align_t) microfmt::array<std::byte, 32> scratch{{}};

    auto view = container.view(local_space(), scratch);
    {
      const auto result1 = microfmt::format<32>("{}", view);
      EXPECT_EQ(result1.view(), "{15, 18}");
    }

    const auto &context = container.context();
    EXPECT_EQ(context.head_calls.get(), 1U);
    EXPECT_EQ(context.next_calls.get(), 2U);
    EXPECT_EQ(context.format_calls.get(), 2U);
    EXPECT_EQ(context.adjustment, 10);
  }
}

TEST(InspectorSmartPointers, FormatsViewsAndPointerLayoutWrappers) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct shared_storage {
      uintptr_t pointer;
      uintptr_t control_block;
    };
    struct control_block {
      int32_t use_count;
      int32_t weak_count;
    };

    int value = 42;
    uintptr_t unique_storage = address_of(value);
    shared_storage shared{address_of(value), 0};
    control_block control{3, 1};
    shared.control_block = address_of(control);
    uintptr_t intrusive_storage = address_of(value);
    alignas(std::max_align_t) microfmt::array<std::byte, 64> scratch{
        {}}; // a view keeps its scratch, so each has its own
    alignas(std::max_align_t) microfmt::array<std::byte, 64> shared_scratch{{}};
    alignas(std::max_align_t) microfmt::array<std::byte, 64> intrusive_scratch{{}};
    const auto space = local_space();

    microfmt::remote_unique_ptr_view<int> unique(address_of(unique_storage), space, scratch);
    microfmt::remote_shared_ptr_view<int> shared_view(
        address_of(shared), space, shared_scratch, offsetof(shared_storage, pointer),
        offsetof(shared_storage, control_block), offsetof(control_block, use_count),
        offsetof(control_block, weak_count));
    microfmt::remote_intrusive_ptr_view<int> intrusive(address_of(intrusive_storage), space, intrusive_scratch, 0, 0);
    {
      const auto result11 = microfmt::format<64>("{}", shared_view);
      {
        const auto result0 = microfmt::format<32>("{}", unique);
        EXPECT_EQ(result0.view(), "42");
      }
      EXPECT_EQ(result11.view(), "shared_ptr(42, use_count=3, weak_count=1)");
    }
    {
      const auto result10 = microfmt::format<64>("{}", intrusive);
      EXPECT_EQ(result10.view(), "intrusive_ptr(42, ref_count=42)");
    }

    uintptr_t null_storage = 0;
    {
      const auto result9 =
          microfmt::format<32>("{}", microfmt::remote_unique_ptr_view<int>(address_of(null_storage), space, scratch));
      EXPECT_EQ(result9.view(), "nullptr");
    }
    {
      const auto result8 =
          microfmt::format<32>("{}", microfmt::remote_shared_ptr_view<int>(address_of(null_storage), space, scratch, 0,
                                                                           sizeof(uintptr_t), 0, sizeof(int32_t)));
      EXPECT_EQ(result8.view(), "shared_ptr(nullptr)");
    }
    {
      const auto result7 = microfmt::format<32>(
          "{}", microfmt::remote_intrusive_ptr_view<int>(address_of(null_storage), space, scratch, 0, 0));
      EXPECT_EQ(result7.view(), "intrusive_ptr(nullptr)");
    }

    microfmt::remote_unique_ptr<int> unique_wrapper(address_of(value));
    microfmt::remote_intrusive_ptr<int> intrusive_wrapper(address_of(value));
    {
      const auto result5 = microfmt::format<32>("0x{:x}", address_of(value));
      {
        const auto result6 = microfmt::format<32>("{}", unique_wrapper);
        EXPECT_EQ(result6.view(), result5.view());
      }
    }
    {
      const auto result3 = microfmt::format<32>("0x{:x}", address_of(value));
      {
        const auto result4 = microfmt::format<32>("{}", intrusive_wrapper);
        EXPECT_EQ(result4.view(), result3.view());
      }
    }
    {
      const auto result2 = microfmt::format<32>("{}", microfmt::remote_unique_ptr<int>{});
      EXPECT_EQ(result2.view(), "nullptr");
    }
    {
      const auto result1 = microfmt::format<32>("{}", microfmt::remote_shared_ptr<int>{});
      EXPECT_EQ(result1.view(), "shared_ptr(nullptr)");
    }
    {
      const auto result0 = microfmt::format<32>("{}", microfmt::remote_intrusive_ptr<int>{});
      EXPECT_EQ(result0.view(), "intrusive_ptr(nullptr)");
    }
  }
}

struct fake_fp_abi {
  using register_type = uintptr_t;
  static constexpr size_t pointer_size = sizeof(uintptr_t);
  static constexpr uint32_t fp_reg = 6;
  static constexpr uint32_t ra_reg = 16;
  static constexpr ptrdiff_t fp_slot_offset = 0;
  static constexpr ptrdiff_t ra_slot_offset = static_cast<ptrdiff_t>(sizeof(uintptr_t));

  static constexpr uintptr_t normalize_pc(uintptr_t raw_pc) noexcept { return raw_pc & ~static_cast<uintptr_t>(1); }
};

using fake_frame_unwinder_tag = microfmt::fp_unwinder_tag<fake_fp_abi>;
static_assert(!has_rvalue_ref_accessor<microfmt::frame_unwinder<fake_frame_unwinder_tag>>::value);
static_assert(!std::is_constructible_v<microfmt::frame_unwinder_ref, fake_frame_unwinder_tag,
                                       microfmt::fp_unwinder_context<fake_fp_abi> &&>);

TEST(InspectorFrameUnwinder, StepsFrameRecordsAndRejectsInvalidRecords) {
  RELOCO_UNSAFE("reads the test's own live objects through the local address space") {
    struct frame_record {
      uintptr_t saved_fp;
      uintptr_t saved_ra;
    };

    microfmt::array<frame_record, 2> frames{{{0, 0}, {0, 0}}};
    frames[0] = {address_of(frames[1]), 0x101}; // the current record, then its caller's
    using tag = fake_frame_unwinder_tag;
    microfmt::frame_unwinder<tag> owner{microfmt::fp_unwinder_context<fake_fp_abi>{local_space()}};
    const auto &const_owner = owner;
    fake_register_state register_state;
    register_state.value = address_of(frames[0]);
    microfmt::array<std::byte, sizeof(uintptr_t)> register_scratch{{}};
    // A register context borrows the state, so it is made again after each change to the state.
    auto register_context = [&register_scratch](fake_register_state &state) {
      return microfmt::register_context_ref(
          microfmt::read_only_register_context_tag<fake_register_state, read_fake_register>{}, state, local_space(),
          register_scratch);
    };
    uintptr_t next_fp = 0;
    uintptr_t next_pc = 0;

    EXPECT_TRUE(microfmt::frame_unwinder_traits<tag>::step(const_owner.context(), register_context(register_state), 0,
                                                           next_fp, next_pc));
    EXPECT_EQ(next_fp, address_of(frames[1]));
    EXPECT_EQ(next_pc, 0x100u);

    auto unwinder = owner.ref();
    EXPECT_TRUE(unwinder.step(register_context(register_state), 0, next_fp, next_pc));
    EXPECT_FALSE(microfmt::frame_unwinder_traits<tag>::step(const_owner.context(), microfmt::register_context_ref{}, 0,
                                                            next_fp, next_pc));

    register_state.value = address_of(frames[0]) + 1;
    EXPECT_FALSE(microfmt::frame_unwinder_traits<tag>::step(const_owner.context(), register_context(register_state), 0,
                                                            next_fp, next_pc));

    frame_record non_advancing{0, 0x100};
    non_advancing.saved_fp = address_of(non_advancing);
    register_state.value = address_of(non_advancing);
    EXPECT_FALSE(microfmt::frame_unwinder_traits<tag>::step(const_owner.context(), register_context(register_state), 0,
                                                            next_fp, next_pc));
    frame_record no_return_address{address_of(frames[1]), 0};
    register_state.value = address_of(no_return_address);
    EXPECT_FALSE(microfmt::frame_unwinder_traits<tag>::step(const_owner.context(), register_context(register_state), 0,
                                                            next_fp, next_pc));
  }
}

TEST(RemoteSmartPointerTest, StructFieldsRenderPointeeFromForeignAddressSpace) {
  RELOCO_UNSAFE("lays out the remote pointers' bytes by hand, as a target's memory would hold them") {
    struct blob {
      smart_pointer_holder holder;
      int unique_value;
      int shared_value;
      int control[2];
      int intrusive_value;
    };
    constexpr uintptr_t base = 0x7000;
    blob data{};
    data.unique_value = 11;
    data.intrusive_value = 22;
    data.shared_value = 33;
    data.control[0] = 4;
    data.control[1] = 2;
    data.holder.id = 7;
    new (&data.holder.unique) microfmt::remote_unique_ptr<int>(base + offsetof(blob, unique_value));
    new (&data.holder.intrusive) microfmt::remote_intrusive_ptr<int>(base + offsetof(blob, intrusive_value));
    std::memcpy(static_cast<void *>(&data.holder.shared),
                std::array<uintptr_t, 2>{base + offsetof(blob, shared_value), base + offsetof(blob, control)}.data(),
                sizeof(uintptr_t) * 2);

    const blob_space_context context{.virtual_base = base, .data = reloco::from_ref(data).as_bytes()};
    const microfmt::address_space_ref space(blob_space_tag{}, context);
    alignas(std::max_align_t) microfmt::array<std::byte, 512> scratch{{}};
    const microfmt::remote_object_view view(base, space, microfmt::type_tag<smart_pointer_holder>{}, scratch);

    const auto result = microfmt::format<256>("{}", view);
    EXPECT_NE(result.view().find("unique: 11"), microfmt::string_view::npos);
    EXPECT_NE(result.view().find("intrusive_ptr(22, ref_count="), microfmt::string_view::npos);
    EXPECT_NE(result.view().find("shared_ptr(33, use_count=4, weak_count=2)"), microfmt::string_view::npos);
  }
}

} // namespace

TEST(InspectorSymbolViews, ResolveThroughTheContextCellAndFallBackWhenItIsBorrowed) {
  microfmt::array<char, 32> scratch{};
  microfmt::symbol_resolver<scanner_symbol_tag> symbol_owner{scanner_symbol_context{.data_address = 0x1000,
                                                                                    .code_address = 0x2000,
                                                                                    .expected_scratch = 0,
                                                                                    .expected_scratch_size = 0,
                                                                                    .expected_raw_symbol = 0}};
  const auto resolver = symbol_owner.ref();
  const microfmt::symbol_resolution_cell context{microfmt::symbol_resolution_context(scratch.as_span())};

  const auto out1 = microfmt::format<64>("{}", microfmt::remote_fn_ptr(0x2000, resolver, context));

  EXPECT_EQ(out1.view(), "kernel_entry");
  const auto out2 = microfmt::format<64>("{}", microfmt::make_remote_symbol(0x3000, resolver, context));

  EXPECT_EQ(out2.view(), "<unknown@0x3000>");
  const auto out3 = microfmt::format<64>("{}", microfmt::remote_fn_ptr());

  EXPECT_EQ(out3.view(), "(null)");

  // A view formatted while its context is borrowed (inside another view's resolve) prints the bare address.
  {
    const auto held = context.borrow_mut();
    const auto out4 = microfmt::format<64>("{}", microfmt::remote_fn_ptr(0x2000, resolver, context));

    EXPECT_EQ(out4.view(), "0x2000");
    const auto out5 = microfmt::format<64>("{}", microfmt::make_remote_symbol(0x2000, resolver, context));

    EXPECT_EQ(out5.view(), "0x2000");
  }
  const auto out6 = microfmt::format<64>("{}", microfmt::make_remote_symbol(0x2000, resolver, context));

  EXPECT_EQ(out6.view(), "kernel_entry");
}
