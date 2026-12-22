// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "api.hpp"
#include "kr/geometry.hpp"

#include <cstdint>
#include <string>
#include <vector>

struct ReplayCapsule {
    kr::Vec2 a, b;
    int32_t radius, first_layer, last_layer;
};

struct Scene {
    std::vector<ReplayCapsule> obstacles, queries;
    std::vector<Box> boxes;
    std::vector<Node> nodes;
    std::vector<Ray> rays;
    double bvh_build_ms{};
};

Scene load_scene(const std::string& path);
// In each query row, bit i is obstacle i. Pad each row to a whole word.
std::vector<uint32_t> cpu_masks(const Scene& scene);
std::vector<uint32_t> oracle_masks(const Scene& scene);
std::vector<uint32_t> refine(const Scene& scene, const std::vector<uint32_t>& candidates);
