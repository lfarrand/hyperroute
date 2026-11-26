// SPDX-License-Identifier: AGPL-3.0-or-later
// Count the parent comparisons and moves in LaneHeap::offer during seed initialization.
#include "batch.hpp"
#include <functional>
#include <iostream>

int main(int argc, char** argv) {
    using namespace indexed_search;
    using Key = std::uint64_t;
    std::cout << "file,seeds,nonempty_lanes,already_heaps,comparisons,moved_seeds,parent_moves\n";
    for (int i = 1; i < argc; ++i) {
        Batch batch;
        batch.add(argv[i]);
        const auto& window = batch.windows.front();
        unsigned nonempty = 0, already_heaps = 0, comparisons = 0, moved = 0, moves = 0;
        for (unsigned lane = 0; lane < 32; ++lane) {
            std::vector<Key> offered, heap;
            for (unsigned j = window.seed_offsets[lane]; j < window.seed_offsets[lane + 1]; ++j) {
                const auto node = batch.seeds[j].node;
                const auto priority = std::bit_cast<U>(batch.cells[node].heuristic) | 0x80000000u;
                const Key key = (Key{priority} << 32) | node;
                offered.push_back(key);
                auto position = heap.size();
                heap.push_back(key);
                while (position > 0) {
                    const auto parent = (position - 1) / 2;
                    ++comparisons;
                    if (heap[parent] <= key) break;
                    heap[position] = heap[parent];
                    position = parent;
                    ++moves;
                }
                heap[position] = key;
                moved += position != heap.size() - 1;
            }
            if (heap.empty()) continue;
            ++nonempty;
            already_heaps += std::is_heap(offered.begin(), offered.end(), std::greater<Key>{});
            if (!std::is_heap(heap.begin(), heap.end(), std::greater<Key>{}))
                throw std::runtime_error("invalid seed heap");
            std::sort_heap(heap.begin(), heap.end(), std::greater<Key>{});
            std::sort(offered.begin(), offered.end(), std::greater<Key>{});
            if (heap != offered) throw std::runtime_error("seed keys changed during insertion");
        }
        std::cout << argv[i] << ',' << batch.seeds.size() << ',' << nonempty << ',' << already_heaps
                  << ',' << comparisons << ',' << moved << ',' << moves << '\n';
    }
}
