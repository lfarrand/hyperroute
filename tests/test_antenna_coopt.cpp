// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_coopt.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;

constexpr double tau = 2 * std::numbers::pi;
constexpr CooptPart coil{CooptKind::inductor, CooptSeries::e24, 1e-9, 35, 14e9, 0.05};
constexpr CooptPart cap{CooptKind::capacitor, CooptSeries::e96, 0.316e-12, 70, 18e9, 0.01};

CooptBand band(std::string name, double low, double high) {
    return {name, low, high, -10, 0.5, 0, {}, {}};
}

CooptRequest wireless() {
    CooptRequest r;
    r.bands = {band("2.4", 2.4e9, 2.5e9), band("5", 5.15e9, 5.85e9)};
    r.populations = {{}, {coil, {}}, {{}, cap}};
    r.solve_budget = 1000;
    return r;
}

CooptRequest fixed() {
    CooptRequest r;
    r.bands = {band("5", 6240e6, 6739.2e6), band("9", 7737.6e6, 8236.8e6)};
    r.bands[0].pair = UwbPair{"tapered slot", "balanced bow-tie", UwbPulse::monocycle, 12345};
    r.bands[1].pair = UwbPair{"balanced bow-tie", "tapered slot", UwbPulse::fifth_derivative, 12345};
    r.etch_mm = r.er_delta = 0;
    r.latin_samples = r.refinement_passes = 0;
    return r;
}

// Synthetic calibrated-sweep interface fixture. A lossless delay changes
// phase only. The separately supplied efficiency is deliberately below 1-|S11|^2.
CooptSweep line(const CooptRequest& r, const CooptTrial& t, const CooptGrid& grid) {
    CooptSweep result{CooptSource::fdtd, "fixture", t, {}};
    for (std::size_t i = 0; i < grid.size(); ++i) {
        auto& bins = result.bands.emplace_back();
        const auto& pair = r.bands[i].pair;
        for (double f : grid[i]) {
            const double delay = 947.25 + (pair ? pair->reference_ps : 0);
            bins.push_back({f, 0.1, 0.7, 1.0, std::polar(0.03, -tau * f * delay * 1e-12)});
        }
    }
    return result;
}

const CooptRecord& chosen(const CooptReport& report) {
    return report.solves.at(report.candidates.at(report.selected).first_solve);
}

TEST_CASE("Joint search fits independent wireless masks on one host", "[antenna_coopt]") {
    auto r = wireless();
    const auto dual = MultiBandUwbCoOptimizer::optimize(r);
    REQUIRE(dual.passed);
    REQUIRE(chosen(dual).verification_tier == "analytical_surrogate");
    REQUIRE(chosen(dual).bands.size() == 2);
    REQUIRE(chosen(dual).bands[0].samples == 129);
    REQUIRE(chosen(dual).bands[1].samples == 701);
    r.bands.push_back(band("6", 5.925e9, 7.125e9));
    const auto tri = MultiBandUwbCoOptimizer::optimize(r);
    REQUIRE_FALSE(tri.candidates.front().passed);
    REQUIRE(tri.passed);
    REQUIRE(tri.candidates[tri.selected].worst.part_count == 1);
    REQUIRE(chosen(tri).trial.geometry != r.start);
    REQUIRE(tri.solves.size() <= r.solve_budget);
    REQUIRE_FALSE(tri.pareto.empty());
    for (const auto& record : tri.solves) {
        REQUIRE(record.bands.size() == 3);
        REQUIRE(record.trial.geometry.branch_mm <= r.length_mm);
        REQUIRE(record.trial.geometry.gap_mm >= r.lower.gap_mm);
    }
    const auto& replay = tri.solves.at(tri.first_replay);
    REQUIRE(replay.trial.stage == CooptStage::refined);
    REQUIRE(replay.trial.cell_mm == r.cell_mm / 2);
    REQUIRE(replay.bands[2].samples == 2401);
    REQUIRE(tri.solves.back().trial.state == r.holdout);
    REQUIRE(tri.solves.back().trial.geometry == chosen(tri).trial.geometry);
}

