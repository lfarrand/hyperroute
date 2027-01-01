// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/fdtd_materials.hpp"
#include "kr/fdtd_multiport_tdr.hpp"
#include "kr/input_sha256.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Complex = std::complex<double>;
constexpr double c = 299792458, turn = 2 * std::numbers::pi;

FieldMesh plates(unsigned cells = 2) {
    FieldMesh m;
    m.pass = true;
    m.y = m.z = {0, 500};
    m.conductors = {"top", "bottom"};
    for (unsigned i = 0; i <= cells; ++i) m.x.push_back(i * 250.);
    for (unsigned i = 0; i < cells; ++i)
        for (unsigned k : {0, 1}) m.copper.push_back({i, 0, k, k, false});
    m.layers = {{"core", "test", 0, 500, 2, 0.025}};
    return m;
}

FdtdRequest pulse(std::size_t steps) {
    FdtdRequest r;
    r.steps = r.step_limit = steps;
    r.magnetic_symmetry = {true, true, false};
    return r;
}

FdtdPort feed() {
    return {{0, 0}, {1, 1}, FdtdDirection::positive_x, 0, {0, 1}, 50, {50},
            {8e9, 24e9, FdtdLoss::djordjevic_sarkar, 10e9, 6}, {10e9, 16e9, 22e9}};
}

std::string digest(const FdtdResult& r) {
    std::string bytes;
    auto add = [&](const auto& v) { bytes.append(reinterpret_cast<const char*>(&v), sizeof v); };
    for (const auto& node : r.fields) for (double v : node) add(v);
    for (const auto& trace : r.traces) for (double v : trace) add(v);
    for (const auto& sample : r.energy) add(sample.joules);
    return input_sha256(bytes);
}

TEST_CASE("Plating sets the DC resistance and both link caps carry current", "[material][native]") {
    FdtdCopper copper;
    copper.plating = {{1.4e7, 5e-6, 4}, {4.1e7, 0.1e-6, 1}};
    auto sheet = fit_fdtd_surface(copper, 1e8, 4e10);
    CHECK(std::abs(sheet.at(0).real() * (5.8e7 * 35e-6 + 1.4e7 * 5e-6 + 4.1e7 * 0.1e-6) - 1) < 1e-13);
    for (double hz : {1e8, 1e9, 1e10, 4e10}) {
        auto fitted = sheet.at(hz);
        CHECK(fitted.real() > 0);
        CHECK(std::abs(fitted / copper.target(hz) - 1.) < 0.01);
    }
    auto m = plates(3);
    m.z = {0, 500, 1000, 1500};
    m.copper = {{1, 0, 1, 0, true}};
    FdtdMaterials materials;
    materials.surfaces[0] = sheet;
    auto r = pulse(1);
    auto heat = [&](unsigned z) {
        r.initial = {{{1, 0, z, FdtdSite::Hy}, 1}};
        return solve_fdtd_materials(m, r, materials).budget.conductor_j;
    };
    const auto below = heat(2);
    REQUIRE(below > 0);
    CHECK(below == heat(0));
    m.copper.push_back({1, 0, 2, 0, false});
    CHECK(heat(2) == below);
    materials.surfaces[4] = sheet;
    CHECK_THROWS_AS(heat(2), std::invalid_argument);
}

