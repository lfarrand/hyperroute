// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <random>

namespace indexed_search {
using uint = std::uint32_t;
using Key = std::uint64_t;
constexpr uint missing = ~uint{0};
}
#define HR_DEVICE
#include "priority_band.hpp"

int main() {
    using namespace indexed_search;
    std::mt19937 rng(19033);
    for (uint bits = 0; bits <= 20; ++bits) {
        PriorityBand band{bits, 0};
        const uint mask = (1u << bits) - 1;
        // Both endpoints of the code range must be ambiguous, even for an exact fit.
        assert(band.project(0) == 0);
        assert(band.project((Key(band.delta_limit()) << 32) | mask) == missing);
        assert(band.project(~Key{0}) == missing);
        for (unsigned trial = 0; trial < 8192; ++trial) {
            const uint previous = rng();
            band.center_on(previous);
            const uint delta = band.delta_limit();
            std::array<Key, 32> keys{};
            for (uint lane = 0; lane < keys.size(); ++lane) {
                // Include tied priorities, empty lanes, and values near integer wrap or either band edge.
                const uint choices[] = {previous, band.base, band.base - 1, band.base + delta,
                                        band.base + delta + 1, previous + uint(rng() % 5), uint(rng())};
                const uint priority = trial % 4 == 0 ? previous : choices[rng() % 7];
                keys[lane] = rng() % 8 ? (Key(priority) << 32) | (rng() & mask) : ~Key{0};
            }
            const Key minimum = *std::min_element(keys.begin(), keys.end());
            uint packed = missing;
            for (Key k : keys) packed = std::min(packed, band.project(k));
            assert(packed == band.project(minimum));
            if (packed != 0 && packed != missing) assert(band.restore(packed) == minimum);
        }
    }
}
