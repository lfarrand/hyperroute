// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_radiation.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Complex = std::complex<double>;
constexpr double pi = std::numbers::pi;
constexpr double hz = 299792458;  // Wavelength 1 m.
constexpr double eta = 1.25663706212e-6 * hz;
constexpr double k = 2 * pi;

FieldMesh cube(int radius, double pitch = 40000) {
    FieldMesh m;
    m.pass = true;
    for (int i = -radius; i <= radius; ++i) m.x.push_back(i * pitch);
    m.y = m.z = m.x;
    return m;
}

FdtdRequest pulse() {
    FdtdRequest r;
    r.cpml = {1, 1, 1};
    r.steps = r.step_limit = 400;
    return r;
}

// Closed-form fields of a z-directed current in free space, exp(+jwt).
// Use a unit current moment or a sinusoidal half-wave wire with unit feed current.
Complex dipole(double x, double y, double z, int component, bool wire) {
    const double rho = std::hypot(x, y), r = std::hypot(rho, z);
    const Complex j{0, 1};
    Complex erho, ez, hphi;
    if (wire) {
        const double a = std::hypot(rho, z - 0.25), b = std::hypot(rho, z + 0.25);
        const auto top = std::polar(1.0, -k * a), bottom = std::polar(1.0, -k * b);
        ez = -j * eta / (4 * pi) * (top / a + bottom / b);
        if (rho > 0) {
            erho = j * eta / (4 * pi * rho) * ((z - 0.25) * top / a + (z + 0.25) * bottom / b);
            hphi = j / (4 * pi * rho) * (top + bottom);
        }
    } else {
        const auto wave = std::polar(1 / (4 * pi * r), -k * r);
        const auto near_term = (1.0 - j / (k * r)) / r;
        const auto er = 2 * eta * wave * near_term * (z / r);
        const auto et = eta * wave * (j * k + near_term) * (rho / r);
        erho = (rho * er + z * et) / r;
        ez = (z * er - rho * et) / r;
        hphi = wave * (j * k + 1 / r) * (rho / r);
    }
    if (component == 2) return ez;
    if (rho == 0 || component == 5) return {};
    if (component < 2) return erho * ((component == 0 ? x : y) / rho);
    return hphi * ((component == 3 ? -y : x) / rho);
}

FdtdHuygens illuminate(bool wire, std::size_t radius, double h_scale = 1) {
    const auto mid = radius + 3;
    auto mesh = cube(static_cast<int>(mid));
    // Grade the normal spacing at both x faces.
    mesh.x[3] += 8000;
    mesh.x[mid + radius] += 8000;
    const auto hi = mid + radius;
    const FdtdBox box{{3, 3, 3}, {hi, hi, hi}};
    FdtdHuygens surface(mesh, pulse(), box, wire ? "Half-wave wire" : "Current element", {hz});
    const auto n = mesh.x.size();
    FdtdResult frame;
    frame.fields.resize(n * n * n);
    frame.dt = 1 / (8 * hz);
    std::vector<std::array<Complex, 6>> phasors(frame.fields.size());
    const std::array axes{&mesh.x, &mesh.y, &mesh.z};
    for (std::size_t z = 2; z <= hi; ++z)
        for (std::size_t y = 2; y <= hi; ++y)
            for (std::size_t x = 2; x <= hi; ++x) {
                if (std::min({x, y, z}) > 3 && std::max({x, y, z}) + 1 < hi) continue;
                const std::array node{x, y, z};
                for (int d = 0; d < 6; ++d) {
                    std::array<double, 3> q{};
                    for (int a = 0; a < 3; ++a) {
                        const auto& line = *axes[a];
                        const auto i = node[a];
                        const bool half = d < 3 ? a == d : a != d - 3;
                        q[a] = (line[i] + line[i + half]) * 0.5e-6;
                    }
                    phasors[x + n * (y + n * z)][d] = dipole(q[0], q[1], q[2], d, wire);
                }
            }
    for (frame.steps = 1; frame.steps <= 8; ++frame.steps) {
        const auto e = std::polar(1.0, 2 * pi * frame.steps / 8);
        const auto h = std::polar(h_scale, 2 * pi * (frame.steps - 0.5) / 8);
        for (std::size_t i = 0; i < phasors.size(); ++i)
            for (int d = 0; d < 6; ++d)
                frame.fields[i][d] = std::real(phasors[i][d] * (d < 3 ? e : h));
        surface.sample(frame);
    }
    return surface;
}

