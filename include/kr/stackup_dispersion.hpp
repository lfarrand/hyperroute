// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/length_match.hpp"
#include "kr/pex_extract.hpp"

namespace kr {
struct MaterialSelection;

// Item 650. Dimensions in um. All results are quasi-static engineering estimates.
// Invalid inputs and unsupported cross sections throw std::invalid_argument.
struct Laminate {
    int glass_style = 0;             // 0 = unspecified or unreinforced
    double resin_percent = 0;        // 0 = unspecified
    double dk = 0, df = 0;           // at reference_hz
    double reference_hz = 0;         // 0 = unverified scalar data, cannot solve
    double min_hz = 1e6, max_hz = 1e11;
    double pole_low_hz = 1e3, pole_high_hz = 1e13;
    std::shared_ptr<const MaterialSelection> record{}; // Sample Dk and Df at the trace frequency.
};

struct DielectricSample {
    std::complex<double> epsilon;     // exp(+jwt), Dk - j Dk Df
    double dk() const { return epsilon.real(); }
    double df() const { return -epsilon.imag() / dk(); }
};

struct MaterialLibrary {
    std::map<std::string, Laminate, std::less<>> materials;
    void validate() const;
    DielectricSample sample(std::string_view id, double frequency_hz) const;
};

enum class FoilFinish { Smooth, HammerstadBekkadal, CannonballHuray };
struct FoilRoughness {
    FoilFinish model = FoilFinish::Smooth;
    double rms_um = 0;
    double radius_um = 0;
    double area_ratio = 0;           // total sphere area / projected tile area

    static FoilRoughness cannonball(double radius_um);  // 9 + 4 spheres per 6r square
    double loss_factor(double frequency_hz) const;
};

enum class PlyKind { Core, Prepreg, SolderMask, Coverlay };
struct StackupPly {
    std::string material;
    PlyKind kind = PlyKind::Core;
    double pressed_um = 0;
    double tolerance_um = 0;         // per pressed ply
    int count = 1;
};

struct StackupFoil {
    std::string layer;
    double thickness_um = 0;        // finished including plating
    double weight_oz_ft2 = 0;       // optional starting foil weight
    bool reference_plane = false;   // must be explicitly designated
    FoilRoughness top, bottom;
    std::vector<StackupPly> below;  // through to next foil, empty on last foil
};

struct StackupRegion {
    std::vector<StackupFoil> foils;  // front to back
    std::optional<StackupPly> front, back;
    double board_um = 0;            // optional declared copper-to-copper total, excludes coatings
    double thickness_um() const;
};

struct StackupModel {
    MaterialLibrary library;
    std::map<std::string, StackupRegion, std::less<>> regions;
    void validate() const;
    // Assign the result to a board copy's stackup for PEX or length matching.
    KiCadStackup sample_stackup(const KiCadPcb& board, std::string_view region, double frequency_hz) const;
    std::string to_json() const;
    static StackupModel from_json(std::string_view json);
    // Native stack for one region plus manifest in title block comments 8 and 9.
    // Plain board imports require confirmation of material references and return planes.
    std::string to_kicad_pcb(std::string_view region) const;
    static StackupModel from_kicad_pcb(std::string_view text);
};

enum class LineGeometry { Microstrip, Stripline, AsymmetricStripline, CPW, CPWG, Broadside };
struct StackupTrace {
    std::string region, layer;       // upper signal foil for aligned broadside pairs
    LineGeometry geometry = LineGeometry::Microstrip;
    double frequency_hz = 1e9;
    double width_um = 0;            // base width
    double etch_um = 0;             // per edge, top width = base - 2 * etch
    bool differential = false;
    double spacing_um = 0;          // pair edge gap, or optional broadside dielectric override
    double ground_gap_um = 0;       // mandatory side grounds for CPW and CPWG
};

struct StackupEstimate {
    std::string equation;
    double impedance_ohm = 0;        // differential when requested
    double conductor_db_per_m = 0, dielectric_db_per_m = 0;
    LayerDelayModel delay;
    // Bare equivalent rectangle, only for geometries representable by the PEX solver.
    std::optional<PexLineCrossSection> pex;
};

struct StackupTolerance {
    double width_um = 0, copper_um = 0, dk = 0; // absolute plus/minus
};

struct StackupBand {
    StackupEstimate nominal;
    double min_ohm = 0, max_ohm = 0;
    double min_db_per_m = 0, max_db_per_m = 0;
};

// One class on one physical layer. The single-ended target fixes width,
// then spacing is solved at that rounded width. Dimensions are in um.
struct RoutingProfile {
    std::string name, net_class, region, layer;
    LineGeometry geometry = LineGeometry::Microstrip;
    double frequency_hz = 0, etch_um = 0;
    double z0_ohm = 0, zdiff_ohm = 0, tolerance_ohm = 0;
    double grid_um = 0, min_width_um = 0, max_width_um = 0, min_gap_um = 0, max_gap_um = 0;
    double weave_bound_ps_per_mm = 0;  // Optional +/- bound, never added to nominal.
    StackupModel stack;

    std::string to_json() const;
    static RoutingProfile from_json(std::string_view json);
};

struct ProfileGeometry {
    double width_um, gap_um;
    StackupEstimate single, pair;
    double weave_bound_ps_per_mm;
};

// Throws on infeasible rounded targets or a missing reference.
ProfileGeometry solve_routing_profile(const RoutingProfile& profile);

enum class SynthesisAxis { Width, Spacing, GroundGap };

class ImpedanceSynthesizer {
public:
    explicit ImpedanceSynthesizer(const StackupModel& model);
    StackupEstimate solve(const StackupTrace& trace) const;
    // User supplies a legal bracket in um. Only the selected dimension changes.
    StackupTrace synthesize(StackupTrace trace, SynthesisAxis axis, double target_ohm,
                            double lower_um, double upper_um) const;
    // All sign combinations including correlated per-ply pressed thickness excursions.
    StackupBand sensitivity(const StackupTrace& trace, StackupTolerance tolerance) const;

private:
    StackupModel model_;            // validated snapshot
    StackupEstimate evaluate(const StackupTrace&, double copper_delta, double dk_delta,
                             int ply_corner) const;
};

}  // namespace kr
