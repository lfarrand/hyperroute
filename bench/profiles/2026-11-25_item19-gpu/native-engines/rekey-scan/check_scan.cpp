// SPDX-License-Identifier: AGPL-3.0-or-later
#include "astar_heap.hpp"
#include <algorithm>
#include <cassert>
#include <random>

static void compare(const kr::detail::RadixHeap& heap) {
    std::vector<uint64_t> keys;
    heap.for_each_key([&](uint64_t key) { keys.push_back(key); });
    auto ordered = heap;
    assert(keys.size() == ordered.size());
    std::sort(keys.begin(), keys.end());
    for (uint64_t key : keys) assert(ordered.pop() == key);
    assert(ordered.empty());
}

int main() {
    kr::detail::RadixHeap heap;
    compare(heap);
    heap.push(70);
    assert(heap.pop() == 70);
    for (uint64_t key : {1, 3, 3, 70, 70, 90, 97}) heap.push(key);
    compare(heap);  // lower heap, bucket zero, higher buckets and duplicate keys
    heap.clear();
    std::mt19937_64 random(19);
    for (unsigned round = 0; round < 200; ++round) {
        for (unsigned i = 0; i < 500; ++i) {
            if (random() % 3 == 0 && !heap.empty()) heap.pop();
            else heap.push(i % 5 == 0 ? 17 : random());
        }
        compare(heap);
        heap.clear();
    }
}
