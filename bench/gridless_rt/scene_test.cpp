// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scene.hpp"
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::invalid_argument("usage: scene_test boundary.replay");
        const auto scene = load_scene(argv[1]);
        const std::vector<uint32_t> expected = {
            1, 0,  0, 0,  1, 0,  0, 0,  8, 0,  1, 0,  0, 0,
            2, 0,  0, 0,  0, 0,  1, 0,  0x80000000u, 1,  18, 0
        };
        const auto oracle = oracle_masks(scene);
        const auto broad = cpu_masks(scene);
        if (oracle != expected) throw std::runtime_error("reference disagrees with boundary fixture");
        if (!(broad.at(2 * 9) & 4)) throw std::runtime_error("missing expected diagonal box candidate");
        if (refine(scene, broad) != expected) throw std::runtime_error("BVH + exact test disagrees with boundary fixture");
        std::cout << "Boundary fixture passed. " << scene.rays.size() << " queries, " << scene.boxes.size() << " obstacles.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
