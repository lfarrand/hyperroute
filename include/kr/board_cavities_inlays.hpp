// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/thermal_dc.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// Read-only manufacturing audit on the native thermal board. XY uses the
// board's micrometres. Z starts at the top copper surface and increases down.
// Layer numbers are zero based. Supply the actual stack and filled copper.
class BoardCavityInlayEngine {
public:
    enum class Entry { Top, Bottom };
    struct Step {
        Box opening_um;  // Rounded rectangle, nested inside the previous step.
        double depth_mm = 0;  // Absolute from the entry face to exposed copper.
        int floor_layer = 0;
        double corner_radius_mm = 0;
        double body_height_mm = 0;  // Includes solder and standoff.
    };
    struct Cavity {
        std::string id;
        Entry entry = Entry::Top;
        double min_router_bit_radius_mm = 0;
        double pullback_mm = 0;
        double min_floor_dielectric_mm = 0;
        double min_z_clearance_mm = 0;
        std::vector<Step> steps;
    };

    // Operation must finish before the cycle that seals this inner layer.
    struct Embed {
        std::string id;
        int layer = 0;
        int operation_cycle = 0;
        int seal_cycle = 0;
    };
    struct Resistor {
        Embed site;
        double ohm_per_square = 0, length_mm = 0, width_mm = 0;
        double trim_fraction = 0;  // Maximum fractional increase in resistance.
        double target_ohm = 0, power_w = 0, max_w_per_mm2 = 0;
    };
    struct Insulation {
        double thickness_mm = 0, strength_v_per_mm = 0, working_v = 0, test_v = 0;
    };
    struct Capacitor {
        Embed site;
        double area_mm2 = 0, er = 0;
        Insulation film;
    };
    struct Component {
        Embed site;
        double pocket_area_mm2 = 0, pocket_height_mm = 0;
        double body_area_mm2 = 0, body_height_mm = 0;
        double available_resin_mm3 = 0;
        double land_diameter_mm = 0, microvia_diameter_mm = 0, registration_mm = 0;
        double top_cover_mm = 0, bottom_cover_mm = 0, min_cover_mm = 0;
    };

    // Two perpendicular line families rotated from the trace direction.
    // Phase is the start of the trace in the periodic grid coordinates.
    // A grid crossing is at (0,0). Pitch is measured normal to each family.
    struct Hatch {
        std::string id;
        int reference_layer = 0;
        double line_width_mm = 0, pitch_mm = 0, angle_deg = 0;
        double phase_u_mm = 0, phase_v_mm = 0;
        double trace_width_mm = 0, height_mm = 0, er = 0;
        double trace_thickness_mm = 0.018;
    };

    // One heat source centred on the inlay, one confirmed series path to
    // ambient. Interface includes any overburden on a buried coin. Zero is
    // allowed for an explicitly ideal junction or interface.
    struct Boundary {
        double power_w = 0, ambient_c = 0, junction_k_w = 0, interface_k_w = 0, sink_k_w = 0;
        double source_area_mm2 = 0;
    };
    struct ViaArray {
        int count = 0;
        double drill_um = 300, plating_um = 25;
    };
    enum class CoinKind { Pressed, Flanged, Buried };
    struct Coin {
        std::string id;
        CoinKind kind = CoinKind::Pressed;
        Box stem_um;
        bool round = false;  // For a disk, stem_um is the bounding square.
        double top_mm = 0, bottom_mm = 0;
        double clearance_mm = 0;
        Box flange_um{};  // Rectangular T head at the top of the span.
        double flange_thickness_mm = 0;
        ViaArray vias;
        std::optional<Boundary> boundary;
    };
    enum class Metal { Al5052, Al6061, C11000 };
    struct Ims {
        std::string id;
        Box footprint_um;
        Metal metal = Metal::Al5052;
        double core_mm = 0, dielectric_k_w_mk = 0;
        Insulation dielectric;
        std::optional<Boundary> boundary;
    };

    struct Design {
        std::vector<Cavity> cavities;
        std::vector<Resistor> resistors;
        std::vector<Capacitor> capacitors;
        std::vector<Component> components;
        std::vector<Hatch> hatches;
        std::vector<Coin> coins;
        std::vector<Ims> substrates;
    };
    struct Finding {
        std::string rule;
        int layer = -1;
        std::string copper_id;
        double actual = 0, limit = 0;
    };
    struct Result {
        std::string id, kind, callout;
        std::map<std::string, double> values;
        std::vector<Finding> violations;
    };
    struct Report {
        std::vector<Result> results;  // One per step or feature, in design order.
        // Assign to ThermalDcOptions::thermal_contacts for board-level analysis.
        // Each valid inlay provides one equivalent path from its top footprint.
        ThermalContactsConfig contacts;
        bool ok() const;
        std::string json() const;
        std::string fabrication_notes() const;
    };

    // Finite two-port EM coupon in the grid frame. The trace spans two
    // projected pitches with its input at the given phase. Lossless substrate.
    static std::string hatch_cutout(const ThermalDcStackup& stackup, const Hatch& hatch);

    // Throws invalid_argument for malformed dimensions, stack or references.
    // Manufacturability violations and absent boundaries are reported by feature.
    static Report audit(const ThermalDcBoard& board, const Design& design);
};

}  // namespace kr
