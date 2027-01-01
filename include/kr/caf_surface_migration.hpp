// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/moisture_hygro_fem.hpp"

namespace kr::migration {

// All lengths are in mm. The origin is the centre of crossing (0, 0).
struct Hole {
    double x = 0, y = 0, radius = 0;
};
struct Band {
    double pitch = 0, width = 0;
};
struct Crossing {
    int warp = 0, fill = 0;
};
struct Weave {
    double angle_deg = 0;
    Band warp, fill;
    std::vector<Crossing> bridges; // Only these crossings connect the two directions.
};
enum class Direction { warp, fill };
struct Leg {
    Direction direction;
    int bundle;
    double offset_mm, length_mm; // Transverse fibre coordinate and length
};
struct Trace {
    std::vector<Leg> legs; // From hole 0 to hole 1. Empty if there is no path.
    double length_mm = 0;
};
struct Comparison {
    Trace original, alternative;
    std::optional<double> gain_mm; // Alternative minus original if both paths exist
    double field_change_v_mm = 0;  // Change in absolute voltage per path length
};
// Give plated holes in the same ply. Invalid geometry throws invalid_argument.
Trace trace(const Weave&, Hole a, Hole b);
Comparison compare(const Weave&, Hole fixed, Hole original, Hole alternative, double dc_v);

struct Period {
    double seconds = 0, temperature_c = fem::Stage::unset_c;
    double rh = -1, dc_v = std::numeric_limits<double>::quiet_NaN(); // Fraction and V(0) minus V(1)
    bool operator==(const Period&) const = default;
};
enum class Feature { pad, bare_copper, via, masked };
enum class Barrier { none, slot, hydrophobic, mask_dam };
enum class Residue { clean, nonionic, ionic };
struct Span {
    size_t a = 0, b = 0; // Nodes 0 and 1 are the electrodes. Other nodes are film junctions.
    Barrier barrier = Barrier::none;
    Residue residue = Residue::clean;
    std::vector<bool> wet; // One observation of continuous liquid per period
};
struct Surface {
    Feature a = Feature::masked, b = Feature::masked;
    std::vector<Span> spans;
};

enum class Cause { caf, ecm };
struct Coupon {
    std::string lot;
    double hours = 0;
    std::optional<bool> right_censored;
    std::optional<Cause> failure; // Give a cause only for an observed first failure.
};
struct Calibration {
    std::string laminate, construction; // Identify the test layout and surface process.
    std::vector<Period> mission;
    std::vector<Coupon> coupons;
    std::optional<double> frailty_variance; // Shared gamma factor with mean one
    std::string dependence_source;
};
struct Study {
    std::string laminate, construction;
    Weave weave;
    Hole a, b;
    Surface surface;
    std::vector<Period> mission;
    double dwell_s = 0; // Minimum continuous exposure for each path
    double minimum_w = 0, minimum_tension_mpa = 0;
    fem::Moisture moisture;              // One Item 940 record per material. One step per period.
    std::vector<size_t> interface_nodes; // Samples along the selected fibre path
    fem::Report mechanics;               // One Item 942 state per period
    size_t sample = 0, normal_axis = 0;  // Interface sample and normal stress component
    Calibration calibration;
};
struct Observation {
    double seconds = 0;
    std::optional<size_t> anode; // The other electrode is the cathode.
    double wetness = 0, tension_mpa = 0;
    double field_v_mm = 0;             // Zero when CAF is ineligible
    std::vector<size_t> surface_nodes; // From anode to cathode if ECM is eligible
};
struct Weibull {
    double beta, eta_hours;
};
struct Interval {
    double lower, hours, upper; // Pointwise 95% confidence limits
};
struct Life {
    Weibull caf, ecm;
    Interval b1, b10; // First failure from either cause
};
struct Report {
    std::string caf_unassessed, ecm_unassessed, unassessed;
    Trace fibre;
    std::vector<Observation> history;
    std::optional<size_t> first_caf, first_ecm; // Indices into history
    std::optional<Life> life;
};
// A missing calibration gives no life estimate. A surface check can still run
// if the internal measurements are missing.
Report assess(const Study&, unsigned workers = 1);

} // namespace kr::migration
