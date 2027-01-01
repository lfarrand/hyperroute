// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_sbr.hpp"
#include <catch2/catch_test_macros.hpp>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using C = EmPhasor;
constexpr double pi = std::numbers::pi, light = 299792458, eta = 376.730313668;
constexpr EmPoint front{0, 0, 1}, back{0, 0, -1};

void plate(EmSbrScene& s, double z, double w) {
    s.mesh.push_back({{-w, -w, z}, {w, -w, z}, {w, w, z}});
    s.mesh.push_back({{-w, -w, z}, {w, w, z}, {-w, w, z}});
}

RadiationBin dipole() {
    // Unit x-directed current element. The two components describe
    // the transverse projection of the x axis on the unit sphere.
    RadiationBin b;
    b.hz = 24e9;
    b.grid = {90, 180, {}};
    for (unsigned i = 0; i <= 90; ++i)
        for (unsigned k = 0; k < 180; ++k) {
            double phi = pi * k / 90;
            b.grid.fields.push_back({std::cos(pi * i / 90) * std::cos(phi), -std::sin(phi)});
        }
    double watts = 4 * pi / (3 * eta);
    // The matched source dissipates half of its input power.
    b.power = {2 * watts, 2 * watts, 0, watts, watts, true, true};
    return b;
}

void same_result(const EmSbrResult& a, const EmSbrResult& b) {
    auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
    CHECK(a.status == b.status);
    CHECK(a.hits == b.hits);
    CHECK(a.edge_terms == b.edge_terms);
    CHECK(bits(a.shift_db) == bits(b.shift_db));
    CHECK(bits(a.boresight_loss_db) == bits(b.boresight_loss_db));
    CHECK(bits(a.squint_deg) == bits(b.squint_deg));
    CHECK(bits(a.shadow_ripple_db) == bits(b.shadow_ripple_db));
    REQUIRE(a.abs_s21);
    REQUIRE(b.abs_s21);
    CHECK(bits(*a.abs_s21) == bits(*b.abs_s21));
    REQUIRE(a.field.size() == b.field.size());
    REQUIRE(a.gain_dbi.size() == b.gain_dbi.size());
    for (std::size_t i = 0; i < a.field.size(); ++i) {
        CHECK(bits(a.gain_dbi[i]) == bits(b.gain_dbi[i]));
        for (int k = 0; k < 3; ++k) {
            CHECK(bits(a.field[i][k].real()) == bits(b.field[i][k].real()));
            CHECK(bits(a.field[i][k].imag()) == bits(b.field[i][k].imag()));
        }
    }
}

TEST_CASE("Item 711 preserves both Yee phasors and the phase center", "[em3d_sbr]") {
    FieldMesh mesh;
    mesh.pass = true;
    for (int i = -5; i <= 5; ++i) mesh.x.push_back(500 * i);
    mesh.y = mesh.z = mesh.x;
    FdtdRequest request;
    request.cpml = {1, 1, 1};
    RadiationBin b;
    b.hz = 24e9;
    b.origin_m = {0, 0, .001};
    PolarizedHuygens surface(mesh, request, {{2, 2, 2}, {8, 8, 8}}, b.hz, b.origin_m);
    FdtdResult frame;
    frame.dt = 1 / (8 * b.hz);
    frame.fields.resize(1331);
    for (frame.steps = 1; frame.steps <= 8; ++frame.steps) {
        double angle = pi * frame.steps / 4;
        for (std::size_t i = 0; i < frame.fields.size(); ++i) {
            double z = static_cast<double>(i / 121) - 5;
            frame.fields[i] = {std::cos(angle), std::sin(angle), 0,
                               -z * std::sin(angle - pi / 8) / eta, z * std::cos(angle - pi / 8) / eta, 0};
        }
        surface.sample(frame);
    }
    b.grid = surface.pattern(8, 16);
    b.power.incident_w = b.power.accepted_w = 1;
    EmSbrScene s;
    s.look = {front, back};
    auto r = solve_em3d_sbr(s, b);
    CHECK(r.status == FdtdGain::unresolved);
    auto phase = std::polar(1., 2 * pi * b.hz * b.origin_m[2] / light);
    REQUIRE(std::abs(b.grid.fields[0].e_theta) > 1e-8);
    CHECK(std::abs(r.field[0][0] - phase * b.grid.fields[0].e_theta) < 1e-14);
    CHECK(std::abs(r.field[0][1] - phase * b.grid.fields[0].e_phi) < 1e-14);
    CHECK(std::abs(r.field[0][1] / r.field[0][0] - C(0, -1)) < 1e-10);
    s.surfaces.push_back({0, {{1, 0, .001}}});
    plate(s, .04, .03);
    auto air = solve_em3d_sbr(s, b);
    CHECK(air.hits > 0);
    CHECK(std::abs(air.field[0][1] - r.field[0][1]) < 1e-14);
    CHECK(air.status == FdtdGain::unresolved);
}

