// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <queue>
#include <vector>

// Independent oracle on a grid with all planar moves and all vias open.
template<class IsGoal>
std::vector<unsigned> open_grid_distances(int width, int height, int layers, IsGoal is_goal) {
    const int plane = width * height, cells = plane * layers;
    std::vector<unsigned> bfs(cells, ~0u);
    std::queue<int> pending;
    for (int cell = 0; cell < cells; ++cell)
        if (is_goal(cell)) { bfs[cell] = 0; pending.push(cell); }
    while (!pending.empty()) {
        const int cell = pending.front();
        pending.pop();
        auto discover = [&](int dest) {
            if (bfs[dest] == ~0u) { bfs[dest] = bfs[cell] + 1; pending.push(dest); }
        };
        const int x = cell % width, y = cell % plane / width;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (x+dx >= 0 && x+dx < width && y+dy >= 0 && y+dy < height)
                    discover(cell + dx + dy*width);
        for (int l = 0; l < layers; ++l) discover(l*plane + cell%plane);
    }
    return bfs;
}
