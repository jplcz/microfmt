// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/scratch_allocator.hpp>

#include <reloco/array.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>

namespace {

struct alignas(16) aligned_value {
  explicit aligned_value(int initial) noexcept : value(initial) {}

  int value;
};

static_assert(std::is_trivially_destructible_v<aligned_value>);

template <std::size_t N> struct alignas(std::max_align_t) storage {
  reloco::array<std::byte, N> bytes{};
  microfmt::span<std::byte> all() noexcept RELOCO_LIFETIMEBOUND { return bytes; }
};

template <typename T> uintptr_t address_of(const T &value) noexcept {
  return reinterpret_cast<uintptr_t>(std::addressof(value));
}

TEST(ScratchAllocator, AllocatesAlignedObjectArrays) {
  storage<64> buf;
  const microfmt::scratch_allocator allocator(buf.all());

  const microfmt::span<uint32_t> values = allocator.allocate<uint32_t>(4);

  ASSERT_EQ(values.size(), 4U);
  EXPECT_EQ(address_of(values[0]) % alignof(uint32_t), 0U);
  EXPECT_EQ(values[3], 0U); // value-initialized
  EXPECT_EQ(allocator.size(), sizeof(uint32_t) * 4);
  EXPECT_EQ(allocator.available(), buf.bytes.size() - allocator.size());
}

TEST(ScratchAllocator, AlignsWithinUnalignedBuffers) {
  storage<64> buf;
  const microfmt::scratch_allocator allocator(buf.all().subspan(1));

  auto value = allocator.create<aligned_value>(42);

  ASSERT_TRUE(value);
  EXPECT_EQ(address_of(value->get()) % alignof(aligned_value), 0U);
  EXPECT_EQ(value->get().value, 42);
  EXPECT_GE(allocator.size(), sizeof(aligned_value));
}

TEST(ScratchAllocator, RejectsInvalidOrExhaustedAllocations) {
  storage<sizeof(uint32_t)> buf;
  const microfmt::scratch_allocator allocator(buf.all());

  EXPECT_TRUE(allocator.allocate<uint32_t>(0).empty());
  ASSERT_FALSE(allocator.allocate<uint32_t>().empty());
  const auto used = allocator.size();
  EXPECT_TRUE(allocator.allocate<uint8_t>().empty());
  EXPECT_EQ(allocator.size(), used);
}

TEST(ScratchAllocator, AllocationsLiveTogether) {
  storage<64> buf;
  const microfmt::scratch_allocator allocator(buf.all());

  const microfmt::span<uint32_t> first = allocator.allocate<uint32_t>(2);
  const microfmt::span<uint32_t> second = allocator.allocate<uint32_t>(2);
  ASSERT_EQ(first.size(), 2U);
  ASSERT_EQ(second.size(), 2U);
  first[1] = 7;
  second[0] = 9;
  EXPECT_EQ(first[1], 7U);
  EXPECT_EQ(second[0], 9U);
  EXPECT_NE(address_of(first[1]), address_of(second[0]));
}

TEST(ScratchAllocator, SplitsOffRemainingStorage) {
  storage<64> buf;
  const microfmt::scratch_allocator allocator(buf.all());
  ASSERT_FALSE(allocator.allocate<uint32_t>().empty());

  const auto left = allocator.available();
  const microfmt::scratch_allocator child = allocator.split_rest();

  EXPECT_EQ(child.capacity(), left);
  EXPECT_EQ(allocator.available(), 0U); // the child has it now
  EXPECT_TRUE(allocator.allocate<uint8_t>().empty());
  ASSERT_FALSE(child.allocate<uint64_t>().empty());
}

TEST(ScratchAllocator, ResetReusesBackingStorage) {
  storage<32> buf;
  microfmt::scratch_allocator allocator(buf.all());

  const microfmt::span<uint64_t> first = allocator.allocate<uint64_t>();
  ASSERT_FALSE(first.empty());
  const uintptr_t first_address = address_of(first[0]);
  allocator.reset();
  const microfmt::span<uint64_t> second = allocator.allocate<uint64_t>();
  ASSERT_FALSE(second.empty());

  EXPECT_EQ(address_of(second[0]), first_address);
}

TEST(ScratchAllocator, AcceptsCharacterStorage) {
  struct alignas(std::max_align_t) {
    reloco::array<char, 32> bytes{};
  } buf;
  const microfmt::scratch_allocator allocator(microfmt::span<char>(buf.bytes));

  auto value = allocator.create<aligned_value>(7);

  ASSERT_TRUE(value);
  EXPECT_EQ(value->get().value, 7);
}

} // namespace
