// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise the same heap implementation as the device with ties, decreases and empty/refill cycles.
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <random>
#include <set>

namespace indexed_search {
using uint = std::uint32_t;
using Key = std::uint64_t;
constexpr uint missing = ~uint{0};
using std::min;
inline uint float_bits(float f) { return std::bit_cast<uint>(f); }
inline float bits_float(uint bits) { return std::bit_cast<float>(bits); }
// This host test only exercises LaneHeap. These declarations parse the uninstantiated GPU search.
void wave_barrier();
uint wave_min(uint);
bool wave_any(bool);
uint wave_first(uint);
}
#define HR_DEVICE
#define GLOBAL
#define PRIVATE
#include "search_core.hpp"

int main() {
    using namespace indexed_search;
    constexpr unsigned count = 80;
    constexpr Key poison = ~Key{0} - 1;
    std::array<Key, count * 32> storage{};
    std::array<Node, count> nodes{};
    std::array<Key, count> current{};
    std::set<Key> gold;
    storage.fill(poison);
    for (auto& n : nodes) n.slot = missing;
    LaneHeap queue{storage.data(), nodes.data(), 0};
    auto pop = [&] {
        const Key first = *gold.begin();
        assert(queue.at(0) == first);
        queue.remove_min();
        gold.erase(first);
        assert(nodes[uint(first)].slot == missing);
    };
    std::mt19937 rng(19032);
    for (unsigned trial = 0; trial < 24000; ++trial) {
        if (trial % 113 == 0) {
            while (!gold.empty()) pop();
        } else if (!gold.empty() && rng() % 4 == 0) {
            pop();
        } else {
            const uint n = rng() % count;
            const Key k = (Key(rng() % 16) << 32) | n;
            if (nodes[n].slot == missing || k < current[n]) {
                if (nodes[n].slot != missing) gold.erase(current[n]);
                gold.insert(k);
                current[n] = k;
            }
            queue.offer(k);
        }
        assert(queue.size == gold.size());
        for (uint i = 0; i < queue.size; ++i) {
            const Key key = queue.at(i);
            assert(nodes[uint(key)].slot == i && gold.contains(key));
            if (i) assert(queue.at((i - 1) / 2) <= key);
        }
#ifdef HR_INDEXED_PRIVATE_ROOT
        assert(storage[0] == poison);
#endif
    }
    while (!gold.empty()) pop();
    assert(queue.size == 0);
}
