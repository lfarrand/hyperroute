// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

namespace kr::detail {
// One instance belongs to one routing context. Only rekeys allocate the bitmap.
struct RekeyBits {
    std::vector<std::uint64_t> words;
    std::vector<int> occupied;

    void prepare(std::size_t nodes) { words.resize((nodes + 63) / 64); }

    void add(int node) {
        const int index = node / 64;
        auto& word = words[index];
        if (!word) occupied.push_back(index);
        word |= std::uint64_t{1} << (node % 64);
    }

    template<class Visit>
    void drain(Visit visit) {
        std::sort(occupied.begin(), occupied.end());
        for (int index : occupied) {
            auto bits = words[index];
            words[index] = 0;
            while (bits) {
                visit(index * 64 + std::countr_zero(bits));
                bits &= bits - 1;
            }
        }
        occupied.clear();
    }
};
}