TEST_CASE("The H face uses both half cells and body precedence on a graded mesh", "[material][native]") {
    auto m = plates();
    m.x[2] = 1000;
    auto r = pulse(40);
    r.initial = {{{1, 0, 0, FdtdSite::Hx}, 0.002}};
    const auto vacuum = solve_fdtd_cpu(m, r);
    m.layers[0].magnetic.mu_r.infinity = 2;
    m.bodies.push_back({"L1", "test", {250, 0, 1000, 500}, 0, 500, 2, {{6}, 0}});
    auto run = solve_fdtd_cpu(m, r);
    CHECK(std::abs(run.energy.front().joules / vacuum.energy.front().joules - 5) < 1e-13);
    CHECK(std::abs(run.energy.back().joules / run.energy.front().joules - 1) < 1e-13);
    CHECK(run.cfl == vacuum.cfl);
    m.bodies[0].magnetic.mu_r.debye.push_back({0.25, 1e-11});
    m.bodies[0].magnetic.mu_r.lorentz.push_back({0.1, 1e11, 1e10});
    CHECK(m.to_json().find("\"mu_infinity\":6") != std::string::npos);
    m.bodies[0].magnetic.mu_r = {6};
    m.outlines = {{{1001, 0}, {1002, 0}, {1002, 500}, {1001, 500}}};
    CHECK(std::abs(solve_fdtd_cpu(m, r).energy.front().joules / vacuum.energy.front().joules - 4.75) < 1e-13);
    m.bodies.front().magnetic.conductivity = -1;
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
    m.bodies.clear();
    m.layers.front().magnetic.mu_r.infinity = 0.99;
    CHECK_THROWS_AS(solve_fdtd_cpu(m, r), std::invalid_argument);
}

TEST_CASE("A ferrite pulse has the predicted complex propagation constant and impedance", "[material][native]") {
    auto m = plates(420);
    m.layers[0].epsilon_r = 1;
    m.layers[0].loss_tangent = 0;
    const double omega = turn * 20e9;
    auto& mu = m.layers[0].magnetic.mu_r;
    mu = {2, {{0.3, 9e-12}}, {{0.2, omega, omega / 2}}};
    auto r = pulse(510);
    for (unsigned i = 80; i <= 180; ++i)
        for (unsigned j : {0, 1})
            r.initial.push_back({{i, j, 0, FdtdSite::Ez}, std::exp(-std::pow((double(i) - 130) / 8, 2))});
    r.probes = {{200, 0, 0, FdtdSite::Ez}, {240, 0, 0, FdtdSite::Ez}, {200, 0, 0, FdtdSite::Hy}};
    const auto result = solve_fdtd_materials(m, r, {});
    const auto& run = result.run;
    REQUIRE(run.complete);
    CHECK(std::abs((run.energy.back().joules + result.budget.magnetic_j) / run.energy.front().joules - 1) < 1e-11);
    for (double f : {5e9, 10e9, 15e9}) {
        auto dft = [&](unsigned probe) {
            Complex sum{};
            for (std::size_t i = 0; i <= r.steps; ++i)
                sum += run.traces[probe][i] * std::polar(1., -turn * f * (i - (probe == 2 ? 0.5 : 0)) * run.dt);
            return sum;
        };
        const auto index = std::sqrt(mu.at(f));
        const auto k = turn * f / c * index;
        const auto measured = dft(1) / dft(0);
        const auto expected = std::exp(Complex(0, -0.01) * k);
        const auto impedance = -dft(0) / dft(2) * std::exp(Complex(0, -125e-6) * k);
        const double error = std::abs(impedance / (c * 1.25663706212e-6 * index) - 1.);
        std::cout << "ferrite " << f << " transfer error " << std::abs(measured - expected)
                  << " impedance error " << error << '\n';
        CHECK(std::abs(measured) < 1);
        CHECK(std::abs(measured - expected) < 0.005);
        CHECK(error < 0.005);
    }
}

