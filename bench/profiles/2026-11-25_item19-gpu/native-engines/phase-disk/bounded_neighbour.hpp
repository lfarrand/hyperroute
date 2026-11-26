// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "zero_neighbour.hpp"
#include <cstdlib>

namespace kr::detail {
struct BoundedDisk : DiskFringes {
    std::array<std::vector<std::ptrdiff_t>, 4> overlap;

    template<class Disk>
    void build(const Disk& disk, int stride) {
        DiskFringes::build(disk, stride);
        // Visit common cells near the new centre first when looking for a witness.
        auto near_first = disk;
        auto distance = [](const auto& p) {
            return std::abs(static_cast<long long>(p.dx)) + std::abs(static_cast<long long>(p.dy));
        };
        std::stable_sort(near_first.begin(), near_first.end(),
                         [&](auto a, auto b) { return distance(a) < distance(b); });
        std::set<std::pair<int,int>> shape;
        for (auto [x,y] : disk) shape.emplace(x,y);
        for (unsigned i = 0; i < shifts.size(); ++i) {
            const auto [dx,dy] = shifts[i];
            overlap[i].clear();
            for (auto [x,y] : near_first)
                if (shape.contains({x - dx, y - dy})) overlap[i].push_back(std::ptrdiff_t(y)*stride + x);
        }
    }

    template<class Site>
    int known_maximum(const Site* centre, uint32_t generation) const {
        for (unsigned i = 0; i < neighbour.size(); ++i) {
            const auto& other = centre[neighbour[i]];
            // 0xfffe may be saturated; 0xffff means the via is illegal.
            if (other.seen == generation && other.occ < 0xfffe) return static_cast<int>(i);
        }
        return -1;
    }

    template<bool Audit>
    uint16_t bounded_maximum(const uint16_t* centre, int dir, uint16_t bound,
                             uint64_t& common_reads) const {
        uint16_t best = DiskFringes::maximum(centre, dir);
        if (best >= bound) return best;
        for (auto offset : overlap[dir]) {
            if constexpr (Audit) ++common_reads;
            best = std::max(best, centre[offset]);
            if (best == bound) break;
        }
        return best;
    }
};
}  // namespace kr::detail
