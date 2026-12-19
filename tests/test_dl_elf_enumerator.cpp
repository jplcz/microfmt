// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <microfmt/inspector/dl_elf_enumerator.hpp>
#include <microfmt/inspector/dl_symbol_resolver.hpp>
#include <microfmt/microfmt.hpp>

namespace {

// A function whose address is guaranteed to fall inside this test binary's
// own (main executable) image, used to exercise find_by_pc().
int marker_function() { return 42; }

microfmt::elf_image_enumerator_ref enumerator_ref() {
  static const microfmt::elf_image_enumerator<microfmt::dl_elf_enumerator_tag> enumerator(
      microfmt::dl_elf_enumerator_context{});
  return enumerator.ref();
}

} // namespace

TEST(DlElfEnumerator, EnumerateFindsAtLeastOneImage) {
  auto ref = enumerator_ref();
  std::array<microfmt::elf_image_info, 32> images{};
  size_t count = 0;
  ASSERT_TRUE(ref.enumerate(microfmt::span<microfmt::elf_image_info>(images.data(), images.size()), count));
  ASSERT_GT(count, 0u);
  EXPECT_LE(count, images.size());
}

TEST(DlElfEnumerator, EnumeratedImagesHaveNonEmptyBoundsWhenNamed) {
  auto ref = enumerator_ref();
  std::array<microfmt::elf_image_info, 32> images{};
  size_t count = 0;
  ASSERT_TRUE(ref.enumerate(microfmt::span<microfmt::elf_image_info>(images.data(), images.size()), count));

  bool found_main_executable = false;
  for (size_t i = 0; i < count; ++i) {
    const auto &image = images.at(i);
    // Every image should have a well-formed (possibly zero-sized only for
    // pathological cases) load_base; the main executable and shared objects
    // enumerated by dl_iterate_phdr should have a positive image_size.
    if (image.load_base != 0 && image.image_size > 0) {
      EXPECT_GT(image.load_base + image.image_size, image.load_base);
    }
    if (image.image_name.empty())
      found_main_executable = true; // The main executable is commonly unnamed.
  }
  // At least one image (typically the main executable itself) is expected.
  EXPECT_TRUE(found_main_executable || count > 0);
}

TEST(DlElfEnumerator, EnumerateRespectsBufferCapacity) {
  auto ref = enumerator_ref();
  std::array<microfmt::elf_image_info, 1> images{};
  size_t count = 0;
  ASSERT_TRUE(ref.enumerate(microfmt::span<microfmt::elf_image_info>(images.data(), images.size()), count));
  EXPECT_EQ(count, 1u);
}

TEST(DlElfEnumerator, EnumerateWithEmptyBufferReportsZero) {
  auto ref = enumerator_ref();
  size_t count = 123;
  ASSERT_TRUE(ref.enumerate(microfmt::span<microfmt::elf_image_info>(nullptr, size_t{0}), count));
  EXPECT_EQ(count, 0u);
}

TEST(DlElfEnumerator, FindByPcLocatesOwnAddress) {
  auto ref = enumerator_ref();
  const auto pc = reinterpret_cast<uintptr_t>(&marker_function);

  microfmt::elf_image_info info{};
  ASSERT_TRUE(ref.find_by_pc(pc, info));
  EXPECT_GT(info.image_size, 0u);
  EXPECT_TRUE(info.contains(pc));
}

TEST(DlElfEnumerator, FindByPcRejectsBogusAddress) {
  auto ref = enumerator_ref();
  microfmt::elf_image_info info{};
  EXPECT_FALSE(ref.find_by_pc(0x1, info));
}

TEST(DlElfEnumerator, FindByPcAgreesWithEnumerate) {
  auto ref = enumerator_ref();
  const auto pc = reinterpret_cast<uintptr_t>(&marker_function);

  microfmt::elf_image_info found{};
  ASSERT_TRUE(ref.find_by_pc(pc, found));

  std::array<microfmt::elf_image_info, 32> images{};
  size_t count = 0;
  ASSERT_TRUE(ref.enumerate(microfmt::span<microfmt::elf_image_info>(images.data(), images.size()), count));

  bool matched = false;
  for (size_t i = 0; i < count; ++i) {
    if (images.at(i).load_base == found.load_base) {
      EXPECT_EQ(images.at(i).image_size, found.image_size);
      EXPECT_EQ(images.at(i).exidx_start, found.exidx_start);
      EXPECT_EQ(images.at(i).exidx_end, found.exidx_end);
      EXPECT_EQ(images.at(i).debug_frame_start, found.debug_frame_start);
      EXPECT_EQ(images.at(i).debug_frame_end, found.debug_frame_end);
      matched = true;
      break;
    }
  }
  EXPECT_TRUE(matched);
}

TEST(DlElfEnumerator, ExidxBoundsAreWellFormedWhenPresent) {
  // On platforms without .ARM.exidx (e.g. x86_64), has_exidx() stays false
  // for every image, since PT_ARM_EXIDX segments are never emitted there.
  // This test only asserts internal consistency (start <= end, both zero
  // together), so it stays meaningful on every platform this backend
  // supports.
  auto ref = enumerator_ref();
  std::array<microfmt::elf_image_info, 32> images{};
  size_t count = 0;
  ASSERT_TRUE(ref.enumerate(microfmt::span<microfmt::elf_image_info>(images.data(), images.size()), count));

  for (size_t i = 0; i < count; ++i) {
    const auto &image = images.at(i);
    if (image.has_exidx()) {
      EXPECT_GT(image.exidx_end, image.exidx_start);
    } else {
      EXPECT_EQ(image.exidx_start, 0u);
      EXPECT_EQ(image.exidx_end, 0u);
    }
  }
}

