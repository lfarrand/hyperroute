// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <utility>
#include <vector>

namespace kr::detail {
struct DiskFringes {
    static constexpr std::array<std::pair<int, int>, 4> shifts{{{-1,0}, {1,0}, {0,-1}, {0,1}}};
    std::array<std::vector<std::ptrdiff_t>, 4> offsets;
    std::array<std::ptrdiff_t, 4> neighbour{};

    template<class Disk>
    void build(const Disk& disk, int stride) {
        std::set<std::pair<int, int>> shape;
        for (auto [x, y] : disk) shape.emplace(x, y);
        for (unsigned i = 0; i < shifts.size(); ++i) {
            const auto [dx, dy] = shifts[i];
            neighbour[i] = std::ptrdiff_t(dy) * stride + dx;
            offsets[i].clear();
            for (auto [x, y] : disk) {
                if (!shape.contains({x - dx, y - dy}))
                    offsets[i].push_back(std::ptrdiff_t(y) * stride + x);
            }
        }
    }

    // The caller supplies an interior site and the current per-search via cache.
    template<class Site>
    int known_empty(const Site* centre, uint32_t generation) const {
        for (unsigned i = 0; i < neighbour.size(); ++i) {
            const Site& other = centre[neighbour[i]];
            if (other.seen == generation && other.occ == 0) return static_cast<int>(i);
        }
        return -1;
    }

    uint16_t maximum(const uint16_t* centre, int direction) const {
        uint16_t value = 0;
        for (auto offset : offsets[direction]) value = std::max(value, centre[offset]);
        return value;
    }
};
}  // namespace kr::detail
