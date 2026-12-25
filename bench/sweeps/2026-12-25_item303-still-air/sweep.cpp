// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Replay the item 303 sensitivity tests. Each change starts from the original fixture.
#include "kr/thermal_validation.hpp"

#include <cmath>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Case = kr::ThermalValidationCaseSpec;

struct Trial {
    const char* name;
    void (*change)(Case&);
};

const Trial trials[] = {
    {"reference", [](Case&) {}},
    {"length_90", [](Case& c) {
        for (auto& t : c.board.tracks) {
            t.end_um.x += 0.10 * (t.start_um.x - t.end_um.x);
            t.end_um.y += 0.10 * (t.start_um.y - t.end_um.y);
        }
    }},
    {"width_low", [](Case& c) {
        for (auto& t : c.board.tracks) t.width_um *= 0.2286 / 0.25;
    }},
    {"width_nominal", [](Case& c) {
        for (auto& t : c.board.tracks) t.width_um *= 0.254 / 0.25;
    }},
    {"width_high", [](Case& c) {
        for (auto& t : c.board.tracks) t.width_um *= 0.2794 / 0.25;
    }},
    {"foil_80", [](Case& c) {
        c.board.stackup.layer_thickness_um.front() *= 0.8;
    }},
    {"foil_120", [](Case& c) {
        c.board.stackup.layer_thickness_um.front() *= 1.2;
    }},
    {"dielectric", [](Case& c) {
        for (auto& ply : c.board.stackup.dielectric_um) ply *= 1.57 / 1.60;
    }},
    {"shorter_board", [](Case& c) {
        auto& box = c.board.domain_um;
        const double inset = (box.y1 - box.y0) * 9.0 / 178.0;
        box.y0 += inset;
        box.y1 -= inset;
    }},
    {"orientation", [](Case& c) {
        using kr::BoardOrientation;
        auto& orientation = c.options.surface_loss.value().orientation;
        orientation = orientation == BoardOrientation::Vertical
                    ? BoardOrientation::TopUp : BoardOrientation::Vertical;
    }},
    {"no_case_path", [](Case& c) {
        for (auto& source : c.board.heat_sources) source.package.theta_jc_c_per_w.reset();
    }},
    {"half_cell", [](Case& c) { c.options.cell_size_um *= 0.5; }},
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Supply the fixture directory.\n";
        return 1;
    }
    std::vector<Case> cases;
    std::string error;
    if (!kr::load_thermal_validation_suite(argv[1], cases, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << "trial,board,probe,measured_rise_k,predicted_rise_k,error_k,error_percent,energy_balance_rel_err\n"
              << std::setprecision(10);
    int misses = 0;
    int measured = 0;
    int controls = 0;
    for (const auto& trial : trials) {
        const bool reference = &trial == &trials[0];
        for (const auto& original : cases) {
            if (original.calibration_only) continue;
            if (!reference && original.plausibility_only) continue;
            Case c = original;
            trial.change(c);
            const auto r = kr::run_thermal_validation_case(c);
            if (!r.converged || !(r.energy_balance_rel_err < 1e-9) || r.probes.empty()) {
                std::cerr << trial.name << ' ' << c.id << ' ' << r.termination_reason
                          << " heat imbalance " << r.energy_balance_rel_err << '\n';
                return 1;
            }
            for (const auto& p : r.probes) {
                if (!(p.measured_rise_k > 0) || !std::isfinite(p.signed_error_c)) {
                    std::cerr << "Invalid rise or error at " << c.id << ' ' << p.ref << '\n';
                    return 1;
                }
                std::cout << trial.name << ',' << c.id << ',' << p.ref << ',' << p.measured_rise_k
                          << ',' << p.predicted_rise_k << ',' << p.signed_error_c << ','
                          << 100 * p.signed_error_c / p.measured_rise_k << ',' << r.energy_balance_rel_err << '\n';
                if (c.plausibility_only) {
                    ++controls;
                } else if (reference) {
                    ++measured;
                    if (std::abs(p.signed_error_c) > 0.10 * p.measured_rise_k) ++misses;
                }
            }
        }
        std::cout.flush();
    }
    if (!std::cout || measured != 18 || controls != 6) {
        std::cerr << "Check the output and the fixture counts.\n";
        return 1;
    }
    std::cerr << misses << " of " << measured << " measured probes exceed 10% of the rise.\n";
    return misses == 0 ? 0 : 2;
}
