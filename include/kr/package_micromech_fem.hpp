// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <array>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kr {
struct MaterialSelection;
}

// Small strain screens in mm, N, MPa, seconds and degrees C. No cure kinetics
// or fatigue-life inference. Directions in r-z are radial, axial, hoop.
namespace kr::fem {
using Vec = std::array<double, 3>;
using Tensor = std::array<double, 6>; // xx yy zz xy yz xz, engineering shear strains
using Matrix = std::array<Tensor, 6>;
enum class Mode { plane_stress, plane_strain, axisymmetric, solid };
struct Element {
    std::vector<size_t> nodes; // corners then 01,12,20[,03,13,23]
    size_t material = 0, birth = 0;
};
struct Mesh {
    Mode mode = Mode::plane_stress;
    double depth_mm = 1; // planar only
    std::vector<Vec> points;
    std::vector<Element> cells;
    int dim() const { return mode == Mode::solid ? 3 : 2; }
};
struct Branch {
    double fraction, tau_s;
};
struct Wlf {
    double c1, c2, reference_c;
};
enum class Symmetry { isotropic, orthotropic, anisotropic };
enum class Relaxation { shear, proportional };
struct Material {
    Matrix stiffness{};
    Vec alpha{}; // per K
    std::optional<double> tg_c;
    Vec above{};
    std::vector<Branch> prony; // Maxwell branches
    std::optional<Wlf> shift;
    // A record replaces all direct constants. Use Pa for E and Cij.
    std::shared_ptr<const MaterialSelection> record{};
    Symmetry symmetry = Symmetry::isotropic;
    Relaxation relaxation = Relaxation::shear; // proportional also relaxes the bulk modulus
};
Matrix isotropic(double e_mpa, double nu);
Matrix orthotropic(Vec young, Vec nu_xy_yz_xz, Vec shear_xy_yz_xz);
struct NodeValue {
    size_t node;
    int axis;
    double value;
};
struct Stage {
    // After the initial stage, equilibrate the previous stage at this temperature.
    std::optional<double> activation_c; // stress-free temperature of newly bonded elements
    // Direct constant fixtures use 0 C if the temperature is absent.
    // A material record requires an explicit temperature or a nodal field.
    static constexpr double unset_c = -std::numeric_limits<double>::max();
    double temperature_c = unset_c;
    double uniform_c() const { return temperature_c == unset_c ? 0 : temperature_c; }
    double hold_s = 0;
    std::vector<NodeValue> fixed, loads; // absolute, in nodal frame, omitted supports released
    std::vector<double> nodal_c;         // overrides uniform final temperature (elastic only)
    std::vector<double> swelling;        // isotropic free strain, cell-major then local node
};
struct Model {
    Mesh mesh;
    std::vector<Material> materials;
    std::vector<Stage> stages;
    std::vector<double> frame_rad; // optional rotation of nodal x,y axes
    std::vector<size_t> master;    // optional periodic equivalences in nodal frame
};
struct Sample {
    Vec position{};
    Tensor stress{}, strain{};
    double volume = 0;
    size_t cell = 0;
};
struct Balance {
    Vec force_n{}, moment_n_mm{}; // Sum of loads and support forces about the origin.
    double free_residual_n = 0;   // Largest force on a free degree of freedom after ties.
};
struct State {
    std::vector<Vec> displacement, reaction; // global axes
    std::vector<Sample> samples;             // integration points
    Balance balance{};
};
struct Report {
    static constexpr const char* scope = "Small strain screen only. No chemical cure kinetics, fracture "
                                         "prediction or fatigue-life certification.";
    std::string unassessed;
    std::vector<State> history;
};
// Workers prepare independent material records. Assembly uses mesh order.
Report solve(const Model&, unsigned workers = 1);
// Elastic stress at specified barycentric coordinates for a single build stage.
Sample probe(const Model&, const State&, size_t cell, std::array<double, 4> barycentric);
// Straight-sided elevation. Returns old-to-new node map. Apply loads after elevation.
std::vector<size_t> elevate(Mesh&);
struct Layer {
    double thickness;
    size_t material, birth = 0;
};
// Bottom up. Include finite thickness bond layers explicitly. Align columns
// through thickness for staged additions. Newly activated nodes inherit the
// closest prior surface displacement in that column (zero for new columns).
// Use stack for glass cores and their build-up plies. Die/bump shoulders
// snap to cell boundaries. Bumps use a rectangular section between pads.
Mesh stack(double span, const std::vector<Layer>&, int along, int through);
Mesh die_underfill(double span, double die_width, Layer substrate, Layer underfill, Layer die, int along,
                   int through);
Mesh bump(double pitch, double diameter, Layer bottom, Layer joint, Layer top, int along, int through);
// Use an even division count for the strip. The supports remove rigid motion.
// A stage with explicit supports replaces the free supports for that stage.
struct Strip {
    Model model;
    size_t left, middle, right;
};
Strip free_strip(Mesh, std::vector<Material>, std::vector<Stage>);
struct ViaOptions {
    // Set the in-plane strain of a square array. Use outer = half the pitch.
    // Use sectors subdivisions in the 45 degree wedge. Use isotropic materials.
    std::optional<double> pitch_strain{};
    double pad_radius = 0, pad_thickness = 0; // Optional top metal pad.
};
// Concentric plated hole (bore > 0) or filled TSV. A nonzero sector count
// generates one cyclic 3D sector by default. Material 0 metal, 1 host, bottom on rollers.
Model via(double bore, double metal_radius, double outer, double height, int radial, int axial,
          int sectors, Material metal, Material host, double bond_c, double end_c,
          ViaOptions options = {});
struct Ring {
    double radial_mpa, hoop_mpa, protrusion_mm, axial_mpa;
};
std::optional<Ring> ring(const Model&, const State&, double r_min, double r_max, double end_offset);
double bow(const State&, size_t left, size_t middle, size_t right); // signed midspan relative to chord

namespace detail {
void require(bool, const char*);
struct Shape {
    int count = 0;
    double dv = 0;
    Vec x{};
    std::array<double, 10> n{};
    std::array<Vec, 10> grad{};
};
std::vector<Shape> quadrature(const Mesh&, const Element&);
// Symmetric positive definite upper band, in mesh order.
class System {
    size_t n, width;
    std::vector<double> data;

public:
    System(size_t n, size_t bandwidth);
    double& at(size_t i, size_t j);
    double at(size_t i, size_t j) const {
        if (i > j)
            return at(j, i);
        return data.at(i * width + j - i);
    }
    std::vector<double> solve(std::vector<double> rhs,
                              const std::vector<std::optional<double>>& fixed) const;
};
} // namespace detail
} // namespace kr::fem
