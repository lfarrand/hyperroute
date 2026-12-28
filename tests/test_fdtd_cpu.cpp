// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_cpu.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
constexpr double light = 299792458.0;
constexpr double pi = std::numbers::pi;

FieldMesh box(std::size_t nx, std::size_t ny, std::size_t nz, double pitch = 1000) {
    FieldMesh m;
    m.pass = true;
    auto fill = [pitch](auto& v, std::size_t n) {
        for (std::size_t i = 0; i <= n; ++i) v.push_back(i * pitch);
    };
    fill(m.x, nx);
    fill(m.y, ny);
    fill(m.z, nz);
    return m;
}

FdtdRequest run_for(std::size_t steps) {
    FdtdRequest r;
    r.steps = r.step_limit = steps;
    return r;
}

void conserved(const FdtdResult& result) {
    REQUIRE(result.complete);
    REQUIRE(result.energy.front().joules > 0);
    double error = 0;
    for (const auto& e : result.energy)
        error = std::max(error, std::abs(e.joules / result.energy.front().joules - 1));
    CHECK(error < 1e-11);
}

TEST_CASE("A plane pulse travels at the vacuum speed on uniform and graded cells", "[fdtd_cpu]") {
    for (bool graded : {false, true}) {
        for (std::size_t width : {1, 4}) {
            CAPTURE(graded, width);
            auto m = box(160, width, width);
            if (graded) {
                for (auto* axis : {&m.x, &m.y, &m.z})
                    for (std::size_t i = 1; i < axis->size(); ++i)
                        (*axis)[i] = (*axis)[i - 1] + (i <= (axis->size() - 1) / 2 ? 750 : 1250);
            }
            auto r = run_for(graded ? 270 : 210);
            r.magnetic_symmetry[1] = true;
            r.check_every = 11;
            for (std::size_t x = 1; x < 160; ++x) {
                const double u = (m.x[x] - 30000) / 5000;
                for (std::size_t y = 0; y <= width; ++y)
                    for (std::size_t z = 0; z < width; ++z)
                        r.initial.push_back({{x, y, z, FdtdSite::Ez}, std::exp(-u * u / 2)});
            }
            r.probes = {{110, 0, 0, FdtdSite::Ez}, {110, width, width - 1, FdtdSite::Ez}};
            const auto result = solve_fdtd_cpu(m, r);
            conserved(result);
            const auto& trace = result.traces[0];
            const auto peak = std::max_element(trace.begin(), trace.end());
            REQUIRE(*peak > 0.48);
            CHECK(result.traces[1] == trace);
            const double distance = (m.x[110] - 30000) * 1e-6;
            CHECK(std::abs(distance / ((peak - trace.begin()) * result.dt * light) - 1) < 0.01);
        }
    }
}

TEST_CASE("The first two modes of a rectangular PEC cavity agree with theory", "[fdtd_cpu]") {
    // The box is 30 by 20 by 14 mm. TM110 and TE101 have the two lowest frequencies.
    for (double er : {1., 4.4}) {
        for (bool tm : {true, false}) {
            const auto ny = tm ? 20u : 14u;
            auto m = box(30, 20, 14);
            m.layers.push_back({"fill", "test", 0, m.z.back(), er, 0});
            auto r = run_for(500);
            r.check_every = 23;
            for (std::size_t x = 1; x < 30; ++x) {
                for (std::size_t y = 1; y < 20; ++y)
                    for (std::size_t z = 0; z < 14; ++z)
                        if (tm) r.initial.push_back({{x, y, z, FdtdSite::Ez},
                            std::sin(pi * x / 30) * std::sin(pi * y / 20)});
                for (std::size_t y = 0; y < 20; ++y)
                    for (std::size_t z = 1; z < 14; ++z)
                        if (!tm) r.initial.push_back({{x, y, z, FdtdSite::Ey},
                            std::sin(pi * x / 30) * std::sin(pi * z / 14)});
            }
            r.probes = {{15, 10, 7, tm ? FdtdSite::Ez : FdtdSite::Ey}};
            const auto result = solve_fdtd_cpu(m, r);
            conserved(result);
            const auto& f = result.traces.front();
            std::vector<double> crossings;
            for (std::size_t i = 1; i < f.size(); ++i)
                if (f[i - 1] > 0 && f[i] <= 0)
                    crossings.push_back(i - 1 + f[i - 1] / (f[i - 1] - f[i]));
            REQUIRE(crossings.size() >= 3);
            const double measured = (crossings.size() - 1) / ((crossings.back() - crossings.front()) * result.dt);
            const double exact = light * 500 / std::sqrt(er) * std::hypot(1. / 30, 1. / ny);
            CAPTURE(er, tm, measured, exact);
            CHECK(std::abs(measured / exact - 1) < 0.01);
        }
    }
}

