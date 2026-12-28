// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mlcc_ripple_loss.hpp"
#include "kr/thermal_dc.hpp"

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr {
namespace {
using Z = std::complex<double>;

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }
bool positive(double x) { return std::isfinite(x) && x > 0; }

void validate(const MlccRipplePart& part) {
    const auto& b = part.branch;
    const auto& ref = b.reference;
    require(part.table && !part.table->samples().empty(), ref + " has no terminal data.");
    require(part.limits.has_value(), ref + " has no ripple limits.");
    const auto& limits = *part.limits;
    const auto& test = part.table->measurement().condition;
    require(limits.part == test.part, ref + " has limits for a different part.");
    require(part.bias_v == test.bias_v, ref + " needs the DC bias of the measurement.");
    require(part.age_h && nonnegative(limits.min_age_h) && std::isfinite(limits.max_age_h)
            && *part.age_h >= limits.min_age_h && *part.age_h <= limits.max_age_h,
            ref + " has no valid age data.");
    require(part.theta_k_per_w && positive(*part.theta_k_per_w) && !part.cooling.empty()
            && part.cooling == limits.cooling, ref + " needs a thermal path for this cooling condition.");
    require(nonnegative(b.mount_r_ohm) && nonnegative(b.path_r_ohm)
            && nonnegative(b.mount_l_h) && nonnegative(b.path_l_h), ref + " has an invalid board path.");
    require(std::isfinite(limits.max_body_c) && limits.max_body_c >= -273.15
            && limits.min_data_c >= -273.15 && std::isfinite(limits.max_data_c)
            && limits.min_data_c <= test.temperature_c && test.temperature_c <= limits.max_data_c,
            ref + " has invalid temperature limits.");
    require(positive(limits.max_total_rms_v) && test.ac_rms_v <= limits.max_total_rms_v,
            ref + " needs a valid total AC voltage limit.");
}

struct Branch {
    const MlccRipplePart& part;
    Z terminal, admittance;
    double board_r;
};

void harmonic(MlccRippleReport& report, const MlccRippleRequest& q, double hz, Z load) {
    const std::string frequency = " at " + std::to_string(hz) + " Hz.";
    require(positive(hz) && std::isfinite(std::abs(load)), "Invalid frequency or load" + frequency);
    std::vector<Branch> branches;
    Z total_y{};
    for (const auto& part : q.parts) {
        if (!part.fitted) continue;
        const auto& b = part.branch;
        const auto& table = *part.table;
        require(hz >= table.samples().front().hz && hz <= table.samples().back().hz,
                b.reference + " has no measured impedance" + frequency);
        const Z terminal = table.at(hz, table.measurement().condition);
        const double r = b.path_r_ohm + b.mount_r_ohm;
        const Z z = terminal + Z(r, 2 * std::numbers::pi * hz * (b.path_l_h + b.mount_l_h));
        require(positive(std::abs(z)), b.reference + " has invalid branch impedance" + frequency);
        branches.push_back({part, terminal, 1.0 / z, r});
        total_y += branches.back().admittance;
    }
    require(positive(std::abs(total_y)), "Invalid parallel admittance" + frequency);

    // Use the item 555 pin circuit with a terminal table for each branch.
    const Z bus_v = load / total_y;
    const Z input_v = bus_v + load * q.common_r_ohm;
    const double input = (input_v * std::conj(load)).real();
    double board = std::norm(load) * q.common_r_ohm;
    double parts = 0;
    for (const auto& branch : branches) {
        const auto& ref = branch.part.branch.reference;
        const auto& limits = branch.part.limits->max_rms_v_by_hz;
        const auto limit = limits.find(hz);
        const Z current = bus_v * branch.admittance;
        const double volts = std::abs(current * branch.terminal);
        require(limit != limits.end() && positive(limit->second)
                && branch.part.table->measurement().condition.ac_rms_v <= limit->second
                && volts <= limit->second, ref + " has no applicable small signal data" + frequency);
        const double loss = std::norm(current) * branch.terminal.real();
        board += std::norm(current) * branch.board_r;
        parts += loss;
        auto& result = report.parts.at(ref);
        if (result.harmonics.empty() || loss > result.harmonics.at(result.limiting_hz).loss_w)
            result.limiting_hz = hz;
        result.harmonics.emplace(hz, MlccHarmonicLoss{current, volts, loss});
        result.loss_w += loss;
    }
    require(nonnegative(input) && nonnegative(board + parts)
            && std::abs(input - (board + parts)) <= 0.01 * input,
            "The input power does not agree with the losses" + frequency);
    report.input_w += input;
    report.board_w += board;
}

void temperatures(MlccRippleReport& report, const MlccRippleRequest& q) {
    for (const auto& part : q.parts) {
        if (!part.fitted) continue;
        const auto& ref = part.branch.reference;
        const auto& limits = *part.limits;
        auto& result = report.parts.at(ref);
        double total_v = 0;
        for (const auto& [hz, h] : result.harmonics)
            total_v = std::hypot(total_v, h.terminal_rms_v);
        require(total_v <= limits.max_total_rms_v, ref + " exceeds the total AC voltage range.");
        result.cooling = part.cooling;
        result.theta_k_per_w = *part.theta_k_per_w;
        result.rise_k = result.loss_w * result.theta_k_per_w;
        result.body_c = *q.ambient_c + result.rise_k;
        require(result.body_c >= limits.min_data_c && result.body_c <= limits.max_data_c,
                ref + " has no data at the calculated body temperature.");
        result.margin_k = limits.max_body_c - result.body_c;
        if (report.limiting_part.empty() || result.margin_k < report.parts.at(report.limiting_part).margin_k) {
            report.limiting_part = ref;
            report.limiting_hz = result.limiting_hz;
        }
    }
    if (report.parts.at(report.limiting_part).margin_k < 0) {
        report.verdict = MlccRippleVerdict::Fail;
        report.reason = report.limiting_part + " exceeds the body temperature limit.";
    } else {
        report.verdict = MlccRippleVerdict::Pass;
    }
}
}  // namespace

