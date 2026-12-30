// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gpu_wave_tables_metal.hpp"
#include <span>
#include <utility>

namespace kr::gpu::metal {

// One layer per batch. A point segment represents a circular pad. Coordinates
// are integer nm within +/-1 m of the board origin, radii and clearance <= 1 m.
struct Point {
    int32_t x, y;
};
struct Copper {
    Point a, b;
    uint32_t radius;
};
using Pair = std::pair<uint32_t, uint32_t>; // query index, copper index
struct Clearance {
    Dispatch run;
    std::vector<Pair> candidates;
    std::vector<Pair> violations; // strictly less than clearance, CPU decision only
};
// CPU mode checks the Cartesian product. Both lists are in query-major order.
Clearance clearance(std::span<const Copper> copper, std::span<const Copper> queries, uint32_t nm,
                    Mode = Mode::automatic);

// Symmetric positive definite conductance matrix, sorted CSR, one entry per
// column per row. Ground the system first. These results are for analysis only.
struct System {
    std::vector<uint32_t> row, column;
    std::vector<double> value, rhs;
};
struct Solution : Dispatch {
    std::string precision = "fp64-cpu";
    unsigned outer_refinements = 0;
    uint64_t inner_iterations = 0;
    double relative_residual = 0, tolerance = 0;
    std::vector<double> x;
};
// Required mode refuses an unavailable device. Numerical breakdown always
// restarts from zero on CPU and records the reason. Unmet tolerance throws.
Solution solve(const System&, double tolerance, Mode = Mode::automatic);

} // namespace kr::gpu::metal