TEST_CASE("Disjoint cellular and satellite windows keep separate limits", "[antenna_coopt]") {
    auto r = wireless();
    r.length_mm = 65;
    r.upper.branch_mm = 62;
    SECTION("cellular low, mid and high") {
        r.bands = {band("low", 824e6, 894e6), band("mid", 1710e6, 1880e6), band("high", 2110e6, 2170e6)};
        r.lower.branch_mm = 42;
        r.start.branch_mm = 53;
        r.lower.stub_mm = 17;
        r.upper.stub_mm = 28;
        r.start.stub_mm = 24;
    }
    SECTION("GNSS L1, L2, L5") {
        r.bands = {band("L1", 1.56e9, 1.59e9), band("L2", 1.21e9, 1.24e9), band("L5", 1.16e9, 1.19e9)};
        r.lower.branch_mm = 35;
        r.start.branch_mm = 39;
        r.lower.stub_mm = 26;
        r.upper.stub_mm = 35;
        r.start.stub_mm = 30;
    }
    r.bands[1].min_efficiency = 0.65;
    const auto report = MultiBandUwbCoOptimizer::optimize(r);
    REQUIRE(report.passed);
    for (const auto& b : chosen(report).bands) {
        REQUIRE(*b.s11_margin_db >= 0);
        REQUIRE(*b.efficiency_margin >= 0);
    }
}

TEST_CASE("UWB channels 5 and 9 recover excess delay and both real pulses", "[antenna_coopt]") {
    const auto report = MultiBandUwbCoOptimizer::optimize(fixed(), line);
    REQUIRE(report.passed);
    REQUIRE(report.solves.size() == 3);
    for (const auto& solve : report.solves) {
        REQUIRE(solve.verification_tier == "full_wave_calibrated");
        REQUIRE(solve.source == CooptSource::fdtd);
        for (const auto& b : solve.bands) {
            REQUIRE(b.pulse);
            CHECK(std::abs(b.pulse->mean_excess_ps - 947.25) < 1e-6);
            CHECK(b.pulse->ripple_ps < 1e-5);
            CHECK(std::abs(b.pulse->fidelity - 1) < 1e-12);
        }
    }
}

TEST_CASE("A wide pulse exposes dispersion independently of match", "[antenna_coopt]") {
    auto r = fixed();
    r.bands = {band("wide", 3.1e9, 10.6e9)};
    r.bands.front().pair = UwbPair{"monopole", "probe", UwbPulse::fifth_derivative};
    const auto screen = MultiBandUwbCoOptimizer::optimize(r);
    REQUIRE(chosen(screen).bands[0].pulse);
    REQUIRE(chosen(screen).bands[0].samples == 7501);
    const auto report = MultiBandUwbCoOptimizer::optimize(r, [](const auto& spec, const auto& t, const auto& f) {
        auto sweep = line(spec, t, f);
        sweep.source = CooptSource::touchstone;
        for (auto& x : sweep.bands.front()) {
            const double offset = (x.hz - 6.85e9) / 1e9;
            *x.transfer *= std::polar(1.0, offset * offset);
        }
        return sweep;
    });
    const auto& b = chosen(report).bands.front();
    REQUIRE_FALSE(report.passed);
    REQUIRE(b.mask_failures_hz.empty());
    REQUIRE(b.pulse);
    CHECK(std::abs(b.pulse->ripple_ps - 2 * 3.7495e3 / tau) < 1e-5);
    CHECK(b.pulse->fidelity < 0.8);
    CHECK(b.pulse->fidelity > 0.1);
    CHECK(chosen(report).source == CooptSource::touchstone);
}

TEST_CASE("Amplitude distortion alone rejects a flat-delay population", "[antenna_coopt]") {
    auto r = fixed();
    r.bands.resize(1);
    r.populations.push_back({coil, {}});
    // Positive amplitude gives its maximum correlation at zero excess lag.
    // Integrate the monocycle energy in each half as an independent check.
    double first = 0, second = 0;
    for (int i = 0; i <= 500; ++i) {
        const double u = (6240 + i * 499.2 / 500) / 6489.6;
        const double energy = u * u * std::exp(-u * u);
        (i < 250 ? first : second) += (i == 0 || i == 500) ? energy / 2 : energy;
    }
    const double expected = (first + 0.1 * second) /
                            std::sqrt((first + second) * (first + 0.01 * second));
    const auto report = MultiBandUwbCoOptimizer::optimize(r, [](const auto& spec, const auto& t, const auto& f) {
        auto sweep = line(spec, t, f);
        if (t.population == 0)
            for (auto& x : sweep.bands[0])
                if (x.hz >= 6489.6e6) *x.transfer *= 0.1;
        return sweep;
    });
    const auto& rejected = report.solves.front().bands.front();
    REQUIRE(rejected.pulse);
    REQUIRE(std::abs(rejected.pulse->fidelity - expected) < 1e-12);
    REQUIRE(rejected.pulse->ripple_ps < 1e-5);
    REQUIRE(rejected.pulse->fidelity_margin < 0);
    REQUIRE_FALSE(rejected.passed);
    REQUIRE(report.passed);
    REQUIRE(chosen(report).trial.population == 1);
}

