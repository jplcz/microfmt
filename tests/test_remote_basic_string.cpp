// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include <microfmt/inspector/remote_basic_string.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

namespace {

template <typename T> uintptr_t address_of(const T &object) noexcept { return reinterpret_cast<uintptr_t>(&object); }

// The local space reads this process's memory at any address: the tests hand it only their own live objects.
RELOCO_UNSAFE("every address read through it is a live object of the calling test")
microfmt::address_space_ref local_space() {
  RELOCO_UNSAFE("this function is itself unsafe, with the same contract") {
    return microfmt::address_space_ref(microfmt::local_space_tag{});
  }
}

struct pointer_string {
  uintptr_t data;
  size_t size;
};

struct size_selected_string {
  uintptr_t data;
  size_t size;
  reloco::array<char, 8> inline_data;
};

TEST(RemoteBasicString, RendersPointerAndSizeLayoutInChunks) {
  RELOCO_UNSAFE("the views read this test's own live strings through the local address space") {
    const char text[] = "remote string";
    const pointer_string value{address_of(text), sizeof(text) - 1};
    char scratch[4]{};
    const auto layout = microfmt::remote_basic_string_traits::pointer_size_layout<uintptr_t, size_t>(
        offsetof(pointer_string, data), offsetof(pointer_string, size));
    const auto view = microfmt::make_remote_basic_string_view(address_of(value), local_space(), scratch, layout);
    {
      const auto result5 = microfmt::format<32>("{}", view);

      EXPECT_EQ(result5.view(), "remote string");
    }
  }
}

TEST(RemoteBasicString, PreservesEmbeddedNullCharacters) {
  RELOCO_UNSAFE("the views read this test's own live strings through the local address space") {
    const char text[] = {'a', '\0', 'b'};
    const pointer_string value{address_of(text), sizeof(text)};
    char scratch[2]{};
    const auto layout = microfmt::remote_basic_string_traits::pointer_size_layout<uintptr_t, size_t>(
        offsetof(pointer_string, data), offsetof(pointer_string, size));
    const auto view = microfmt::make_remote_basic_string_view(address_of(value), local_space(), scratch, layout);
    const auto output = microfmt::format<8>("{}", view);

    EXPECT_EQ(output.view(), reloco::string_view(text, sizeof(text)));
  }
}

TEST(RemoteBasicString, SelectsInlineStorageAndTruncates) {
  RELOCO_UNSAFE("the views read this test's own live strings through the local address space") {
    size_selected_string value{};
    value.size = 6;
    value.inline_data[0] = 'i';
    value.inline_data[1] = 'n';
    value.inline_data[2] = 'l';
    value.inline_data[3] = 'i';
    value.inline_data[4] = 'n';
    value.inline_data[5] = 'e';

    char scratch[3]{};
    const auto layout = microfmt::remote_basic_string_traits::size_selected_layout<uintptr_t, size_t>(
        offsetof(size_selected_string, data), offsetof(size_selected_string, size),
        offsetof(size_selected_string, inline_data), 7);
    const auto view = microfmt::make_remote_basic_string_view(address_of(value), local_space(), scratch, layout, 4);
    {
      const auto result4 = microfmt::format<16>("{}", view);

      EXPECT_EQ(result4.view(), "inli...");
    }
  }
}

TEST(RemoteBasicString, SelectsHeapStorageAndReportsFaults) {
  RELOCO_UNSAFE("the views read this test's own live strings through the local address space") {
    const char text[] = "heap backed";
    size_selected_string value{address_of(text), sizeof(text) - 1, {}};
    char scratch[5]{};
    const auto layout = microfmt::remote_basic_string_traits::size_selected_layout<uintptr_t, size_t>(
        offsetof(size_selected_string, data), offsetof(size_selected_string, size),
        offsetof(size_selected_string, inline_data), 7);
    const auto view = microfmt::make_remote_basic_string_view(address_of(value), local_space(), scratch, layout);
    {
      const auto result3 = microfmt::format<32>("{}", view);
      EXPECT_EQ(result3.view(), "heap backed");
    }

    value.data = 0;
    {
      const auto result1 = microfmt::format<32>("<fault@{:#x}>", address_of(value));
      {
        const auto result2 = microfmt::format<32>("{}", view);
        EXPECT_EQ(result2.view(), result1.view());
      }
    }
  }
}

TEST(RemoteBasicString, SupportsExplicitLayoutCallbacks) {
  RELOCO_UNSAFE("the views read this test's own live strings through the local address space") {
    struct callback_state {
      ptrdiff_t data_offset;
      ptrdiff_t size_offset;
    };

    const char text[] = "callback";
    const pointer_string value{address_of(text), sizeof(text) - 1};
    char scratch[3]{};
    const callback_state state{offsetof(pointer_string, data), offsetof(pointer_string, size)};
    const auto layout = microfmt::remote_basic_string_traits::callback_layout(
        [state](microfmt::address_space_ref space, uintptr_t object_address, size_t &size) noexcept {
          return static_cast<bool>(space.read(object_address + static_cast<uintptr_t>(state.size_offset), size));
        },
        [state](microfmt::address_space_ref space, uintptr_t object_address, uintptr_t &data_address, size_t) noexcept {
          return static_cast<bool>(
              space.read(object_address + static_cast<uintptr_t>(state.data_offset), data_address));
        });
    const auto view = microfmt::make_remote_basic_string_view(address_of(value), local_space(), scratch, layout);
    {
      const auto result0 = microfmt::format<16>("{}", view);

      EXPECT_EQ(result0.view(), "callback");
    }
  }
}

} // namespace
