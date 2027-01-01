// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct ThermalDcBoard;
struct ThermalDcOptions;
}

namespace kr::thermal_exchange {
using Vector = std::vector<double>;
struct Node {
    double capacity_j_k, exposed_m2, power_w;
};
struct Link {
    std::size_t a, b;
    double conductance_w_k;
};
struct Network {
    std::vector<Node> nodes;
    std::vector<Link> links;
};
// Piecewise-isothermal Galerkin projection. Assign strongly coupled regions
// the same zero-based group. Empty grouping retains the full network.
// C and exposed area are diagonal. G is the row-major internal Laplacian.
class Rom {
  public:
    explicit Rom(const Network &, std::vector<std::size_t> groups = {});
    // Merge equivalent nodes by repeated refinement of the weighted graph.
    // This preserves the response for any uniform film and initial temperature.
    static Rom reduce(const Network &);
    const Vector &capacity() const {
        return c_;
    }
    const Vector &conductance() const {
        return g_;
    }
    const Vector &area() const {
        return area_;
    }
    const Vector &power() const {
        return p_;
    }
    Vector expand(const Vector &reduced) const;
    Vector steady(double h, double ambient_c, double load = 1) const;
    Vector step(const Vector &previous_c, double dt_s, double h, double ambient_c, double load = 1) const;

  private:
    Vector solve(const Vector &, double inverse_dt, double h, double ambient, double load) const;
    std::vector<std::size_t> group_;
    Vector c_, g_, area_, p_;
};

struct Rect {
    double x0, y0, x1, y1; // metres within grid, lower left origin
};
struct Loss {
    Rect region;
    double joule_w, component_w;
};
struct Sample {
    double fraction, joule_w, component_w;
};
struct Layer {
    double thickness_m;
    std::vector<Rect> copper;
    std::vector<Loss> losses;
    std::vector<Sample> samples{}; // Native cell values instead of rectangles.
};
struct Material {
    double k_w_mk, cte_ppm_k, modulus_gpa;
    double k_z_w_mk{}; // Zero selects the in-plane value.
};
struct Grid {
    int nx, ny;
    double dx_m, dy_m;
    std::vector<Layer> layers;
    Material laminate{0.3, 14, 20}, copper{400, 17, 110};
};
struct BoardModel {
    Network network; // All thermal sheets, including internal dielectric nodes.
    std::vector<std::size_t> copper_nodes; // Indexed like ThermalSolveResult::cell_temp_c.
    Grid grid; // Physical copper and dielectric plies, starting at the top.
};
// Supply cell_joule_w from the same DC grid. Heat capacities are in J/(m^3 K).
BoardModel extract_board(const ThermalDcBoard &, const ThermalDcOptions &, const Vector &cell_joule_w,
                         double copper_cv = 3.45e6, double laminate_cv = 1.8e6);

struct Cell {
    double fraction, k_xy, k_z, cte_ppm_k, modulus_gpa, joule_w, component_w, density_w_m3;
};
struct Spatial {
    std::vector<Cell> cells; // x fastest, then y, then layer
    std::string json, ecxml, vtk;
};
Spatial rasterize(const Grid &);

enum class Fmi { two, three };
struct Package {
    std::string model_description, source, archive; // complete source FMU ZIP
};
// Power is specified per enabled channel at one ampere. All states start
// at ambient. The observation port is the selected reduced node.
Package package(const Rom &, Fmi, double dt_s, double h, double ambient_c, std::size_t port = 0);

// IDF metric profile. Vertex angle is the included arc from the preceding
// vertex. Closed loops repeat the start. Circles use center and rim (+/-360 degrees).
struct Vertex {
    double x, y, angle{};
};
using Loop = std::vector<Vertex>;
struct Hole {
    double diameter, x, y;
    std::string plating = "NPTH", owner = "BOARD", purpose = "MTG", authority = "ECAD";
};
struct Keepout {
    std::string side;
    double height;
    Loop outline;
};
struct Component {
    std::string geometry, part;
    double height;
    Loop outline;
    bool mechanical{};
};
struct Placement {
    std::string geometry, part, ref;
    double x, y, z, rotation;
    std::string side, status;
};
struct Board {
    std::string name;
    double thickness{};
    std::vector<Loop> contours; // outer boundary followed by every cutout
    std::vector<Hole> holes;
    std::vector<Keepout> keepouts;
    std::vector<Component> components;
    std::vector<Placement> placements;
};
struct Exchange {
    Board board;
    std::vector<std::string> losses;
};
struct Files {
    std::string emn, emp;
    std::vector<std::string> losses;
};
// Preserve losses on re-export. Malformed supported geometry fails closed.
[[nodiscard]] Exchange read_idf(std::string_view emn, std::string_view emp);
[[nodiscard]] Files write_idf(const Exchange &);
} // namespace kr::thermal_exchange
