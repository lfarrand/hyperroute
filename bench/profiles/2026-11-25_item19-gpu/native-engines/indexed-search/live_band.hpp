// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <bit>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
namespace indexed_search {
using uint = std::uint32_t;
using Key = std::uint64_t;
constexpr uint missing = ~uint{0};
}
#define HR_DEVICE
#include "priority_band.hpp"
#undef HR_DEVICE

namespace indexed_search {
struct LiveBand {
    uint width, height, layers;
    PriorityBand band;
    unsigned long long fast{}, low{}, high{}, filtered{}, rekeys{}, drained{};

    LiveBand(uint w, uint h, uint l) : width(w), height(h), layers(l), band{} {
        const Key count = Key(w) * h * l;
        if (!count || count > 0x80000000ULL) throw std::logic_error("invalid live window");
        band.node_bits = std::bit_width(static_cast<uint>(count - 1));
    }
    void accepted(Key key, int layer, int x, int y) {
        if (uint(layer) >= layers || uint(x) >= width || uint(y) >= height)
            throw std::logic_error("accepted node outside live window");
        const uint local = (uint(layer) * height + uint(y)) * width + uint(x);
        const Key local_key = (key & 0xffffffff00000000ULL) | local;
        const uint packed = band.project(local_key);
        if (packed == 0) ++low;
        else if (packed == missing) ++high;
        else {
            if (band.restore(packed) != local_key) throw std::logic_error("live key differs");
            ++fast;
        }
        band.center_on(uint(key >> 32));
    }
    void rekey() {
        band.base = 0;
        ++rekeys;
    }
    ~LiveBand() {
        std::fprintf(stderr, "hr_priority_band %u %u %u %u %llu %llu %llu %llu %llu %llu\n",
                     width, height, layers, band.node_bits, fast, low, high, filtered, rekeys, drained);
    }
};
}
