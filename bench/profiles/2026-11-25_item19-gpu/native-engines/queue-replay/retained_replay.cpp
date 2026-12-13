// SPDX-License-Identifier: AGPL-3.0-or-later
#include "astar_heap.hpp"
#include <array>
#include <fstream>
#include <functional>
#include <iostream>
#include <queue>
#include <random>
#include <stdexcept>

using Key = std::uint64_t;
using Heap = kr::detail::RadixHeap;
using Oracle = std::priority_queue<Key, std::vector<Key>, std::greater<Key>>;

static void pop_checked(Heap& heap, Oracle& oracle, Key expected) {
    if (oracle.empty() || heap.empty() || heap.size() != oracle.size() ||
        oracle.top() != expected || heap.pop() != expected)
        throw std::runtime_error("priority or queue size differs");
    oracle.pop();
}

static void check_mixed_offers() {
    Heap heap;
    std::mt19937_64 random(1936);
    for (int pass = 0; pass < 64; ++pass) {
        heap.clear();
        Oracle oracle;
        auto push = [&](Key key) { heap.push(key); oracle.push(key); };
        // The higher bucket must survive moving the pivot. Exercise both input orders,
        // duplicate pairs, and offers equal to, between and below the two keys.
        for (Key key : std::array<Key, 3>{UINT64_MAX, 8u + (pass % 2 ? 5u : 0u),
                                          8u + (pass % 3 ? 0u : 5u)}) push(key);
        pop_checked(heap, oracle, oracle.top());
        for (Key key : {7u, 8u, 11u, 13u, 14u}) push(key);
        for (int i = 0; i < 4096; ++i) {
            if (oracle.empty() || (random() & 1)) {
                Key key = random();
                if (i % 3 == 0) key &= 15;
                push(key);
            } else pop_checked(heap, oracle, oracle.top());
        }
        if (pass % 2 == 0)
            while (!oracle.empty()) pop_checked(heap, oracle, oracle.top());
        if (heap.size() != oracle.size()) throw std::runtime_error("final size differs");
    }
}

template<class T> static T read_word(std::istream& in) {
    T word = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        int byte = in.get();
        if (byte == std::char_traits<char>::eof()) throw std::runtime_error("truncated word");
        word |= static_cast<T>(byte) << (8 * i);
    }
    return word;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    check_mixed_offers();
    std::ifstream in(argv[1], std::ios::binary);
    std::array<char, 4> magic;
    if (!in.read(magic.data(), magic.size()) || magic != std::array<char, 4>{'H','R','Q','1'})
        throw std::runtime_error("bad HRQ1 header");
    Heap heap;
    std::cout << "window,pushes,pops,left,single,pairs,equal_pairs,large,large_entries,low_pushes,zero_pops\n";
    for (int w = 0; in.peek() != std::char_traits<char>::eof(); ++w) {
        heap.clear();
        heap.counts = {};
        Oracle oracle;
        auto n = read_word<std::uint32_t>(in);
        std::uint32_t pops = 0;
        for (std::uint32_t i = 0; i < n; ++i) {
            auto op = read_word<Key>(in);
            constexpr Key high = Key{1} << 63;
            if (op & high) {
                pop_checked(heap, oracle, op);
                ++pops;
            } else {
                heap.push(op | high);
                oracle.push(op | high);
            }
        }
        if (heap.size() != oracle.size()) throw std::runtime_error("window size differs");
        const auto& c = heap.counts;
        std::cout << w << ',' << n - pops << ',' << pops << ',' << heap.size() << ','
                  << c.single << ',' << c.pairs << ',' << c.equal_pairs << ',' << c.large << ','
                  << c.large_entries << ',' << c.low_pushes << ',' << c.zero_pops << '\n';
    }
    if (in.bad()) throw std::runtime_error("trace read error");
}
