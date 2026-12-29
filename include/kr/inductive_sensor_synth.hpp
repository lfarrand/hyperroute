// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace kr::inductive_sensor {

struct Rules {
    double width_mm = 0.15, clearance_mm = 0.2, drill_mm = 0.3, annular_mm = 0.15, margin_mm = 1;
};

struct Design {
    int pole_pairs = 2, turns = 3;
    // In linear mode the active length is 2*pi times the mean RX radius.
    bool linear = false, inner_rx = false, ferrite_backing = false;
    std::string tx_layer = "F.Cu", target_material = "copper";
    double bore_mm = 8, tx_inner_mm = 24, tx_outer_mm = 28, board_radius_mm = 31;
    double trace_mm = 0.2, clearance_mm = 0.25, drill_mm = 0.3, via_mm = 0.7;
    Rules minimum;
};

struct Copper {
    enum class Kind { Trace, Via, Terminal };
    Kind kind;
    std::string net, layer; // "*" for plated through holes
    Vec2 a, b;              // KiCad coordinates in mm, a == b for holes
    double diameter_mm;
};

struct Assembly {
    Design design;
    std::vector<Copper> stator;
    std::vector<std::vector<Vec2>> petals;
    std::string stator_pcb, target_pcb, design_rules;
};

// Throws invalid_argument on rule, layer, margin or same-layer spacing errors.
Assembly synthesize(const Design& design = {});

struct Pose {
    std::optional<double> angle_deg, linear_offset_mm, air_gap_mm;
};

struct Sweep {
    Design design;
    std::optional<double> frequency_hz, conductivity_s_m, tx_current_apk;
    bool reduce_rotation = false;
    int harmonic_orders = 8;
    std::vector<Pose> poses;
};

// One signed, in-phase mutual inductance pair in henries per manifest pose.
struct Mutual {
    double sin_h = 0, cos_h = 0;
};

// The caller attests the solver and run ID identify the full 3D solve of
// this exact manifest. A reduced sector can never verify the whole rotor.
struct SolverRun {
    std::string solver, run_id, manifest_sha256;
    bool full_wave_3d = false;
    std::vector<Mutual> values;
};

struct Response {
    Pose pose;
    Mutual mutual;
    double sin_mvpk, cos_mvpk;
};

struct Spectrum {
    double air_gap_mm, quadrature_error_deg, sin_thd, cos_thd;
    std::vector<Mutual> amplitude; // index 0 is the fundamental, THD is a ratio
};

struct Coupling {
    std::string verdict = "unassessed", reason, manifest, solver, run_id;
    std::vector<Response> responses;
    std::vector<Spectrum> spectra;
    std::string method;
    // Strict decay of vector EMF at matching poses and both fundamentals.
    // Null for a single gap or when the comparison could not be made.
    std::optional<bool> gap_decay;
};

// Invalid manifests throw invalid_argument. Analysis returns unassessed instead.
// Each gap uses the same uniform grid over a whole turn. A single
// electrical period also works for a slider or declared symmetry reduction.
// Without a supplied run a thin-loop Neumann estimate is used.
std::string manifest(const Sweep& sweep);
Coupling analyze(const Sweep& sweep, const std::optional<SolverRun>& run = {});

struct Harmonic {
    double sin_deg = 0, cos_deg = 0;
};

struct Trim {
    double sin_offset_v = 0, cos_offset_v = 0, sin_gain = 1, cos_gain = 1, bias_deg = 0;
    std::array<Harmonic, 8> error{}; // subtract at the measured electrical phase
};

struct Sample {
    std::string id; // stable acquisition ID, unique across both sets
    std::optional<double> reference_deg, air_gap_mm, delay_us;
    std::optional<double> angle_deg, sin_v, cos_v; // electrical angle XOR differential voltages
};

struct Budget {
    std::string calibration_id, evaluation_id;
    std::vector<Sample> calibration, evaluation;
    // Supplied fit from calibration only. Never optimized on evaluation data.
    std::optional<Trim> trim;
    int electrical_cycles_per_turn = 0;
    unsigned counts_per_turn = 0; // mechanical converter, e.g. 1U << bits
    std::optional<double> receiver_spacing_mm, electrical_limit_deg;

    // Optional worst-case differential pickup = C * |dV/dt| * R * exp(-delay/tau).
    struct Pickup {
        double capacitance_pf, slew_v_per_us, impedance_ohm, settling_us, signal_vpk;
    };

    std::optional<Pickup> pickup;
};

struct Residual {
    std::string id;
    double reference_deg, raw_deg, corrected_deg, mechanical_deg, counts;
};

struct Delay {
    double delay_us = 0, raw_peak_deg = 0, raw_rms_deg = 0, peak_deg = 0, rms_deg = 0;
    double mechanical_peak_deg = 0, mechanical_rms_deg = 0, peak_counts = 0;
    double pickup_deg = 0, margin_deg = 0;
    bool pass = false;
    std::vector<Residual> samples;
    std::vector<Harmonic> fit; // empty when the order-eight fit is underdetermined
};

struct Assessment {
    std::string verdict = "unassessed", reason;
    Budget input;
    std::vector<Delay> delays;
};

// A local budget pass is independent of full-wave signoff.
Assessment evaluate(const Budget& budget);
std::string to_json(const Coupling& result);
std::string to_json(const Assessment& result);
std::string to_html(const Coupling& result);
std::string to_html(const Assessment& result);

} // namespace kr::inductive_sensor