TEST_CASE("Equal trials retain input order and a holdout can fail on its own", "[antenna_coopt]") {
    auto r = fixed();
    r.bands = wireless().bands;
    r.latin_samples = 3;
    r.refinement_passes = 1;
    const auto report = MultiBandUwbCoOptimizer::optimize(r, [](const auto& spec, const auto& t, const auto& f) {
        auto sweep = line(spec, t, f);
        if (t.stage == CooptStage::holdout) sweep.bands[0][7].realized_efficiency = 0.01;
        return sweep;
    });
    REQUIRE(report.selected == 0);
    REQUIRE(report.solves[report.first_replay].passed);
    REQUIRE_FALSE(report.solves.back().passed);
    REQUIRE_FALSE(report.passed);
}

TEST_CASE("One-bin holes on the refined grid and independent state veto the winner", "[antenna_coopt]") {
    auto r = fixed();
    r.bands = wireless().bands;
    r.bands[1].min_realized_gain_dbi = 0.5;
    r.bands[1].angle_deg = 60;
    const auto report = MultiBandUwbCoOptimizer::optimize(r, [](const auto& spec, const auto& t, const auto& f) {
        auto sweep = line(spec, t, f);
        for (auto& x : sweep.bands[1]) {
            if (x.hz == 5450.5e6 || x.hz == 5689.5e6) {
                x.s11 = 0.9;
                x.realized_efficiency = 0.1;
            }
            if (t.stage == CooptStage::holdout) x.realized_gain_dbi = -2;
        }
        return sweep;
    });
    REQUIRE(chosen(report).passed);
    REQUIRE_FALSE(report.passed);
    const auto& refined = report.solves[1].bands[1];
    REQUIRE(refined.mask_failures_hz == std::vector<double>{5450.5e6, 5689.5e6});
    REQUIRE(*refined.worst_s11_hz == 5450.5e6);
    REQUIRE(*refined.s11_margin_db == -10 - 20 * std::log10(0.9));
    REQUIRE(*report.solves.back().bands[1].gain_margin_db == -2.5);
    REQUIRE(report.solves.back().bands[0].passed);
}

TEST_CASE("Absent support, phase nulls and stale solves never acquire pulse metrics", "[antenna_coopt]") {
    auto r = fixed();
    unsigned calls = 0;
    const auto report = MultiBandUwbCoOptimizer::optimize(r,
        [&](const auto& spec, const auto& t, const auto& grid) -> std::optional<CooptSweep> {
            ++calls;
            if (t.stage == CooptStage::holdout) return std::nullopt;
            auto sweep = line(spec, t, grid);
            auto& bins = sweep.bands[0];
            if (t.stage == CooptStage::refined) {
                sweep.trial.geometry.tap_mm += 0.1;
                return sweep;
            }
            bins[100].transfer = 0;
            auto& bad = sweep.bands[1];
            bad[3].converged = false;
            bad[4].transfer.reset();
            bad[9].realized_efficiency = 1;
            bad.erase(bad.begin() + 6);
            return sweep;
        });
    REQUIRE(calls == report.solves.size());
    REQUIRE_FALSE(report.passed);
    REQUIRE(report.pareto.empty());
    REQUIRE(chosen(report).bands[0].phase_null_hz.size() == 1);
    REQUIRE(chosen(report).bands[1].unsupported_hz.size() == 4);
    for (const auto& solve : report.solves) {
        REQUIRE(solve.verification_tier == "unverified");
        REQUIRE_FALSE(solve.complete);
        for (const auto& b : solve.bands) REQUIRE_FALSE(b.pulse);
    }
}

