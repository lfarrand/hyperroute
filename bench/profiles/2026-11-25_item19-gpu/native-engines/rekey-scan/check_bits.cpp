// SPDX-License-Identifier: AGPL-3.0-or-later
#include "rekey_bits.hpp"
#include <cassert>
#include <random>
#include <set>

int main() {
    kr::detail::RekeyBits bitmap;
    std::mt19937 random(19501);
    for (int count : {0, 1, 63, 64, 65, 4095, 4096, 4097, 17121, 65}) {
        bitmap.prepare(count);
        for (int round = 0; round < 8; ++round) {
            std::set<int> expected, occupied;
            for (int i = 0; i < count && round != 0; ++i) {
                int node = i % 4 == 0 ? count - 1 : int(random() % count);
                expected.insert(node);
                occupied.insert(node / 64);
                bitmap.add(node);
            }
            assert(bitmap.occupied.size() == occupied.size());
            std::vector<int> actual;
            bitmap.drain([&](int n) { actual.push_back(n); });
            assert(std::vector<int>(expected.begin(), expected.end()) == actual);
            assert(bitmap.occupied.empty());
            assert(std::all_of(bitmap.words.begin(), bitmap.words.end(), [](auto n){ return n == 0; }));
        }
    }
}
