// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace kr::intel_cuda {
using Word = std::uint32_t;
using Words = std::vector<Word>;
constexpr Word infinity = UINT32_MAX;

// Same exact binary unit as raster::Params. Origin is the first cell centre.
// A disk is a degenerate capsule. A polygon has at least three points.
struct Point {
    int x, y;
};
enum class Test : Word { Clearance, Ring, Closed };
struct Shape {
    Test test;
    Word clearance;
    std::vector<Point> vertices;
    Word radius = 0; // physical capsule radius
};
struct Grid {
    Word width, height;
};
struct Raster {
    Words occupancy, zone;
    std::vector<int> ids, sizes;
    int main = -1, count = 0;
    std::vector<std::uint64_t> squared;
    bool operator==(const Raster&) const = default;
};

struct Span {
    int dy, left, right;
};
// Frozen counts (exact or margin), router static_cell words, and the union of
// exact rim conflicts for the representative net(s) in build_wave_classes.
// CSR encodes already legal FORWARD transitions including via landings.
struct Edge {
    Word to, cost;
};
struct Wave {
    Grid grid;
    Word layers;
    std::vector<Span> disk;
    Words counts, cells, rim, row, goals;
    std::vector<Edge> edges;
};
struct Region {
    Word first, count;
};
struct Tables {
    Words occupancy;
    std::vector<int> blocker;
    Words distance;
    bool operator==(const Tables&) const = default;
};
struct Segment {
    Point a, b;
};
struct Matrix {
    Words row, column;
    std::vector<double> value, rhs;
};
enum class Refusal { shaderFloat64_unsupported, vulkan_solver_unavailable };
struct Solution {
    Refusal refusal;
    std::vector<double> cpu_fp64;
    double relative_residual;
};

class Intel {
  public:
    explicit Intel(std::span<const Word> spirv);
    ~Intel();
    std::string name() const;
    bool float64() const;
    void poison(Word pattern);
    // Union of static stamps. First outline minus subsequent holes. Labels
    // refer to unoccupied zone cells. EDT seeds are independent of the zone.
    Raster raster(Grid, Word pitch, std::span<const Shape> stamps, std::span<const Shape> outlines,
                  std::span<const Word> seeds);
    Tables wave(const Wave&, std::span<const Region> dirty);
    // Query-major conservative mask. Confirm retained pairs with exact CPU tests.
    Words candidates(std::span<const Segment> queries, std::span<const Segment> obstacles, Word clearance);
    Solution solve(const Matrix&) const;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace kr::intel_cuda
