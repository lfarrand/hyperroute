// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <optional>
#include <vector>

// Linear SI screening of electronic ceramics and quiescent air only.
// Excludes underwater sonar, nonlinear ferroelectric switching and SAW nanofab.
namespace kr::vibro {
using Complex = std::complex<double>;
using Point = std::array<double, 3>;
using Counts = std::array<unsigned, 3>;
template <unsigned Rows, unsigned Cols> using Tensor = std::array<std::array<double, Cols>, Rows>;
struct Ceramic {
    double density_kg_m3 = 0, loss_factor = 0, band_low_hz = 0, band_high_hz = 0;
    // Engineering strain order xx,yy,zz,yz,xz,xy. Fixed-field stiffness,
    // stress-charge piezo coefficients and clamped permittivity.
    Tensor<6, 6> elastic_pa{};
    std::optional<Tensor<3, 6>> piezo_c_m2;
    Tensor<3, 3> permittivity_f_m{};
};
// Q1 brick grid with up to 256 nodes and 384 free displacement coordinates.
struct Brick {
    Point lengths_m{};
    Counts cells{};
    Ceramic material;
    // Alternating z electrodes connected in parallel, alternating poling.
    unsigned layers = 1;
    std::array<bool, 3> restrained{}; // constrain whole displacement components
    bool fixed_base = false;
    double mount_n_m = 0; // total normal stiffness distributed over z=0
};
enum class Termination { Open, Short, Shunt, Driven };
struct Drive {
    double hz = 0;
    Termination termination = Termination::Driven;
    Complex voltage_v{}, shunt_s{}, force_n{}; // total force on top face
};
struct PiezoResponse {
    Complex voltage_v{}, extension_m{}, admittance_s{}; // intrinsic driven Y
};
struct PiezoModel {
    std::vector<double> short_hz, open_hz; // in band, including multiplicities
    double capacitance_f = 0, low_hz = 0, high_hz = 0, loss_factor = 0;
    // Condensed free mechanical coordinates, electrode charge C V + g^T u.
    std::vector<std::vector<double>> stiffness;
    std::vector<double> mass, coupling, top, extension;
};
std::optional<PiezoModel> assemble(const Brick&);
std::optional<PiezoResponse> respond(const PiezoModel&, const Drive&);

struct BendingMode {
    double hz = 0;
    unsigned m = 1, n = 1;
};
// Simply supported PCB, normalized point coupling. Returns only audible modes
// inside the tone window. Coordinates are fractions of board width and height.
std::vector<double> audible(const std::vector<BendingMode>&, double x, double y, double tone_hz,
                            double window_hz);

struct Box {
    Point lengths_m{};
    Counts cells{}; // zero z cells = 2D with specified extrusion depth
    double density_kg_m3 = 0, speed_m_s = 0;
    std::array<bool, 6> sealed{}; // -x,+x,-y,+y,-z,+z. Each face must be accounted for.
    // Passive specific admittance on each whole face. Zero is rigid.
    std::array<Complex, 6> wall_m_pa_s{};
};
struct Mode {
    Counts index{};
    double hz = 0;
};
// Rigid tensor-product consistent-mass pressure basis. Shape indices are unscaled,
// never an absolute sound level. Retains the uniform compressibility mode.
std::optional<std::vector<Mode>> modes(const Box&, double cutoff_hz);
// Continue a nonzero rigid mode into passive, frequency-independent wall
// admittances. Real frequency and positive decay in Hz (exp(+jwt)).
// Up to 128 basis modes. Unresolved multiple roots or a missing resonance return no pole.
std::optional<Complex> impedance_pole(const Box&, Counts seed, double cutoff_hz);
std::vector<Mode> fan_overlap(const std::vector<Mode>&, double rpm, unsigned blades, unsigned harmonics,
                              double window_hz);

struct Duct {
    double length_m = 0, area_m2 = 0;
    unsigned cells = 0;
    double resistance_pa_s_m3 = 0, end_correction_m = 0; // perforation in series
};
struct DuctResponse {
    Complex input_pa_s_m3{}, pressure_ratio{};
};
std::optional<DuctResponse> duct(const Duct&, double density, double speed, double hz, Complex load_pa_s_m3);

struct Piston {
    double mass_kg = 0, stiffness_n_m = 0, damping_n_s_m = 0;
    Complex force_n{};
    // A nonzero entry selects a simply supported sine shape along y or z.
    // Use generalized mass, stiffness, damping and drive for this mode.
    std::array<unsigned, 2> bending{};
};
struct AcousticResponse {
    Complex pressure_pa{}, velocity_m_s{}; // generalized force / area and modal velocity
    double structure_w = 0, air_w = 0, relative_power_error = 0;
};
// Driven impedance-wall modes and structure solve. The piston covers -x.
// Choose cutoff high enough to converge the expansion (up to 256 modes).
std::optional<AcousticResponse> coupled(const Box&, const Piston&, double hz, double cutoff_hz);
} // namespace kr::vibro