// A cosine across y gives two plane waves at opposite angles. At the centre
// frequency, ky/k is 0 or 1/2. The magnetic symmetry planes preserve this mode.
std::vector<double> packet(bool oblique, std::size_t depth, std::size_t face) {
    const std::size_t width = oblique ? 20 : 1;
    auto m = box(face + depth, width, 1);
    auto r = run_for(610);
    r.cpml[0] = depth;
    r.magnetic_symmetry[1] = true;
    r.check_every = 31;
    const double ky = oblique ? pi / width : 0;
    const double kx = std::sqrt(pi * pi / 100 - ky * ky);
    for (std::size_t x = 120; x <= 300; ++x) {
        const double s = double(x) - 210;
        const double wave = std::cos(kx * s) * std::exp(-s * s / 450);
        for (std::size_t y = 0; y <= width; ++y)
            r.initial.push_back({{x, y, 0, FdtdSite::Ez}, wave * std::cos(ky * y)});
    }
    r.probes = {{270, 0, 0, FdtdSite::Ez}};
    const auto result = solve_fdtd_cpu(m, r);
    REQUIRE(result.complete);
    if (depth && face == 345)
        CHECK(result.energy.back().joules < 0.001 * result.energy.front().joules);
    return result.traces[0];
}

double reflection(const std::vector<double>& incident, const std::vector<double>& total) {
    // Measure 11 frequencies from 0.045 to 0.055 cycles per 1 mm vacuum cell.
    const double courant = 0.95 / std::sqrt(3.);
    double worst = 0;
    for (int bin = 45; bin <= 55; ++bin) {
        std::complex<double> forward{}, reverse{};
        for (std::size_t i = 0; i < total.size(); ++i) {
            const auto phase = std::polar(1., -2 * pi * bin * 0.001 * courant * i);
            forward += incident[i] * phase;
            reverse += (total[i] - incident[i]) * phase;
        }
        REQUIRE(std::abs(forward) > 5);
        worst = std::max(worst, std::abs(reverse / forward));
    }
    return worst;
}

TEST_CASE("CPML absorbs a pulse at normal and oblique incidence", "[fdtd_cpu]") {
    for (bool oblique : {false, true}) {
        // Move the far wall beyond the return distance for the incident trace.
        const auto incident = packet(oblique, 20, 540);
        CHECK(reflection(incident, packet(oblique, 0, 345)) > 0.8);
        for (std::size_t depth : {12, 20}) {
            const auto ratio = reflection(incident, packet(oblique, depth, 345));
            CAPTURE(oblique, depth, ratio);
            CHECK(ratio < 0.01);
        }
    }
}

TEST_CASE("An empty PEC box stays at rest and a pulse conserves energy", "[fdtd_cpu]") {
    auto m = box(13, 9, 8);
    m.x[4] += 300;
    m.y[3] -= 150;
    m.z[5] += 500;
    auto r = run_for(700);
    r.check_every = 7;
    const auto empty = solve_fdtd_cpu(m, r);
    REQUIRE(empty.complete);
    CHECK_FALSE(empty.converged);
    CHECK(empty.stop == FdtdStop::duration);
    for (const auto& e : empty.energy) CHECK(e.joules == 0);
    r.initial = {{{4, 3, 5, FdtdSite::Ex}, 1}, {{7, 4, 1, FdtdSite::Hz}, 0.001}};
    conserved(solve_fdtd_cpu(m, r));
}

TEST_CASE("The mesh sets the time limit and the solver rejects invalid input", "[fdtd_cpu]") {
    auto m = box(5, 5, 5);
    m.x[3] = 2500;
    m.y[4] = 3250;
    m.z[1] = 125;
    auto r = run_for(2);
    const double limit = 1e-6 / (light * std::hypot(1. / 500, 1. / 250, 1. / 125));
    const auto result = solve_fdtd_cpu(m, r);
    CHECK(std::abs(result.cfl / limit - 1) < 1e-14);
    CHECK(result.dt < result.cfl);
    r.dt = std::nextafter(result.cfl, 1.);
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
    r.dt = result.cfl;
    CHECK(solve_fdtd_cpu(m, r).complete);
    r.cpml[1] = 3;
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
    r.cpml[1] = 1;
    r.magnetic_symmetry[1] = true;
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
    r = run_for(1);
    r.probes = {{5, 3, 2, FdtdSite::Ex}};
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
    r.probes.clear();
    r.check_every = 0;
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
    r.check_every = 1;
    m.pass = false;
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
    m.pass = true;
    m.z[2] = m.z[1];
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
}