TEST_CASE("A Hertzian source gives sin squared, the absolute power and two axial nulls", "[fdtd_radiation]") {
    const double watts = eta * k * k / (12 * pi);
    const auto surface = illuminate(false, 8);
    const auto r = surface.pattern(0, {2 * watts, 1.25 * watts, 0.25 * watts, 1e-10}, 24, 24);
    CAPTURE(r.radiated_w, r.flux_w, watts);
    CHECK(r.hz == hz);
    CHECK(r.source == "Current element");
    CHECK(r.limits.find("regulatory") != std::string::npos);
    REQUIRE(r.gain == FdtdGain::valid);
    CHECK(r.flux_error_w < 0.02 * watts);
    CHECK(r.budget_error_w < 0.02 * watts);
    REQUIRE(r.efficiency);
    CHECK(std::abs(*r.efficiency - 0.8) < 0.02);
    for (const auto& point : r.pattern) {
        REQUIRE(point.directivity);
        REQUIRE(point.realised_gain);
        const double expected = 1.5 * std::pow(std::sin(point.theta), 2);
        CHECK(std::abs(*point.directivity - expected) < 0.015);
        CHECK(std::abs(*point.realised_gain - expected / 2) < 0.015);
        if (point.theta == 0 || point.theta == pi) CHECK(*point.directivity < 1e-5);
    }
    const auto moved = illuminate(false, 10).pattern(0, {watts, watts, 0, 0}, 24, 24);
    CHECK(std::abs(moved.radiated_w / r.radiated_w - 1) < 0.03);
    for (std::size_t i = 0; i < r.pattern.size(); ++i)
        CHECK(std::abs(moved.pattern[i].watts_per_sr - r.pattern[i].watts_per_sr) < 0.01 * watts / (4 * pi));

    const auto wrong = surface.pattern(0, {watts, watts, watts * 0.1, 0}, 12, 12);
    CHECK(wrong.budget_error_w > 0.05 * watts);
    CHECK(wrong.gain == FdtdGain::imbalance);
    CHECK_FALSE(wrong.efficiency);
    CHECK_FALSE(wrong.pattern[72].realised_gain);
    CHECK(wrong.pattern[72].directivity.has_value());
    const auto weak = surface.pattern(0, {watts, watts, 0, watts}, 12, 12);
    CHECK(weak.gain == FdtdGain::unresolved);
    CHECK_FALSE(weak.pattern[72].realised_gain);
}

TEST_CASE("Flux alone can veto gain even when the port budget matches", "[fdtd_radiation]") {
    const auto surface = illuminate(false, 7, 0.25);
    const double w = surface.pattern(0, {0, 0, 0, 0}, 12, 12).radiated_w;
    const auto r = surface.pattern(0, {w, w, 0, 0}, 12, 12);
    CHECK(r.budget_error_w == 0);
    CHECK(r.flux_error_w > 0.05 * r.flux_w);
    CHECK(r.gain == FdtdGain::imbalance);
    CHECK_FALSE(r.pattern[72].realised_gain);
}

TEST_CASE("Half-wave dipole peaks at 2.15 dBi", "[fdtd_radiation]") {
    const auto r = illuminate(true, 12).pattern(0, {40, 73.13 / 2, 0, 0}, 24, 24);
    CAPTURE(r.flux_w, r.radiated_w);
    CHECK(r.gain == FdtdGain::valid);
    double peak = 0;
    for (const auto& p : r.pattern) peak = std::max(peak, p.directivity.value());
    CHECK(std::abs(10 * std::log10(peak) - 2.15) < 0.3);
}

