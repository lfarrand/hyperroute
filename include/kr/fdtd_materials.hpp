// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/fdtd_accel.hpp"

#include <map>
#include <memory>

namespace kr {
struct MaterialSelection;

// Quadrature of the log-uniform relaxation spectrum between the two
// break frequencies. The complex value at reference_hz is anchored exactly.
FdtdMedium fit_djordjevic_sarkar(double er, double tan_delta, double reference_hz, double low_hz, double high_hz,
                                 unsigned poles = 8);

enum class FdtdRoughness { Smooth, HammerstadJensen, Groisse, HuraySnowball };
struct FdtdSnowball {
    double radius_m, surface_ratio;
};
struct FdtdFoil {
    double sigma_s_m = 5.8e7, thickness_m = 35e-6, mu_r = 1;
};
struct FdtdCopper {
    FdtdFoil foil{};
    std::vector<FdtdFoil> plating{}; // innermost first
    FdtdRoughness roughness = FdtdRoughness::Smooth;
    double rms_m = 0;
    std::vector<FdtdSnowball> snowballs{};
    // exp(+jwt). Roughness scales the resistance of the finite foil stack.
    // Its excess reactance follows from that loss over the full positive
    // frequency axis, with no added ideal inductance.
    std::complex<double> target(double hz) const;
};

// Foster sheet, Z = dc + s*inductance_h + sum(delta*s*tau/(1+s*tau)).
// dc and delta are ohms per square, inductance_h is henries per square.
// Positive time constants and nonnegative elements ensure passivity.
// An empty sheet with zero resistance and inductance is PEC.
struct FdtdSurface {
    double dc = 0;
    std::vector<FdtdDebye> branches{};
    double inductance_h = 0;
    std::complex<double> at(double hz) const;
};
FdtdSurface fit_fdtd_surface(const FdtdCopper&, double low_hz, double high_hz, unsigned poles = 16);

// Half-open cell ranges. Regions may touch but cannot overlap. If supplied,
// the electric medium replaces the cell's mesh permittivity. Use zero mesh
// loss tangent on cells modelled by an electric ADE in a port solve.
struct FdtdMaterialRegion {
    std::array<std::size_t, 3> first, end;
    FdtdMedium magnetic{};
    double magnetic_conductivity = 0; // ohm/m
    std::optional<FdtdMedium> electric{};
    std::shared_ptr<const MaterialSelection> dielectric{}; // Use the solve band for the fit.
};

struct FdtdMaterials {
    std::vector<FdtdMaterialRegion> regions;
    std::map<std::size_t, FdtdSurface> surfaces;  // FieldCell::conductor, exposed foil and link faces
    FdtdBackend backend = FdtdBackend::reference; // reference, planes (NEON where available), metal
    // For an undriven run. A port supplies its own band.
    std::optional<FdtdBand> dielectric_band{};
};

// Peak-phasor losses for FdtdHuygens::port_pattern. Add any external
// load losses separately. Empty unless a port budget is requested.
struct FdtdMaterialPower {
    double hz, conductor_w = 0, magnetic_w = 0, dielectric_w = 0;
};
struct FdtdMaterialBudget {
    std::vector<FdtdMaterialPower> spectrum, prefix; // Both use the full record normalisation.
    double conductor_j = 0, magnetic_j = 0, dielectric_j = 0;
    double conductor_w = 0; // mean over the last step, not a spectral power
    double internal_j = 0, magnetization_j = 0, polarization_j = 0;
    std::size_t vector_pairs = 0, metal_steps = 0;
    std::string device;
};
struct FdtdMaterialResult {
    FdtdResult run;
    FdtdMaterialBudget budget;
};
FdtdMaterialResult solve_fdtd_materials(const FieldMesh&, const FdtdRequest&, const FdtdMaterials&);
// Keep the drive gap free of explicit electric overrides. Stackup loss can cross it.
FdtdReflection solve_fdtd_material_port(const FieldMesh&, const FdtdRequest&, const FdtdPort&,
                                        const FdtdMaterials&, FdtdMaterialBudget* budget = nullptr);

namespace detail {
bool magnetic_mesh(const FieldMesh&);
bool uses_materials(const FieldMesh&, const FdtdMaterials&, const FdtdBand*);
std::unique_ptr<FieldKernel> material_kernel(const FieldMesh&, const FdtdRequest&, const FdtdMaterials&,
                                             const FdtdBand*, const FdtdOptions&, FdtdProfile&);
// Flat ABI also read by the software binary64 shader. q follows the field,
// p is its Lorentz velocity divided by resonance frequency.
struct MaterialPole {
    double strength, a, b, x, loss, q = 0, p = 0, rate = 0;
};
struct MaterialSite {
    std::uint64_t index, begin, end;
    Difference u, v;
    double drive, inverse, damping, psi_u = 0, psi_v = 0, mid = 0;
};
#ifdef KR_FDTD_METAL
struct MaterialDevice {
    virtual ~MaterialDevice() = default;
    virtual void step(std::span<double>, std::span<MaterialSite>, std::span<MaterialPole>) = 0;
};
std::unique_ptr<MaterialDevice> open_material_device(std::size_t nodes, std::size_t electric, std::size_t sites,
                                                     std::size_t poles, std::string& name);
#endif
} // namespace detail
} // namespace kr
