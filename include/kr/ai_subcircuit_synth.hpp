// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_tool_orchestrator.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace kr::ai_subcircuit_synth {

enum class Topology { SynchronousBuck, Buck, Ldo, SallenKeyLowPass };
enum class Corner { Day1, YearN };
enum class Status { Refused, Verified };

// Use synthesize_pdf to bind these fields to the bytes in a local file.
// The lower-level synthesize call trusts the supplied source text.
struct Citation {
    std::string pdf_path;
    int page_number{};
    std::array<double, 4> bbox_pt{}; // PDF points, left, bottom, right, top
    std::string excerpt, sha256;
    bool operator==(const Citation&) const = default;
};

template<class T> struct Cited {
    std::optional<T> value;
    Citation source;
};
using Spec = Cited<double>;
struct Pin {
    std::string number, role; // VIN, GND, FB, SW, COMP, OUT, IN+, IN-
};

// A qualified family covers every selected value in [minimum, maximum] (SI).
// Loss fractions are worst-case bounds over the intended bias/temperature range.
struct Family {
    Cited<std::string> footprint;
    Spec voltage_v, minimum, maximum;
};
enum class Dielectric { ClassII, Aluminium, Stable };
struct Capacitor {
    Family family;
    Cited<Dielectric> kind;
    Spec esr_ohm, temperature_loss, ripple_rms_a;
    Spec bias_loss, loss_per_decade, test_v_rms; // Class II, 48 h reference
    Spec end_loss, esr_multiplier, life_years; // aluminium at rated life
    Spec rated_hours, rated_c, thermal_k_per_w, heating_interval_c;
};

struct Datasheet {
    Cited<Topology> topology;
    Cited<std::string> part, footprint;
    std::vector<Cited<Pin>> pinout;
    Spec vin_min, vin_max, vin_abs_max, vout_abs_max, iout_max, iout_abs_max;
    Spec v_fb, f_sw, dropout_v, gbw_hz, slew_v_per_s;
    Spec theta_ja, tj_max, buck_loss_w; // cited upper bound at operating point

    // Current-mode averaged model. The error amplifier drives a parallel
    // (Rc + Cc) || Chf network. The power stage has one closed current-loop pole.
    Spec error_gm_s, power_gm_s, current_pole_hz;
    Cited<bool> internal_compensation;
    Spec rc_ohm, cc_f, chf_f;  // required if internal
    Spec esr_min, esr_max;     // LDO
    Family resistor, inductor; // resistor family is qualified for E96, 1%
    Spec resistor_w, isat_a, irms_a;
    Cited<std::string> diode_part, diode_footprint;
    Spec diode_reverse_v, diode_forward_a, diode_drop_v;
    Capacitor ceramic, output; // decoupling/filter/compensation and regulator output
};

struct Target {
    Topology topology{};
    double vin{}, vout{}, iout{}, step_a{}, ambient_c{25};
    // For filters, ripple and droop are measured after the rising step.
    double ripple_mv{}, droop_mv{}, overshoot_mv{}, steady_error_mv{};
    double phase_margin_deg{55}, gain_margin_db{6};
    // For filters vin is the supply, step_v is the signal amplitude.
    double cutoff_hz{}, q{}, gain{}, step_v{};
    double cutoff_tolerance{0.05}, gain_tolerance{0.02}, q_tolerance{0.05}, max_peaking_db{1};
    unsigned years{10}, attempts{4};
};

struct Design {
    double r_top{}, r_bot{}, inductance_h{}, peak_a{}, rms_a{};
    double rc{}, cc{}, chf{}, cin{}, cout{}, r_filter{}, c1{}, c2{};
    double dissipation_w{}, junction_c{}, input_rms_a{}, output_rms_a{};
    unsigned parallel{};
};

struct Metrics {
    double phase_margin_deg{}, gain_margin_db{}, crossover_hz{};
    bool gain_margin_lower_bound{}; // no phase crossing within the AC sweep
    double ripple_mv{}, steady_error_mv{}, droop_mv{}, overshoot_mv{};
    double cutoff_hz{}, gain{}, q{}, peaking_db{}, peak_a{}, rms_a{}, minimum_a{};
    double slew_v_per_s{}, bank_rms_a{};
};

struct Simulation {
    std::optional<Metrics> measured;
    std::string failure;
};
struct Run {
    unsigned attempt{};
    Corner corner{};
    double effective_f{}, esr_ohm{}; // output bank, or filter C2
    std::string netlist;
    Simulation simulation;
    std::vector<std::string> violations;
};
struct Component {
    std::string refdes, value, package;
    double voltage_rating{}, derated_margin{}; // fractional headroom
    std::vector<Citation> pdf_citations;
    std::array<double, 2> corner_margin{}; // Day 1, Year N
    std::vector<Pin> connections; // role is the connected net
};
struct Placement {
    std::string refdes;
    double dx_mm{}, dy_mm{}, rot_deg{};
};
struct Result {
    Status status{Status::Refused};
    std::vector<std::string> reasons;
    Design design;
    std::vector<Run> history;
    std::string schematic, bom_html, placement_csv;
    std::vector<Component> bom;
    std::vector<Placement> cluster;
};

// A test executor can report failures but cannot release a sheet.
// The POSIX runner uses only generated decks. It does not start a shell.
using Executor = std::function<Simulation(const Run&)>;
struct Options {
#if defined(__APPLE__) && defined(__aarch64__)
    std::string binary{"/opt/homebrew/bin/ngspice"};
#else
    std::string binary{"/usr/bin/ngspice"};
#endif
    unsigned timeout_ms{10000};
    Executor execute;
};
Result synthesize(const Datasheet&, const Target&, const Options& = {});

// Use the local IC PDF and an optional passive qualification PDF.
// Set destination to a new directory to save the three verified files.
struct PdfJob {
    std::filesystem::path ic;
    Target target;
    std::filesystem::path passives{}, destination{};
    Options options{};
};
Result synthesize_pdf(const PdfJob&);
// Bind one approved circuit ID. A tool call can measure but cannot write files.
decltype(ai::EngineeringHost::ngspice) bind_pdf_probe(std::size_t circuit, PdfJob);

} // namespace kr::ai_subcircuit_synth
