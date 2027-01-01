// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/surface_flux_leakage_2d.hpp"
#include <array>
#include <map>

namespace kr {

// Supply final artwork in um. Project the complete input net onto both faces.
// Each bar is one continuous rectangle. Order: top, bottom, left, right.
struct GuardBar {
    Box copper;
    Box mask_opening;
    std::string net;
};
struct GuardFace {
    std::array<GuardBar, 4> bars;
    std::optional<std::vector<Box>> legend_ink; // empty means inspected and clear
};
struct GuardStitch {
    Vec2 centre_um;
    std::string net;
    bool through = false;
};
struct GuardCoupon {
    std::vector<Box> summing_node;
    Box feedback_input, output_pad, region;
    std::array<GuardFace, 2> faces; // input face first
    std::vector<GuardStitch> stitches;
    unsigned copper_layers{};
    std::vector<Box> inner_voids; // one verified copper-free window per inner layer
    std::string summing_net, output_net;
};

enum class GuardSource { unknown, buffer, input_reference, tia_output };
struct GuardDrive {
    GuardSource source{};
    std::string net;
    std::string qualification;
    std::optional<double> offset_v; // relative to the summing node
    double resistance_ohm{}, load_pf{}, qualified_limit_pf{}; // load excludes coupling
};
struct TiaModel {
    double dc_gain{}, gain_bandwidth_hz{}, feedback_ohm{};
    // Include residual feedback capacitance even without a compensation part.
    std::optional<double> feedback_pf, diode_pf, amplifier_pf, stray_pf;
    double guard_pf_um{}; // coupling times gap from a local extraction
};

struct SeebeckMaterial {
    std::optional<double> uv_per_k; // signed, on the same scale for every metal
    std::string measurement;
};
struct ThermalJunction {
    std::string from, to; // trace both legs from the same end
    std::optional<double> local_c; // thermal profile sample at this junction
};
struct GuardTiaInput {
    GuardCoupon layout;
    GuardDrive drive;
    TiaModel tia;
    FilmCorner film{};
    double pitch_um{}, bulk_ohm{};
    std::optional<double> output_minus_input_v;
    double leakage_limit_fa{}, offset_limit_uv{};
    std::map<std::string, SeebeckMaterial> metals;
    std::array<std::vector<ThermalJunction>, 2> legs; // positive, negative
};

struct GuardLeakage {
    double bare_surface_fa{}, guarded_surface_fa{}, bulk_fa{};
    double bare_fa{}, guarded_fa{}; // absolute budgets, no cancellation
};
struct TiaStability {
    double gap_um{}, guard_pf{}, input_pf{}, drive_pf{}, limit_pf{};
    double analytic_deg{}, spice_deg{};
    std::string deck;
};
struct DifferentialEmf {
    std::array<double, 2> leg_uv{};
    double offset_uv{};
};
struct GuardTiaReport {
    std::optional<GuardLeakage> leakage;
    std::optional<TiaStability> stability;
    std::optional<DifferentialEmf> emf;
    std::vector<std::string> faults;
    bool approved() const { return leakage && stability && emf && faults.empty(); }
};

// Check a single exposed input face with a matching reverse guard.
// Missing evidence leaves the corresponding budget empty.
GuardTiaReport audit_guard_tia_seebeck(const GuardTiaInput &input);
} // namespace kr