TEST_CASE("Plane wave delay and loss recover the logarithmic permittivity", "[material][native]") {
    constexpr double low = 1e8, high = 4e10, ref = 2e9, er = 4.2, loss = 0.018;
    auto integral = [](double hz) { return std::log(Complex(high, hz) / Complex(low, hz)); };
    const double density = -er * loss / integral(ref).imag();
    FdtdMaterials materials;
    materials.dielectric_band = {low, high, FdtdLoss::djordjevic_sarkar, ref, 8};
    for (double f : {low, 5e8, ref, 1e10, high}) {
        const double dx = c / (80 * f);
        auto m = plates(420);
        for (std::size_t i = 0; i < m.x.size(); ++i) m.x[i] = i * dx * 1e6;
        m.y[1] = m.z[1] = 2e6 * dx;
        m.layers[0] = {"core", "test", 0, m.z[1], er, loss};
        const double dt = std::min(0.45 / high, 0.75 * dx / c);
        auto r = pulse(static_cast<std::size_t>(560 * dx / (c * dt)));
        r.dt = dt;
        for (unsigned i = 80; i <= 180; ++i)
            for (unsigned j : {0, 1})
                r.initial.push_back({{i, j, 0, FdtdSite::Ez}, std::exp(-std::pow((double(i) - 130) / 8, 2))});
        r.probes = {{200, 0, 0, FdtdSite::Ez}, {240, 0, 0, FdtdSite::Ez}};
        const auto run = solve_fdtd_materials(m, r, materials).run;
        REQUIRE(run.complete);
        auto dft = [&](unsigned probe) {
            Complex sum{};
            for (std::size_t i = 0; i <= r.steps; ++i)
                sum += run.traces[probe][i] * std::polar(1., -turn * f * i * run.dt);
            return sum;
        };
        // The probes are half a vacuum wavelength apart. Unwrap one turn
        // and remove the known Yee spatial and temporal difference factors.
        const Complex phase = (Complex(0, 1) * std::log(dft(1) / dft(0)) + turn) / 40.;
        const auto index = (c * run.dt / dx) * std::sin(phase / 2.) / std::sin(turn * f * run.dt / 2);
        const auto actual = index * index;
        const auto exact = er + density * (integral(f) - integral(ref).real());
        const double real_error = std::abs(actual.real() / exact.real() - 1);
        const double tan_error = std::abs(actual.imag() * exact.real() / (actual.real() * exact.imag()) - 1);
        std::cout << "wave " << f << " real error " << real_error << " tan error " << tan_error << '\n';
        CHECK(real_error < 0.001);
        CHECK(tan_error < 0.02);
    }
}

TEST_CASE("The broadband port owns the gap loss once and closes the power budget", "[material][native]") {
    auto m = plates();
    auto p = feed();
    auto r = pulse(4800);
    CHECK(std::abs(fdtd_permittivity(m.layers[0], p.band, 10e9) - Complex(2, -0.05)) < 1e-14);
    auto plain = solve_fdtd_port(m, r, p);
    REQUIRE(plain.converged);
    CHECK(plain.json().find("djordjevic_sarkar") != std::string::npos);
    m.layers[0].magnetic = {{1.5, {{0.1, 8e-12}}, {{0.2, 2e11, 5e10}}}, 2000};
    FdtdMaterials materials;
    materials.surfaces[0] = {};
    CHECK_FALSE(solve_fdtd_material_port(m, r, p, materials).impedance_sheet);
    materials.surfaces[0] = fit_fdtd_surface({}, 8e9, 24e9);
    FdtdMaterialBudget budget;
    auto ref = solve_fdtd_material_port(m, r, p, materials, &budget);
    REQUIRE(ref.converged);
    CHECK(ref.json().find("SIBC") != std::string::npos);
    REQUIRE(budget.prefix.size() == p.frequencies_hz.size());
    for (std::size_t i = 0; i < ref.bins.size(); ++i) {
        auto& b = ref.bins[i];
        REQUIRE(b.s11);
        CHECK(std::abs(*b.s11) <= 1);
        const auto& power = budget.spectrum.at(i);
        CHECK(power.conductor_w > 0);
        CHECK(power.magnetic_w > 0);
        CHECK(power.dielectric_w > 0);
        double total = power.conductor_w + power.magnetic_w + power.dielectric_w + std::norm(b.voltage) / 100;
        std::cout << "gap " << b.hz << " S11 " << std::abs(*b.s11) << " closure " << total / b.accepted_w - 1 << '\n';
        CHECK(std::abs(total / b.accepted_w - 1) < 1e-6);
    }
    FdtdOptions o;
    o.materials = &materials;
    FdtdProfile profile;
    for (auto backend : {FdtdBackend::reference, FdtdBackend::planes
#ifdef KR_FDTD_METAL
                         , FdtdBackend::metal
#endif
         }) {
        o.backend = backend;
        auto out = run_fdtd_port(m, r, p, o, profile);
        REQUIRE(out);
        CHECK(out->json() == ref.json());
        CHECK(compare_fdtd(ref, *out, "", "").accepted());
    }
    p.band.poles = 9;
    CHECK_THROWS_AS(solve_fdtd_port(m, r, p), std::invalid_argument);
    p = feed();
    p.band.reference_hz = 1;
    CHECK_THROWS_AS(fdtd_permittivity(m.layers.front(), p.band, 10e9), std::invalid_argument);
}

