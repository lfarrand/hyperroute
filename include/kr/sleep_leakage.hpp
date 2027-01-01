// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace kr::sleep_leakage {

struct Reference {
    std::string part, source;  // Match the fitted part and identify the data sheet curve.
};

enum class Drive { unknown, released, low, high };

// A missing sample must fail validation. A measured zero is valid.
struct BufferPoint {
    double input_v = -1, delta_icc_ua = -1;
};
struct Pin {
    Drive active = Drive::unknown, sleep = Drive::unknown;
    // Equivalent retained resistances. Zero means absent. Omission means unknown.
    std::optional<double> up_ohm, down_ohm;
    std::optional<bool> buffer_enabled;
    Reference buffer;
    double supply_v = 0;
    std::vector<BufferPoint> curve;
};

// At the declared load, including the region below the regulation threshold.
// The pass path excludes the ground pin. Total input = pass + ground.
struct LdoPoint {
    double input_v = -1, pass_ua = -1, ground_ua = -1;
};
struct Ldo {
    Reference curve;
    double minimum_regulated_input_v = 0;
    std::vector<LdoPoint> points;
};

struct ReverseCurve {
    double reverse_v = -1;
    std::vector<double> current_ua;  // One sample per junction temperature.
};
struct Schottky {
    Reference curve;
    std::string thermal_source;
    std::optional<double> reverse_v, ambient_c, theta_ja_c_per_w, maximum_junction_c;
    std::vector<double> junction_c;
    std::vector<ReverseCurve> curves;
};

// Include only the specified DC component, also for capacitor insulation.
struct DcLoad {
    std::string source;
    std::optional<double> steady_ua;
};
struct Capacitor {
    double capacitance_f = 0;
    DcLoad insulation;  // dV/dt is zero at steady state.
};
struct Branch {
    std::string name, part;
    std::variant<Pin, Ldo, Schottky, DcLoad, Capacitor> model;
};

// Supply one complete snapshot per fitted variant, sleep state and live rail.
// Omit unfitted components and switched-off rails. Do not repeat downstream
// loads on the LDO input rail.
struct Rail {
    std::string variant, state, rail;
    double voltage_v = 0;
    std::optional<double> budget_ua;
    std::vector<Branch> branches;
};

enum class Verdict { unassessed, pass, fail };
struct Contribution {
    std::string name, part, source, action;
    std::optional<double> total_ua;
    std::optional<double> pin_v, pull_ua, delta_icc_ua;
    std::optional<double> pass_ua, ground_ua;
    std::optional<bool> dropout;
    std::optional<double> reverse_v, ambient_c, theta_ja_c_per_w;
    // Only a fixed point has a junction temperature and a local loop gain.
    std::optional<double> junction_c, loop_gain;
    std::string thermal_source;
    Verdict stability = Verdict::unassessed;
    bool operator==(const Contribution&) const = default;
};
struct Finding {
    std::string code, subject, action;
    bool operator==(const Finding&) const = default;
};
struct Result {
    std::string variant, state, rail;
    std::optional<double> voltage_v, budget_ua;
    std::vector<Contribution> branches;
    std::optional<double> total_ua;
    std::string dominant, action;
    Verdict budget = Verdict::unassessed, stability = Verdict::unassessed;
    std::vector<Finding> findings;
    bool passed() const { return budget == Verdict::pass && stability == Verdict::pass; }
    bool operator==(const Result&) const = default;
};

// Results preserve input order. The first branch wins ties for largest current.
// A missing equilibrium gives a thermal failure and no steady current budget verdict.
std::vector<Result> audit_sleep_leakage(std::span<const Rail> rails, std::size_t workers = 1);

}  // namespace kr::sleep_leakage
