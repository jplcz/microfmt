// SPDX-FileCopyrightText: 2026 Jarosław Pelczar <jarek@jpelczar.com>
//
// SPDX-License-Identifier: BSD-2-Clause

#include "microfmt/inspector/address_space.hpp"
#include "microfmt/inspector/remote_binary_tree.hpp"
#include "microfmt/sinks/stdio.hpp"
#include <cstddef>
#include <cstdint>

// Simulated binary search tree node structure in memory
struct BSTNode {
  BSTNode *left;
  BSTNode *right;
  int key;
  int value;
};

// Simulated tree container holding the root pointer
struct RemoteTreeContainer {
  BSTNode *root;
};

int main() {
  reloco::array<std::byte, 2048> scratch{}; // Scratch buffer used for stack partitioning & node reads
  // The structure is built from host pointers and read back by address through the local space, standing in
  // for a target's memory: both are unsafe.
  RELOCO_UNSAFE("the nodes and tree are live locals for the whole scan; the views read only them") {
    auto space_ref = microfmt::address_space_ref(microfmt::local_space_tag{});

    // Build a mock Binary Search Tree structure in memory:
    //          [40 : 400]
    //         /          \.
    //    [20 : 200]    [60 : 600]
    //      /
    // [10 : 100]
    BSTNode node10{nullptr, nullptr, 10, 100};
    BSTNode node20{&node10, nullptr, 20, 200};
    BSTNode node60{nullptr, nullptr, 60, 600};
    BSTNode node40{&node20, &node60, 40, 400};

    RemoteTreeContainer remote_tree{&node40};
    uintptr_t tree_addr = reinterpret_cast<uintptr_t>(&remote_tree);

    auto tree = microfmt::make_remote_binary_tree<int, int>(tree_addr, offsetof(RemoteTreeContainer, root),
                                                            offsetof(BSTNode, left), offsetof(BSTNode, right),
                                                            offsetof(BSTNode, key), offsetof(BSTNode, value));

    // Configure formatting options (e.g., custom key-value separators and
    // brackets)
    microfmt::container_options tree_opts{
        .kv_separator = " => ", .entry_separator = ", ", .open_bracket = "{ ", .close_bracket = " }"};

    auto container_view = tree.view(space_ref, reloco::span<std::byte>(scratch), tree_opts);

    // Print the inspected tree (In-order traversal outputs sorted keys: 10,
    // 20, 40, 60)
    microfmt::print("Inspected BST: {}\n", container_view);
    // Expected Output: Inspected BST: { 10 => 100, 20 => 200, 40 => 400, 60 =>
    // 600 }
  }
  return 0;
}