TEST_CASE("Radial tubes agree with a Cartesian integral of plate current", "[em3d_sbr]") {
    auto b = dipole();
    EmSbrScene s;
    s.look = {back, front, {0, -.6, .8}};
    s.density = 256;
    double height = .04, half = .015;
    s.surfaces.push_back({1e18, {}}); // PEC limit without the fringe term.
    plate(s, height, half);
    auto r = solve_em3d_sbr(s, b);
    REQUIRE(r.hits > 0);
    REQUIRE(r.status == FdtdGain::valid);
    // For this source Jx = 2 cos(theta) exp(-jkr)/(eta r).
    // Integrate over x and y independently of the angular cells.
    double k = 2 * pi * b.hz / light, step = 2 * half / 300;
    C expected = 1;
    for (int i = 0; i < 300; ++i)
        for (int m = 0; m < 300; ++m) {
            double x = (i + .5) * step - half, y = (m + .5) * step - half;
            double rr = x * x + y * y + height * height;
            expected -= C(0, k * step * step * height / (2 * pi * rr)) *
                        std::polar(1., -k * (std::sqrt(rr) + height));
        }
    CHECK(std::abs(r.field[0][0] - expected) < .025);
    CHECK(std::abs(r.field[0][1]) < 1e-4);
    CHECK(r.edge_terms == 0);
    s.surfaces[0] = {};
    auto rim = solve_em3d_sbr(s, b);
    CHECK(rim.edge_terms > 0);
    CHECK(std::abs(rim.field[0][0] - r.field[0][0]) > 1e-4);
}

TEST_CASE("Ray doubling and source power both control the installed gain", "[em3d_sbr]") {
    auto b = dipole();
    EmSbrScene s;
    s.look = {front, back, {0, -.6, .8}};
    s.separation_m = .4;
    auto direct = solve_em3d_sbr(s, b);
    REQUIRE(direct.status == FdtdGain::valid);
    CHECK(std::abs(direct.gain_dbi[0] - 10 * std::log10(.75)) < 1e-10);
    REQUIRE(direct.abs_s21);
    CHECK(std::abs(*direct.abs_s21 - std::sqrt(.75) * light / (4 * pi * b.hz * s.separation_m)) < 1e-14);
    b.power.calibrated = false;
    CHECK(solve_em3d_sbr(s, b).status == FdtdGain::unresolved);
    b.power.calibrated = true;
    b.power.loss_w = b.power.incident_w;
    CHECK(solve_em3d_sbr(s, b).status == FdtdGain::imbalance);
    b.power.loss_w = b.power.incident_w / 2;
    s.surfaces.emplace_back();
    plate(s, .04, .02);
    s.density = 1;
    CHECK(solve_em3d_sbr(s, b).status == FdtdGain::unresolved);
    s.density = 8;
    auto coarse = solve_em3d_sbr(s, b);
    REQUIRE(coarse.shift_db > .5);
    CHECK(coarse.status == FdtdGain::unresolved);
    b.power.loss_w = b.power.incident_w;
    CHECK(solve_em3d_sbr(s, b).status == FdtdGain::unresolved);
    b.power.loss_w = b.power.incident_w / 2;
    s.surfaces.push_back({0, {{2.6, .005, .0012}, {1.2, .01, .0005}}});
    plate(s, .02, .008);
    s.mesh[2].surface = s.mesh[3].surface = 1;
    s.density = 64;
    auto one = solve_em3d_sbr(s, b);
    CHECK(one.hits > 0);
    CHECK(one.edge_terms > 0);
    s.threads = 4;
    same_result(one, solve_em3d_sbr(s, b));
    s.bounces = 1;
    CHECK(solve_em3d_sbr(s, b).status == FdtdGain::unresolved);
}

TEST_CASE("Small objects and short gaps require a full-wave model", "[em3d_sbr]") {
    auto b = dipole();
    double lambda = light / b.hz;
    EmSbrScene s;
    s.look = {front};
    s.surfaces.emplace_back();
    s.separation_m = .99 * lambda;
    CHECK_THROWS_AS(solve_em3d_sbr(s, b), std::invalid_argument);
    s.separation_m = 1.01;
    CHECK_THROWS_AS(solve_em3d_sbr(s, b), std::invalid_argument);
    s.separation_m = 0;
    plate(s, .05, .04);
    plate(s, .03, .49 * lambda);
    CHECK_THROWS_AS(solve_em3d_sbr(s, b), std::invalid_argument);
    s.mesh.resize(2);
    plate(s, .99 * lambda, .02);
    CHECK_THROWS_AS(solve_em3d_sbr(s, b), std::invalid_argument);
    s.mesh.clear();
    plate(s, lambda, .02);
    CHECK(solve_em3d_sbr(s, b).hits > 0);
    s.hz = 60e9;
    CHECK_THROWS_AS(solve_em3d_sbr(s, b), std::invalid_argument);
    s.hz = b.hz;
    s.incident_w = 1;
    CHECK_THROWS_AS(solve_em3d_sbr(s, b), std::invalid_argument);
    s.source.push_back({{}, {.03, 0, 0}, {0, .03, 0}, front, {0, -1 / eta, 0}, {1, 0, 0}});
    s.mesh.clear();
    plate(s, .5 * lambda, .03);
    CHECK_THROWS_AS(solve_em3d_sbr(s), std::invalid_argument);
    s.mesh.clear();
    plate(s, .05, .36);
    CHECK_THROWS_AS(solve_em3d_sbr(s), std::invalid_argument);
    s.mesh.clear();
    s.hz = 77e9;
    plate(s, .05, .348);
    CHECK_THROWS_AS(solve_em3d_sbr(s), std::invalid_argument);
}
} // namespace
