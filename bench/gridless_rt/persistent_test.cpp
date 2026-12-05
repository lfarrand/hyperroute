// SPDX-License-Identifier: AGPL-3.0-or-later
#include "persistent.hpp"
#include <array>
#include <iostream>
#include <stdexcept>

// A persistent output buffer must describe the current batch on every dispatch.
int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("supply the persistent shader path");
        const Box obstacle{{-3, -3, 1.75f, 0}, {3, 3, 2.25f, 0}};
        PersistentRayIndex index({obstacle}, argv[1]);
        const Ray crosses{{-5, 0, 2, 0}, {10, 0, 0, 0}};
        const Ray contained{{0, 0, 2, 0}, {1, 0, 0, 0}};
        const Ray distant{{100, 100, 2, 0}, {1, 0, 0, 0}};
        const Ray other_layer{{-5, 0, 1, 0}, {10, 0, 0, 0}};
        std::array<Ray, 4> rays{crosses, contained, other_layer, distant};
        std::array<uint32_t, 4> hits{};
        index.query(rays.data(), 4, hits.data());
        if (hits != std::array<uint32_t, 4>{1,1,0,0})
            throw std::runtime_error("wrong candidates on first dispatch");
        rays = {distant, other_layer, contained, crosses};
        index.query(rays.data(), 3, hits.data());
        if (hits[0] || hits[1] || !hits[2])
            throw std::runtime_error("stale results on second dispatch");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