TEST_CASE("All native field backends preserve material states across worker counts", "[material][native]") {
    auto m = plates(10);
    m.layers[0].magnetic = {{1.5, {{0.1, 8e-12}}, {{0.2, 2e11, 5e10}}}, 2000};
    auto r = pulse(96);
    r.initial = {{{3, 0, 0, FdtdSite::Ez}, 1}, {{4, 1, 0, FdtdSite::Hy}, 0.001}};
    r.probes = {{6, 1, 0, FdtdSite::Ez}};
    FdtdCopper copper;
    copper.roughness = FdtdRoughness::Groisse;
    copper.rms_m = 1e-6;
    FdtdMaterials materials;
    materials.dielectric_band = feed().band;
    materials.surfaces[0] = fit_fdtd_surface(copper, 1e8, 40e9);
    const auto ref = solve_fdtd_materials(m, r, materials);
    const auto hash = digest(ref.run);
    std::cout << "native fields, traces and energy " << hash << '\n';
    REQUIRE(ref.budget.dielectric_j > 0);
    FdtdOptions o;
    o.materials = &materials;
    FdtdProfile profile;
    for (auto backend : {FdtdBackend::reference, FdtdBackend::planes
#ifdef KR_FDTD_METAL
                         , FdtdBackend::metal
#endif
         }) {
        o.backend = backend;
        for (unsigned workers : {1, 4}) {
            r.workers = workers;
            for (unsigned i = 0; i < 3; ++i) {
                auto run = run_fdtd(m, r, o, profile);
                REQUIRE(run);
                REQUIRE(digest(*run) == hash);
                if (backend == FdtdBackend::metal) {
                    CHECK(profile.uploaded == r.steps * profile.peak_device);
                    CHECK(profile.downloaded > 0);
                }
#if defined(__aarch64__) && defined(__ARM_NEON)
                if (backend == FdtdBackend::planes) CHECK(profile.vector_pairs > 0);
#endif
            }
        }
    }
#ifdef KR_FDTD_METAL
    o.device_limit = 1;
    CHECK_FALSE(run_fdtd(m, r, o, profile));
    o.device_limit = UINT64_MAX;
    o.device_name = "unavailable GPU";
    CHECK_FALSE(run_fdtd(m, r, o, profile));
#endif
    o.backend = FdtdBackend::cuda;
    CHECK_FALSE(run_fdtd(m, r, o, profile));
    o.backend = FdtdBackend::reference;
    o.host_limit = 30000;
    CHECK_FALSE(run_fdtd(m, r, o, profile));
    materials.dielectric_band->high_hz = 1e15;
    CHECK_THROWS_AS(solve_fdtd_materials(m, r, materials), std::invalid_argument);
}

TEST_CASE("A passive broadband two-port has reciprocal transmission", "[material][native]") {
    auto m = plates(8);
    auto p = feed();
    p.load = {};
    auto far = p;
    far.direction = FdtdDirection::negative_x;
    far.plane = 8;
    auto network = solve_fdtd_multiport(m, pulse(6000), {{p, 1}, {far, 1}}, 1e-6);
    for (const auto& bin : network.bins) {
        CHECK(check_fdtd_scattering(bin).sigma_max <= 1);
        CHECK(std::abs(bin.s[0][1] - bin.s[1][0]) < 1e-10);
        CHECK(std::norm(bin.s[0][0]) + std::norm(bin.s[1][0]) < 1);
    }
}
} // namespace