MlccRippleReport calculate_mlcc_ripple(const MlccRippleRequest& q) {
    MlccRippleReport report;
    report.ambient_c = q.ambient_c;
    try {
        require(q.ambient_c && std::isfinite(*q.ambient_c) && *q.ambient_c >= -273.15,
                "Specify the ambient temperature.");
        require(nonnegative(q.common_r_ohm), "Invalid common board resistance.");
        require(positive(q.fundamental_hz) && !q.sources_a.empty(), "Specify the periodic load spectrum.");
        require(q.sources_a.size() == q.last_harmonic, "The harmonic count does not match the spectrum.");
        for (const auto& part : q.parts) {
            if (!part.fitted) continue;
            const auto& ref = part.branch.reference;
            require(!ref.empty() && report.parts.try_emplace(ref).second, "Missing or duplicate reference " + ref);
            validate(part);
        }
        require(!report.parts.empty(), "No capacitor is fitted.");
        std::size_t order = 0;
        for (const auto& sources : q.sources_a) {
            ++order;
            require(!sources.empty(), "Missing harmonic " + std::to_string(order) + ".");
            Z load{};
            for (Z source : sources) load += source;
            harmonic(report, q, q.fundamental_hz * static_cast<double>(order), load);
        }
        require(nonnegative(report.input_w) && nonnegative(report.board_w), "Invalid total power.");
        temperatures(report, q);
    } catch (const std::invalid_argument& error) {
        MlccRippleReport unknown;
        unknown.ambient_c = q.ambient_c;
        unknown.reason = error.what();
        return unknown;
    }
    return report;
}

void apply_mlcc_heat(ThermalDcBoard& board, const MlccRippleReport& report) {
    require(report.verdict != MlccRippleVerdict::Unknown, "The ripple loss is unknown.");
    std::map<std::string, PartHeatSource*> targets;
    for (auto& source : board.heat_sources) {
        if (!report.parts.contains(source.ref)) continue;
        require(source.power_w == 0 && targets.emplace(source.ref, &source).second,
                source.ref + " has a duplicate or active heat source.");
    }
    require(targets.size() == report.parts.size(), "A capacitor has no heat source on the board.");
    for (const auto& [ref, result] : report.parts) targets.at(ref)->power_w = result.loss_w;
}

}  // namespace kr
