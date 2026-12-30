// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <complex>
#include <optional>
#include <string>
#include <vector>

namespace kr {
enum class RfSelector { None, Switch, Diplexer, DnpLink };
struct RfFeed {
    unsigned degree;
    RfSelector selector;
    double reference_ohm;
    // Antenna and connected cable input at the tee reference plane.
    std::complex<double> antenna_ohm, connected_ohm;
    double connected_efficiency;
    double stub_mm, effective_er, stub_loss_db, low_ghz, high_ghz;
    // Normally closed connector must leave the radio connected to the probe.
    std::string radio_pin, probe_common_pin;
};
struct FeedResult {
    std::string status = "unassessed";
    std::vector<std::string> issues;
    std::complex<double> gamma{};
    double antenna_power = 0, external_power = 0, reflected_power = 0;
    double notch_ghz = 0;
    std::vector<std::pair<double, double>> unplugged_power;
};
FeedResult audit_feed(const RfFeed&);
struct JumperComparison {
    double ghz, length_cm, trace_db_cm; // stackup loss evaluated at ghz
    double connector_db_sqrt_ghz, cable_db_cm_sqrt_ghz, min_ghz, max_ghz;
    bool near_ddr, near_usb3, near_inductor;
};
struct JumperResult {
    std::string status = "unassessed";
    std::optional<double> crossover_cm;
    std::vector<std::string> issues;
};
JumperResult compare_jumper(const JumperComparison&);

struct ChokeStage {
    std::vector<std::pair<double, double>> bias_a_inductance_uh;
    double esr_ohm, winding_pf, saturation_a, min_mhz, max_mhz;
    std::optional<double> parallel_damping_ohm;
};
struct PocEnd {
    std::vector<ChokeStage> coax_to_supply;
    double blocking_nf, termination_ohm;
    bool block_shorted;
};
struct PocLink {
    PocEnd source, camera;
    double supply_v, required_v, current_a, cable_ohm, cable_delay_ns;
    // Each band includes its endpoints. Loss table must bracket all bands.
    std::vector<std::pair<double, double>> bands_mhz, cable_mhz_db;
    double target_ohm;
    // Signal acceptance limits are supplied by the link owner.
    double max_insertion_db, min_return_db;
};
struct PocPoint {
    double mhz, source_ohm, camera_ohm, insertion_db, return_db, reverse_return_db;
};
struct PocReport {
    std::string status = "unassessed";
    std::vector<std::string> issues;
    double dc_v = 0, margin_v = 0, margin_a = 0, coverage = 0;
    std::vector<PocPoint> sweep, holes;
};
// Each stage is a qualified parallel RLC equivalent over its stated band.
// Both supplies are AC ground and the cable is a matched line.
PocReport audit_poc(const PocLink&);
} // namespace kr