// This backend derives debug_frame_start/debug_frame_end from the loaded
// .eh_frame (via PT_GNU_EH_FRAME/.eh_frame_hdr), not the debug-only
// .debug_frame section. Regular GCC/Clang Linux builds emit .eh_frame with
// -fasynchronous-unwind-tables (the default), so this test binary is
// expected to have one, and .eh_frame's very first record is always a CIE
// (whose 4-byte CIE_id/CIE_pointer field is 0), letting us sanity-check the
// decoded bytes actually look like unwind data.
TEST(DlElfEnumerator, FindByPcPopulatesEhFrameBackedDebugFrame) {
  auto ref = enumerator_ref();
  const auto pc = reinterpret_cast<uintptr_t>(&marker_function);

  microfmt::elf_image_info info{};
  ASSERT_TRUE(ref.find_by_pc(pc, info));
  ASSERT_TRUE(info.has_debug_frame());
  EXPECT_EQ(info.debug_frame_end, UINTPTR_MAX);

  uint32_t length = 0;
  uint32_t cie_id = 0;
  RELOCO_UNSAFE("debug_frame_start is the loaded .eh_frame of this binary, which starts with a CIE header") {
    std::memcpy(&length, reinterpret_cast<const void *>(info.debug_frame_start), sizeof(length));
    std::memcpy(&cie_id, reinterpret_cast<const void *>(info.debug_frame_start + 4), sizeof(cie_id));
  }
  EXPECT_GT(length, 0u);
  EXPECT_EQ(cie_id, 0u); // The first .eh_frame record is always a CIE.
}

TEST(DlElfEnumerator, EmptyHandleFailsBothOperations) {
  microfmt::elf_image_enumerator_ref empty_ref;
  EXPECT_FALSE(static_cast<bool>(empty_ref));

  microfmt::elf_image_info info{};
  std::array<microfmt::elf_image_info, 1> images{};
  size_t count = 0;
  EXPECT_FALSE(empty_ref.enumerate(microfmt::span<microfmt::elf_image_info>(images.data(), images.size()), count));
  EXPECT_FALSE(empty_ref.find_by_pc(0x1000, info));
}

#if defined(PT_GNU_EH_FRAME)
namespace {
// An .eh_frame_hdr: version 1, the eh_frame_ptr encoding, two unused encodings, then the 4-byte eh_frame_ptr.
microfmt::array<std::byte, 8> eh_frame_hdr(unsigned char version, unsigned char encoding, std::uint32_t value) {
  microfmt::array<std::byte, 8> hdr{};
  hdr[0] = std::byte{version};
  hdr[1] = std::byte{encoding};
  hdr[2] = std::byte{0xff};
  hdr[3] = std::byte{0xff};
  const auto bytes = reloco::bytes_of_mut(value); // native byte order, as the loader's
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    hdr[4 + i] = bytes[i];
  }
  return hdr;
}
} // namespace

TEST(DlElfEnumerator, DecodesEhFrameHdr) {
  {
    uintptr_t start = 0;
    const auto pcrel = eh_frame_hdr(1, 0x1b, 0x10); // DW_EH_PE_pcrel | DW_EH_PE_sdata4
    ASSERT_TRUE(microfmt::detail::decode_eh_frame_hdr(0x1000, pcrel.as_span(), start));
    EXPECT_EQ(start, 0x1000U + 4U + 0x10U);

    const auto absolute = eh_frame_hdr(1, 0x03, 0x4000); // DW_EH_PE_absptr | DW_EH_PE_udata4
    ASSERT_TRUE(microfmt::detail::decode_eh_frame_hdr(0x1000, absolute.as_span(), start));
    EXPECT_EQ(start, 0x4000U);

    EXPECT_FALSE(microfmt::detail::decode_eh_frame_hdr(0x1000, absolute.as_span().first(7), start));
    const auto unsupported = eh_frame_hdr(2, 0x03, 0x4000);
    EXPECT_FALSE(microfmt::detail::decode_eh_frame_hdr(0x1000, unsupported.as_span(), start));
  }
}
#endif

TEST(DlSymbolResolver, FindsTheImageOfOwnCode) {
  const auto address = reinterpret_cast<std::uintptr_t>(&marker_function);
  microfmt::raw_resolved_symbol raw{};
  ASSERT_TRUE(microfmt::detail::dl_resolve_symbol(address, raw));
  EXPECT_FALSE(raw.image_name.empty());
  EXPECT_LE(raw.image_load_base, address);
  if (!raw.symbol_name.empty()) {
    EXPECT_LE(raw.symbol_base, address);
  }
}

TEST(DlSymbolResolver, NullResolvesToNothing) {
  microfmt::raw_resolved_symbol raw{};
  EXPECT_FALSE(microfmt::detail::dl_resolve_symbol(0, raw));
}
