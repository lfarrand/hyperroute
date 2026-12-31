// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/em3d_layered_mesher.hpp"
#include "kr/em3d_verify.hpp"

namespace kr::waveport {
using Complex = std::complex<double>;
using Matrix = decltype(Em3dSample::s);
using References = std::vector<Complex>;
using layered::Nm;
struct Aperture {
    layered::Box3 cutout;
    layered::XYZ center;
    int axis; // outward normal axis. Width, height follow cyclically
    // Zero spans select the largest centred opening clipped to the cutout.
    Nm width, height, trace_width, substrate_height;
    int attribute, signal, ground;
};
struct Face {
    layered::Patch patch; // include in Assembly::patches before volume meshing
    std::vector<layered::XYZ> nodes;
    std::vector<std::array<int, 3>> triangles;
    std::string boundary_mode, wave_ports; // Palace JSON fragments, offset in mm
};
Face clip(Aperture, int modes = 1, Nm offset_nm = 0, int divisions = 16);
enum class Section { microstrip, stripline, rectangular_te };
struct Mode {
    Face face;
    // Potential of a unit-voltage quasi-TEM drive at the mesh nodes.
    std::vector<double> potential;
    double cutoff_hz, effective_eps;
    Complex impedance_ohm, gamma_per_m;
    std::vector<double> hz_field; // TE longitudinal field at the face nodes, unit peak
};
// Lossless zero-thickness quasi-TEM with permittivity sampled at hz.
// Stripline height is the distance to either wall. TE indices (m,n).
Mode solve(Aperture, Section, double hz, double eps_r, int m = 1, int n = 0);

struct Fixture {
    Complex gamma_per_m{};
    double length_m = 0;
    Complex series_ohm{}, shunt_siemens{};
};
// Remove matched feed lines, then series impedances, then shunt admittances
// at all ports. Matrices follow Em3dSample [receive][drive] order.
Matrix deembed(Matrix s, double reference_ohm, const std::vector<Fixture> &);
Matrix renormalize(const Matrix &, const References &from, const References &to);
bool passive(const Matrix &);
enum class Basis { modal, terminal };
// U maps orthonormal modal power waves into terminal power waves.
Matrix convert(const Matrix &, const Matrix &u, Basis destination);
// General voltage basis Vt=T Vm. The current map is its inverse adjoint.
// References are given in modal, terminal order in either direction.
Matrix convert(const Matrix &, const Matrix &voltage_map, Basis destination, const References &modal,
               const References &terminal);
struct Export {
    std::string extension, touchstone, json;
};
// Samples must already use the common real reference indicated.
Export write(const std::vector<Em3dSample> &, double reference_ohm, Basis);
} // namespace kr::waveport