TEST_CASE("Corner ranking rejects the nominal optimum and preserves Pareto tradeoffs", "[antenna_coopt]") {
    auto r = wireless();
    r.latin_samples = r.refinement_passes = 0;
    r.populations = {{}, {coil, cap}, {coil, {}}, {{}, cap}};
    const auto report = MultiBandUwbCoOptimizer::optimize(r, [](const auto& spec, const auto& t, const auto& f) {
        auto sweep = line(spec, t, f);
        for (auto& bins : sweep.bands) {
            for (auto& x : bins) {
                if (t.population == 0) x.s11 = t.corner.etch_mm > 0 && t.corner.er_delta < 0 ? 0.45 : 0.01;
                if (t.population == 1) {
                    x.s11 = 0.06 + t.corner.series_fraction - t.corner.shunt_fraction;
                    x.realized_efficiency = 0.82;
                }
                if (t.population == 2) x.s11 = 0.25;
                if (t.population == 3) x.s11 = 0.29;
            }
        }
        return sweep;
    });
    REQUIRE(report.solves.front().passed);
    REQUIRE_FALSE(report.candidates.front().passed);
    const auto& limit = report.candidates[0].limiting_corners.at(0);
    REQUIRE(limit.margin < 0);
    const auto& fragile = report.solves.at(limit.solve).trial.corner;
    REQUIRE(fragile.etch_mm == r.etch_mm);
    REQUIRE(fragile.er_delta == -r.er_delta);
    REQUIRE(report.candidates[1].solve_count == 17);
    REQUIRE(report.selected == 1);
    REQUIRE(report.passed);
    REQUIRE(report.pareto == std::vector<std::size_t>{0, 1, 2});
    REQUIRE(std::abs(report.candidates[1].worst.worst_s11_db - 20 * std::log10(0.12)) < 1e-12);
}

TEST_CASE("Solve budget is atomic and repeated runs are bit identical", "[antenna_coopt]") {
    auto r = wireless();
    r.solve_budget = 64;
    const auto a = MultiBandUwbCoOptimizer::optimize(r);
    const auto b = MultiBandUwbCoOptimizer::optimize(r);
    REQUIRE(a.budget_limited);
    REQUIRE(a.solves.size() <= r.solve_budget);
    REQUIRE(a.solves.size() == b.solves.size());
    REQUIRE(a.selected == b.selected);
    REQUIRE(a.pareto == b.pareto);
    auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
    for (std::size_t i = 0; i < a.solves.size(); ++i) {
        const auto& x = a.solves[i];
        const auto& y = b.solves[i];
        REQUIRE(x.trial == y.trial);
        for (std::size_t j = 0; j < x.bands.size(); ++j) {
            CHECK(bits(*x.bands[j].worst_s11_db) == bits(*y.bands[j].worst_s11_db));
            CHECK(bits(*x.bands[j].min_efficiency) == bits(*y.bands[j].min_efficiency));
        }
    }
    r.solve_budget = 32;
    REQUIRE_THROWS_AS(MultiBandUwbCoOptimizer::optimize(r), std::invalid_argument);
}

TEST_CASE("Part loss and self resonance change delivered power", "[antenna_coopt]") {
    auto r = fixed();
    r.bands = wireless().bands;
    r.populations = {{coil, cap}};
    const auto a = MultiBandUwbCoOptimizer::optimize(r);
    r.populations[0].series->q_at_1ghz = 1;
    const auto b = MultiBandUwbCoOptimizer::optimize(r);
    REQUIRE(*chosen(b).bands[0].min_efficiency < *chosen(a).bands[0].min_efficiency);
    r.populations[0].series->srf_hz = 5.5e9;
    const auto c = MultiBandUwbCoOptimizer::optimize(r);
    REQUIRE(*chosen(c).bands[1].min_efficiency < *chosen(b).bands[1].min_efficiency);
    r.populations[0].shunt->value = 0.317e-12;
    REQUIRE_THROWS_AS(MultiBandUwbCoOptimizer::optimize(r), std::invalid_argument);
}

TEST_CASE("Invalid masks, host envelope and duplicate support fail closed", "[antenna_coopt]") {
    auto r = fixed();
    SECTION("duplicate bin") {
        const auto report = MultiBandUwbCoOptimizer::optimize(r, [](const auto& spec, const auto& t, const auto& f) {
            auto sweep = line(spec, t, f);
            sweep.bands[0][1] = sweep.bands[0][0];
            return sweep;
        });
        REQUIRE_FALSE(report.passed);
        REQUIRE_FALSE(chosen(report).bands.front().pulse);
        REQUIRE(chosen(report).bands.back().passed);
        return;
    }
    SECTION("no overlap of states") { r.holdout = r.state; }
    SECTION("maximum branch does not fit") { r.length_mm = 25; }
    SECTION("unresolved gap") { r.etch_mm = r.lower.gap_mm; }
    SECTION("sparse spacing") { r.max_step_hz = 50e6; }
    SECTION("reversed mask") { r.bands[0].high_hz = 1; }
    SECTION("unnamed receiver") { r.bands[0].pair->receiver.clear(); }
    REQUIRE_THROWS_AS(MultiBandUwbCoOptimizer::optimize(r), std::invalid_argument);
}

} // namespace
