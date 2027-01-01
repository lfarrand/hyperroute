// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_radiation.hpp"
#include "kr/fdtd_materials.hpp"
#include "kr/fdtd_checkpoint.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <filesystem>
#include <limits>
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

std::vector<std::array<Complex, 6>> dipole_fields(const FieldMesh& mesh, std::size_t hi, bool wire) {
    const auto n = mesh.x.size();
    std::vector<std::array<Complex, 6>> phasors(n * n * n);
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
    return phasors;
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
    const auto phasors = dipole_fields(mesh, hi, wire);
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

FieldMesh shield() {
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
    return m;
}

TEST_CASE("A Huygens budget includes sheet, ferrite and stackup losses once", "[material][native]") {
    auto m = shield();
    m.layers.push_back({"core", "test", -20000, 20000, 2, 0.1, {{1.4}, 20000}});
    m.outlines = {{{-20000, -20000}, {20000, -20000}, {20000, 20000}, {-20000, 20000}}};
    FdtdPort p{{0, 4}, {1, 5}, FdtdDirection::positive_x, 5, {5}, 50, {50},
               {1e9, 3e9, FdtdLoss::djordjevic_sarkar}, {1e9, 2e9, 3e9}};
    FdtdMaterials materials;
    materials.surfaces[0] = fit_fdtd_surface({}, 1e9, 3e9);
    FdtdRadiationRequest r{{{2, 2, 2}, {8, 8, 8}}, "Shielded gap", {}, 0};
    r.materials = &materials;
    r.channel = 1;
    auto q = pulse();
    q.steps = q.step_limit = 1500;
    auto result = solve_fdtd_radiation(m, q, p, r);
    REQUIRE(result.size() == 1);
    const auto& bin = result.front();
    REQUIRE(bin.gain != FdtdGain::invalid_port);
    REQUIRE(bin.dielectric_loss_w);
    CHECK(*bin.dielectric_loss_w > 0);
    CHECK(bin.conductor_loss_w > 0);
    CHECK(bin.magnetic_loss_w > 0);
    CHECK(std::abs(bin.power.loss_w / bin.power.accepted_w - 1) < 1e-6);
    REQUIRE(bin.power_drift);
    CHECK(bin.power_drift->max_power_drift < 1e-6);
    materials.regions.push_back({{0, 0, 0}, {1, 1, 1}, {2}});
    CHECK_THROWS_AS(solve_fdtd_radiation(m, q, p, r), std::invalid_argument);
    m.outlines.clear();
    m.layers[0].epsilon_r = 1;
    m.layers[0].loss_tangent = 0;
    CHECK_THROWS_AS(FdtdHuygens(m, q, r.box, "ferrite", p.frequencies_hz, &p), std::invalid_argument);
}

TEST_CASE("A shielded gap has no exterior power and a weak port cannot report gain", "[fdtd_radiation]") {
    const auto m = shield();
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
    CHECK_FALSE(replay.front().power_drift);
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
    CHECK_FALSE(truncated.front().power_drift);
    r.resonance = true;
    CHECK_THROWS_AS(solve_fdtd_radiation(m, settings, port, r), std::invalid_argument);
    r.channel.reset();
    CHECK_THROWS_AS(solve_fdtd_radiation(m, settings, port, r), std::invalid_argument);
    port.plane = 2;
    CHECK_THROWS_AS(solve_fdtd_radiation(m, settings, port, r), std::invalid_argument);
}

TEST_CASE("Balanced radiation can still shift into loss late in the record", "[fdtd_radiation]") {
    const FdtdPowerSnapshot early{100, 85, 15}, late{100, 80, 20};
    const auto drift = fdtd_power_drift(early, late, 0);
    REQUIRE(drift);
    CHECK(drift->delta_accepted == 0);
    CHECK(drift->delta_flux == -0.05);
    CHECK(drift->delta_loss == 0.05);
    CHECK(drift->max_power_drift == 0.05);
    CHECK(drift->provisional);
    CHECK_FALSE(fdtd_power_drift(early, late, 0, 0.05)->provisional);
    CHECK_FALSE(fdtd_power_drift(early, {100, 83, 17}, 0)->provisional);
    const auto settled = fdtd_power_drift(late, late, 0);
    REQUIRE(settled);
    CHECK(settled->max_power_drift == 0);
    CHECK_FALSE(settled->provisional);
    CHECK_FALSE(fdtd_power_drift(early, late, 100));
    CHECK_FALSE(fdtd_power_drift(early, {0, 0, 0}, 0));
    CHECK_FALSE(fdtd_power_drift({100, 85, {}}, late, 0));
    CHECK_FALSE(fdtd_power_drift(early, {100, 80, {}}, 0));
    CHECK_FALSE(fdtd_power_drift(early, {100, std::numeric_limits<double>::infinity(), 20}, 0));
    CHECK_THROWS_AS(fdtd_power_drift(early, late, 0, -1), std::invalid_argument);
}

TEST_CASE("Loss integrates the electric phasor over the occupied slab only", "[fdtd_radiation]") {
    auto m = cube(5);
    m.layers.push_back({"core", "test", -40000, 0, 4, 0.05});
    m.outlines = {{{-40000, -40000}, {40000, -40000}, {40000, 40000}, {-40000, 40000}}};
    // One of four cells is replaced by a lossless body.
    m.bodies.push_back({"U1", "test", {0, 0, 40000, 40000}, -40000, 0, 2});
    FdtdPort p{{0, 4}, {1, 5}, FdtdDirection::positive_y, 5, {5}, 50, {},
               {hz, 3 * hz, FdtdLoss::conductivity}, {hz, 2 * hz}};
    auto request = pulse();
    request.steps = 48;
    for (auto model : {FdtdLoss::conductivity, FdtdLoss::debye}) {
        p.band.model = model;
        FdtdHuygens surface(m, request, {{2, 2, 2}, {8, 8, 8}}, "Slab", p.frequencies_hz, &p);
        FdtdResult frame;
        frame.dt = 1 / (8 * hz);
        frame.fields.resize(1331);
        for (frame.steps = 1; frame.steps <= 48; ++frame.steps) {
            const double angle = 2 * pi * frame.steps / 8;
            for (auto& f : frame.fields) f = {3 * std::cos(angle), 4 * std::sin(angle), std::cos(2 * angle)};
            surface.sample(frame);
        }
        for (std::size_t i : {0, 1}) {
            const auto r = surface.pattern(i, {1, 1, 0, 0}, 2, 4);
            const auto er = fdtd_permittivity(m.layers.front(), p.band, r.hz);
            const double sigma = -2 * pi * r.hz * er.imag() / (eta * hz);
            const double expected = 0.5 * sigma * (i ? 1 : 25) * 3 * 0.04 * 0.04 * 0.04;
            REQUIRE(r.dielectric_loss_w);
            CHECK(std::abs(*r.dielectric_loss_w / expected - 1) < 1e-12);
        }
    }
}

TEST_CASE("Dense material cannot silently substitute zero for unavailable loss", "[fdtd_radiation]") {
    auto m = cube(9);
    m.layers.push_back({"core", "test", -240000, 240000, 4, 0.05});
    m.outlines = {{{-240000, -240000}, {240000, -240000}, {240000, 240000}, {-240000, 240000}}};
    auto q = pulse();
    q.steps = 3;
    FdtdPort p{{0, 8}, {1, 9}, FdtdDirection::positive_x, 9, {9}, 50, {},
               {0.5 * hz, 1.5 * hz, FdtdLoss::conductivity}, {hz}};
    FdtdHuygens surface(m, q, {{2, 2, 2}, {16, 16, 16}}, "Dense", {hz}, &p);
    FdtdResult frame;
    frame.dt = 1 / (8 * hz);
    frame.fields.resize(19 * 19 * 19);
    FdtdBin bin{hz, FdtdBinState::valid, {{9, {}, {}, 1}}};
    bin.incident_w = bin.accepted_w = 1;
    for (frame.steps = 1; frame.steps <= 3; ++frame.steps) surface.sample(frame);
    const auto r = surface.port_pattern(0, bin, 0);
    CHECK_FALSE(r.dielectric_loss_w);
    CHECK_FALSE(r.power_drift);
    CHECK_FALSE(r.efficiency);
    CHECK(r.power.accepted_w == 1);
    CHECK(r.gain == FdtdGain::unresolved);
}

// Manufactured radiation record. A matched pulse finishes at sample 32.
// A ringing mode continues to transfer power from the slab into the dipole
// with the port silent. The short pulse has the same split after one cycle.
FdtdRadiation radiation_record(bool ringing, std::size_t steps, double limit = fdtd_power_drift_limit,
                               double boundary_pulse = 0) {
    auto m = cube(9);
    m.layers.push_back({"core", "test", 0, 40000, 4, 0.05});
    m.outlines = {{{0, 0}, {40000, 0}, {40000, 40000}, {0, 40000}}};
    auto q = pulse();
    q.steps = steps;
    FdtdResult frame;
    frame.dt = 1 / (8 * hz);
    FdtdPort p{{0, 8}, {1, 9}, FdtdDirection::positive_x, 9, {9}, 50, {},
               {0.5 * hz, 1.5 * hz, FdtdLoss::conductivity}, {hz}, 1 / (4 * pi * frame.dt)};
    const FdtdBox box{{3, 3, 3}, {15, 15, 15}};
    FdtdHuygens surface(m, q, box, "Pulse", {hz}, &p);
    const auto phasors = dipole_fields(m, 15, false);
    frame.fields.resize(phasors.size());

    // The source is even about step 16 and its DFT is real. A single
    // voltage impulse there gives half the source after midpoint averaging.
    double drive = 0;
    for (int i = 0; i < 32; ++i) {
        const double t = i + 0.5 - 16;
        drive += std::exp(-t * t / 8) * std::pow(std::cos(pi * t / 4), 2);
    }
    const double accepted = std::pow(drive / steps, 2) / (2 * p.z0);
    const double dipole_w = eta * k * k / (12 * pi);
    const double slab_w = pi * 0.2 * 0.04 * 0.04 * 0.04 / eta;
    double moment = 0, field = 0;
    for (std::size_t cycle = 1; cycle <= steps / 8; ++cycle) {
        const double split = ringing ? 0.95 * (1 - std::pow(0.8, cycle)) : 0.8;
        const double next_moment = steps / 8.0 * std::sqrt(accepted * split / dipole_w);
        const double next_field = steps / 8.0 * std::sqrt(accepted * (1 - split) / slab_w);
        for (int j = 1; j <= 8; ++j) {
            ++frame.steps;
            const auto e = std::polar(1.0, pi * j / 4);
            const auto h = std::polar(1.0, pi * (j - 0.5) / 4);
            for (std::size_t i = 0; i < phasors.size(); ++i)
                for (int d = 0; d < 6; ++d)
                    frame.fields[i][d] = (next_moment - moment) * std::real(phasors[i][d] * (d < 3 ? e : h));
            for (int y : {9, 10})
                for (int z : {9, 10})
                    frame.fields[9 + 19 * (y + 19 * z)][0] = (next_field - field) * e.real();
            auto& gap = frame.fields[9 + 19 * (9 + 19 * 8)][2];
            if (frame.steps == 16) gap = drive / (2 * std::cos(pi / 8) * 0.04);
            // Equal and opposite impulses a period apart cancel at the end.
            if (frame.steps == 32) gap = boundary_pulse * drive / 0.04;
            if (frame.steps == 40) gap = -boundary_pulse * drive / 0.04;
            surface.sample(frame);
        }
        moment = next_moment;
        field = next_field;
    }
    FdtdBin bin{hz, FdtdBinState::valid, {{9, {}, {}, accepted}}};
    bin.incident_w = bin.accepted_w = accepted;
    const auto result = surface.port_pattern(0, bin, 0, {}, limit);
    const auto baseline = surface.pattern(0, result.power);
    CHECK(baseline.gain == FdtdGain::valid);
    CHECK(result.efficiency == baseline.efficiency);
    CHECK(result.pattern.at(72).directivity == baseline.pattern.at(72).directivity);
    return result;
}

TEST_CASE("The final third detects ringing despite balance and a quiet gap", "[fdtd_radiation]") {
    const auto ring = radiation_record(true, 48);
    REQUIRE(ring.power_drift);
    REQUIRE(ring.gain == FdtdGain::provisional);
    const auto& drift = *ring.power_drift;
    // Four complete cycles in the prefix, six in the final transform.
    const double change = 0.95 * (std::pow(0.8, 4) - std::pow(0.8, 6));
    CHECK(std::abs(drift.delta_accepted) < 1e-12);
    CHECK(std::abs(drift.delta_loss + change) < 1e-12);
    CHECK(std::abs(drift.delta_flux - change * ring.flux_w / ring.power.accepted_w /
                   (0.95 * (1 - std::pow(0.8, 6)))) < 1e-12);
    const auto longer = radiation_record(true, 96);
    REQUIRE(ring.efficiency);
    REQUIRE(longer.efficiency);
    CHECK(*longer.efficiency - *ring.efficiency > 0.05);
    // Only the first half of the step-32 voltage impulse contributes to
    // the prefix. Either adjacent cut changes this squared mismatch.
    const auto shifted = radiation_record(true, 48, 0.2, 0.1);
    REQUIRE(shifted.power_drift);
    CHECK(std::abs(shifted.power_drift->delta_accepted - 0.01) < 1e-12);
    CHECK(shifted.power_drift->delta_flux == drift.delta_flux);
    CHECK(shifted.power_drift->delta_loss == drift.delta_loss);
    CHECK(shifted.gain == FdtdGain::valid);
    const auto pulse_only = radiation_record(false, 48);
    REQUIRE(pulse_only.power_drift);
    CHECK(pulse_only.power_drift->max_power_drift < 1e-12);
    CHECK(pulse_only.gain == FdtdGain::valid);
    CHECK(pulse_only.efficiency == radiation_record(false, 96).efficiency);
}

TEST_CASE("A live radiation observer follows a cancelled CPU port through resume", "[fdtd_radiation]") {
    auto m = shield();
    m.layers.push_back({"core", "test", -20000, 20000, 4, 0.4});
    m.outlines = {{{-20000, -20000}, {20000, -20000}, {20000, 20000}, {-20000, 20000}}};
    FdtdPort p{{0, 4}, {1, 5}, FdtdDirection::positive_x, 5, {5, 6}, 50, {50},
               {1e9, 3e9, FdtdLoss::conductivity}, {2e9}};
    auto q = pulse();
    q.steps = q.step_limit = 1600;
    const FdtdRadiationRequest r{{{2, 2, 2}, {8, 8, 8}}, "Loaded gap", {}, 0};
    const auto direct = solve_fdtd_radiation(m, q, p, r).at(0);
    REQUIRE(direct.dielectric_loss_w);
    CHECK(*direct.dielectric_loss_w > 0);
    CHECK(direct.power.loss_w > *direct.dielectric_loss_w);
    REQUIRE(direct.power_drift);
    CHECK(direct.power_drift->max_power_drift < 1e-10);
    CHECK_FALSE(direct.power_drift->provisional);
    const auto check = [&](const FdtdRadiation& sample) {
        CHECK(sample.power.accepted_w == direct.power.accepted_w);
        CHECK(sample.power.loss_w == direct.power.loss_w);
        CHECK(sample.flux_w == direct.flux_w);
        CHECK(sample.dielectric_loss_w == direct.dielectric_loss_w);
        CHECK(sample.power_drift == direct.power_drift);
        CHECK(sample.gain == direct.gain);
        CHECK(sample.efficiency == direct.efficiency);
    };
    q.workers = 4;
    check(solve_fdtd_radiation(m, q, p, r).at(0));
    q.workers = 1;
    auto narrow = p;
    narrow.pulse_sigma_hz = 150e6;
    narrow.frequencies_hz = {1e9, 2e9};
    const auto sweep = solve_fdtd_radiation(m, q, narrow, r);
    REQUIRE(sweep.size() == 2);
    CHECK(sweep[0].gain == FdtdGain::invalid_port);
    CHECK_FALSE(sweep[0].power_drift);
    CHECK(sweep[1].power_drift.has_value());
    const auto baseline = solve_fdtd_port(m, q, p);
    for (auto cut : {100u, 1100u}) {
        FdtdHuygens surface(m, q, r.box, r.source, p.frequencies_hz, &p);
        FdtdExperiment e;
        e.port = p;
        e.request = q;
        e.request.observe = [&](const FdtdResult& frame) { surface.sample(frame); };
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        FdtdCheckpoint file{std::filesystem::temp_directory_path() /
                            ("kr-radiation-" + std::to_string(stamp) + ".bin")};
        file.cancel = [cut](auto step) { return step == cut; };
        REQUIRE(run_fdtd_local(m, e, file).cancelled);
        file.action = FdtdAction::resume;
        const auto resumed = run_fdtd_local(m, e, file);
        std::filesystem::remove(file.file);
        REQUIRE(resumed.reflection);
        CHECK(resumed.reflection->json() == baseline.json());
        const auto& bin = resumed.reflection->bins.at(0);
        check(surface.port_pattern(0, bin, 0));
        const auto supplied = surface.port_pattern(0, bin, 0, 1);
        CHECK(supplied.gain == FdtdGain::imbalance);
        CHECK_FALSE(supplied.power_drift);
    }
}

}  // namespace
