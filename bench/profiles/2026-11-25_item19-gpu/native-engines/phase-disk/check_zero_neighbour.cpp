// SPDX-License-Identifier: AGPL-3.0-or-later
#include "zero_neighbour.hpp"
#include <iostream>
#include <stdexcept>

struct Site {
    uint32_t seen = 0;
    uint16_t occ = UINT16_MAX;
};

int main() {
    constexpr int stride = 17, middle = 8 * stride + 8;
    constexpr uint32_t generation = 3;
    std::vector<Site> sites(stride * stride);
    std::vector<uint16_t> grid(stride * stride, 0);
    kr::detail::DiskFringes plan;
    for (int radius = 1; radius <= 6; ++radius) {
        std::vector<std::pair<int,int>> disk;
        for (int y = -radius; y <= radius; ++y)
            for (int x = -radius; x <= radius; ++x)
                if (x*x + y*y <= radius*radius && (x + 3*y) % 4 != 2) disk.emplace_back(x,y);
        plan.build(disk, stride);
        for (unsigned i = 0; i < plan.shifts.size(); ++i) {
            const auto [dx,dy] = plan.shifts[i];
            auto& old = sites[middle + dx + stride*dy];
            old = {generation - 1, 0};
            if (plan.known_empty(sites.data() + middle, generation) >= 0) throw std::runtime_error("stale hit");
            for (uint16_t occupied : {1, 65534, 65535}) {
                old = {generation, occupied};
                if (plan.known_empty(sites.data() + middle, generation) >= 0) throw std::runtime_error("occupied hit");
            }
            old = {generation, 0};
            if (plan.known_empty(sites.data() + middle, generation) != static_cast<int>(i))
                throw std::runtime_error("lost empty neighbour");
            for (int hot = 0; hot < stride * stride; ++hot) {
                grid[hot] = UINT16_MAX;
                uint16_t prev = 0, full = 0;
                for (auto [x,y] : disk) {
                    int at = middle + x + stride*y;
                    prev = std::max(prev, grid[at + dx + stride*dy]);
                    full = std::max(full, grid[at]);
                }
                if (!prev && plan.maximum(grid.data() + middle,i) != full)
                    throw std::runtime_error("fringe misses a cell or includes a foreign one");
                grid[hot] = 0;
            }
            old = {};
        }
    }
    std::cout << "Six disk shapes, four directions, 289 hot positions and stale/occupied/illegal cache records passed\n";
}