TEST_CASE("A fixed limit, field failure and energy decay give different results", "[fdtd_cpu]") {
    const auto m = box(80, 1, 1);
    auto r = run_for(400);
    r.magnetic_symmetry[1] = true;
    r.cpml[0] = 15;
    r.step_limit = 11;
    r.check_every = 7;
    for (std::size_t i = 20; i <= 60; ++i) {
        const double value = std::exp(-std::pow((double(i) - 40) / 5, 2));
        for (std::size_t y : {0, 1}) r.initial.push_back({{i, y, 0, FdtdSite::Ez}, value});
    }
    r.decay_fraction = 0.01;
    const auto cut = solve_fdtd_cpu(m, r);
    REQUIRE(cut.steps == 11);
    CHECK_FALSE(cut.complete);
    CHECK_FALSE(cut.converged);
    CHECK(cut.stop == FdtdStop::step_limit);
    REQUIRE(cut.energy.size() == 3);
    CHECK(cut.energy[1].step == 7);
    CHECK(cut.energy[2].step == 11);
    r.step_limit = r.steps;
    const auto decay = solve_fdtd_cpu(m, r);
    CHECK(decay.complete);
    CHECK(decay.converged);
    CHECK(decay.stop == FdtdStop::decay);
    CHECK(decay.steps < r.steps);
    CHECK(decay.energy.back().joules <= decay.energy.front().joules * r.decay_fraction);
    r.energy_limit_j = cut.energy.front().joules / 2;
    const auto high = solve_fdtd_cpu(m, r);
    CHECK(high.stop == FdtdStop::energy_limit);
    CHECK_FALSE(high.complete);
    r.initial[0].value = std::numeric_limits<double>::infinity();
    const auto bad = solve_fdtd_cpu(m, r);
    CHECK(bad.stop == FdtdStop::non_finite);
    CHECK(bad.steps == 0);
    CHECK_FALSE(bad.complete);
    r.initial[0].value = 1e250;
    CHECK(solve_fdtd_cpu(m, r).stop == FdtdStop::non_finite);
}

TEST_CASE("Copper holds the electric field at zero on the sheet and the link", "[fdtd_cpu]") {
    auto m = box(7, 7, 7);
    auto r = run_for(25);
    r.initial = {{{2, 2, 2, FdtdSite::Ex}, 1}};
    r.probes = {{3, 4, 3, FdtdSite::Ex}, {4, 3, 3, FdtdSite::Ey}, {4, 4, 3, FdtdSite::Ez}};
    const auto bare = solve_fdtd_cpu(m, r);
    m.copper = {{3, 3, 3, 0, true}, {3, 3, 4, 0, false}};
    const auto metal = solve_fdtd_cpu(m, r);
    conserved(metal);
    for (std::size_t i = 0; i < r.probes.size(); ++i) {
        CHECK(std::any_of(bare.traces[i].begin(), bare.traces[i].end(), [](double v) { return v != 0; }));
        CHECK(std::all_of(metal.traces[i].begin(), metal.traces[i].end(), [](double v) { return v == 0; }));
    }
    r.initial[0].site = r.probes[2];
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
}

TEST_CASE("Dielectric boundaries use the area of each adjacent cell", "[fdtd_cpu]") {
    auto m = box(5, 5, 5);
    m.x[3] = 3500;
    auto r = run_for(1);
    r.initial = {{{2, 2, 2, FdtdSite::Hy}, 1}};
    r.probes = {{2, 2, 2, FdtdSite::Ez}};
    const double air = solve_fdtd_cpu(m, r).traces[0][1];
    REQUIRE(air > 0);
    m.outlines = {{{0, 0}, {5000, 0}, {5000, 5000}, {0, 5000}}};
    m.layers.push_back({"board", "test", 0, 5000, 3, 0});
    m.cutouts.push_back(Shape::circle({1500, 1500}, 100));
    m.bodies.push_back({"part", "test", {2000, 2000, 3500, 3000}, 2000, 3000, 5});
    const double effective = (1 + 3 + 1.5 * (3 + 5)) / 5;
    CHECK(std::abs(air / solve_fdtd_cpu(m, r).traces[0][1] - effective) < 1e-13);
}

TEST_CASE("One and four workers give identical bits on a graded grid with CPML", "[fdtd_cpu]") {
    auto m = box(15, 16, 17);
    m.x[2] += 100;
    m.y[9] += 250;
    m.z[15] -= 100;
    m.layers.push_back({"board", "test", 7000, 9000, 4.4, 0});
    auto r = run_for(80);
    r.cpml = {4, 5, 4};
    r.initial = {{{6, 8, 7, FdtdSite::Ex}, 0.5}, {{8, 7, 6, FdtdSite::Hy}, -0.002}};
    r.probes = {{3, 7, 5, FdtdSite::Ez}, {11, 9, 4, FdtdSite::Hx}};
    const auto one = solve_fdtd_cpu(m, r);
    r.workers = 4;
    const auto four = solve_fdtd_cpu(m, r);
    REQUIRE(one.complete);
    REQUIRE(four.complete);
    CHECK(one.steps == four.steps);
    auto same = [](double a, double b) {
        return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
    };
    REQUIRE(one.fields.size() == four.fields.size());
    REQUIRE(one.traces.size() == four.traces.size());
    REQUIRE(one.energy.size() == four.energy.size());
    auto identical = [same](const auto& a, const auto& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), same);
    };
    CHECK(std::equal(one.fields.begin(), one.fields.end(), four.fields.begin(), identical));
    CHECK(std::equal(one.traces.begin(), one.traces.end(), four.traces.begin(), identical));
    for (std::size_t i = 0; i < one.energy.size(); ++i) {
        CHECK(one.energy[i].step == four.energy[i].step);
        CHECK(same(one.energy[i].joules, four.energy[i].joules));
    }
}

}  // namespace