TEST_CASE("Every Huygens face and its Yee stencil must be in air", "[fdtd_radiation]") {
    const FdtdBox box{{2, 2, 2}, {8, 8, 8}};
    auto m = cube(5);
    auto request = pulse();
    const auto make = [&] { return FdtdHuygens(m, request, box, "gap", {hz}); };
    for (int d = 0; d < 3; ++d) {
        auto bad = box;
        bad.low[d] = 1;
        CHECK_THROWS_AS(FdtdHuygens(m, request, bad, "gap", {hz}), std::invalid_argument);
        bad = box;
        bad.high[d] = 9;
        CHECK_THROWS_AS(FdtdHuygens(m, request, bad, "gap", {hz}), std::invalid_argument);
    }
    m.layers.push_back({"core", "test", -40000, 40000, 4, 0});
    CHECK_THROWS_AS(make(), std::invalid_argument);
    m.outlines = {{{-45000, -45000}, {45000, -45000}, {45000, 45000}, {-45000, 45000}}};
    CHECK_NOTHROW(make());
    m.bodies.push_back({"J1", "test", {80000, 0, 120000, 40000}, -40000, 40000, 2});
    CHECK_THROWS_AS(make(), std::invalid_argument);
    m.bodies.clear();
    m.copper.push_back({4, 4, 7, 0, true});
    CHECK_THROWS_AS(make(), std::invalid_argument);
    m.copper.clear();
    request.initial.push_back({{2, 4, 4, FdtdSite::Ex}, 1});
    CHECK_THROWS_AS(make(), std::invalid_argument);
    request.initial.clear();
    CHECK_THROWS_AS(FdtdHuygens(m, request, box, "gap", {hz, hz}), std::invalid_argument);
    auto surface = make();
    FdtdResult frame;
    frame.steps = 1;
    frame.dt = 1 / (2 * hz);
    frame.fields.resize(1331);
    CHECK_THROWS_AS(surface.sample(frame), std::invalid_argument);
    frame.dt *= 0.5;
    surface.sample(frame);
    CHECK_THROWS_AS(surface.sample(frame), std::invalid_argument);
    CHECK_THROWS_AS(surface.pattern(0, {1, 1, -1, 0}), std::invalid_argument);
    CHECK_THROWS_AS(surface.pattern(1, {}), std::invalid_argument);
}

TEST_CASE("A shielded gap has no exterior power and a weak port cannot report gain", "[fdtd_radiation]") {
    auto m = cube(5, 10000);
    m.conductors = {"signal", "return", "shield"};
    for (std::size_t x = 3; x <= 6; ++x)
        for (std::size_t y = 3; y <= 6; ++y) {
            m.copper.push_back({x, y, 3, 2, false});
            m.copper.push_back({x, y, 7, 2, false});
            if (x == 3 || y == 3 || x == 6 || y == 6)
                for (std::size_t z = 3; z < 7; ++z) m.copper.push_back({x, y, z, 2, true});
        }
    m.copper.push_back({4, 4, 4, 0, false});
    m.copper.push_back({4, 4, 5, 1, false});
    FdtdPort port{{0, 4}, {1, 5}, FdtdDirection::positive_x, 5, {5}, 50, {0},
                  {1e9, 3e9, FdtdLoss::conductivity}, {1e9, 2e9, 3e9}};
    FdtdRadiationRequest r{{{2, 2, 2}, {8, 8, 8}}, "Shielded gap", {0, 0, 0}, 1e-12};
    auto settings = pulse();
    std::size_t steps = 0;
    settings.observe = [&](const FdtdResult& frame) { steps += frame.steps == 1; };
    r.resonance = true;
    const auto replay = solve_fdtd_radiation(m, settings, port, r);
    CHECK(steps == 2);
    REQUIRE(replay.size() == 1);
    CHECK(replay.front().gain == FdtdGain::unresolved);
    CHECK_FALSE(replay.front().pattern.front().realised_gain);
    r.resonance = false;
    port.load.ohms = 50;
    const auto all = solve_fdtd_radiation(m, settings, port, r);
    REQUIRE(all.size() == 3);
    for (std::size_t i = 0; i < all.size(); ++i) {
        CHECK(all[i].hz == port.frequencies_hz[i]);
        CHECK(all[i].radiated_w < 1e-24);
        CHECK_FALSE(all[i].pattern.front().realised_gain);
    }
    r.channel = 1;
    settings.steps = 10;
    const auto truncated = solve_fdtd_radiation(m, settings, port, r);
    REQUIRE(truncated.size() == 1);
    CHECK(truncated.front().hz == 2e9);
    CHECK(truncated.front().gain == FdtdGain::invalid_port);
    r.resonance = true;
    CHECK_THROWS_AS(solve_fdtd_radiation(m, settings, port, r), std::invalid_argument);
    r.channel.reset();
    CHECK_THROWS_AS(solve_fdtd_radiation(m, settings, port, r), std::invalid_argument);
    port.plane = 2;
    CHECK_THROWS_AS(solve_fdtd_radiation(m, settings, port, r), std::invalid_argument);
}

}  // namespace
