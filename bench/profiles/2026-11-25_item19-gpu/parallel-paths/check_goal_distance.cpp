// SPDX-License-Identifier: AGPL-3.0-or-later
// Compare every integral-image bound with independent multisource unit-cost BFS
// on an open grid. A via may reach any other layer at the same x and y.
#include "goal_distance.hpp"
#include "../forward-batches/window.hpp"
#include <iostream>
#include "open_grid_reference.hpp"

size_t verify(const Job& job) {
    const int plane = job.w * job.h, cells = plane * job.layers;
    std::vector<unsigned> sums(cells);
    const int words = job.weighted ? 4 : 2;
    for (int cell = 0; cell < cells; ++cell) {
        const bool goal = job.graph[cell * words] & 256u;
        const int x = cell % job.w, y = cell % plane / job.w;
        const unsigned* layer = sums.data() + cell / plane * plane;
        sums[cell] = goal + goal_distance::prefix(layer, job.w, x-1, y)
                     + goal_distance::prefix(layer, job.w, x, y-1)
                     - goal_distance::prefix(layer, job.w, x-1, y-1);
    }
    auto bfs = open_grid_distances(job.w, job.h, job.layers, [&](int cell) { return job.graph[cell * words] & 256u; });
    for (int cell = 0; cell < cells; ++cell)
        if (goal_distance::remaining(sums.data(), job.w, job.h, job.layers, cell) != bfs[cell])
            throw std::runtime_error("geometric bound disagrees with open-grid BFS");
    return cells;
}

int main(int argc, char** argv) {
    // Include empty and full goal sets, disjoint layers and equidistant goals.
    Job tiny{};
    tiny.w = tiny.h = tiny.layers = 2;
    tiny.graph.resize(16);
    for (unsigned mask = 0; mask < 256; ++mask) {
        for (int i = 0; i < 8; ++i) tiny.graph[2*i] = mask & (1u << i) ? 256 : 0;
        verify(tiny);
    }
    size_t cells = 0;
    for (int i = 1; i < argc; ++i) cells += verify(load(argv[i]));
    std::cout << "256 goal layouts and " << cells << " cells in " << argc-1 << " captures verified\n";
}
