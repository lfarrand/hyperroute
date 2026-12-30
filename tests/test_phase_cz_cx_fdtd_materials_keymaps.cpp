// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_materials.hpp"
#include "kr/keymap_presets.hpp"
#include "kr/input_sha256.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <iostream>
#include <numbers>

namespace {
using namespace kr;
TEST_CASE("Every preset leaf can be executed and replayed without ambiguity", "[keymap]") {
    for (auto preset : {KeymapPreset::HyperRouteDefault, KeymapPreset::KiCad10, KeymapPreset::TwoKeyChordEda,
                        KeymapPreset::CommandAliasEda}) {
        Keymap map(preset, 4), replay = map;
        Keymap mac(preset, 4, true);
        CHECK(mac.press("Cmd+K", 0).command_id == "palette");
        CHECK(map.press("Ctrl+K", 0).command_id == "palette");
        std::uint64_t tick = 0;
        for (auto& [id, keys] : map.bindings()) {
            REQUIRE_FALSE(keys.empty());
            for (auto& k : keys) {
                auto a = map.press(k, ++tick);
                REQUIRE(a == replay.press(k, tick));
                REQUIRE(a.consumed);
                if (&k == &keys.back())
                    REQUIRE(a.command_id == id);
                else {
                    REQUIRE(a.command_id.empty());
                    REQUIRE_FALSE(map.hints(tick).empty());
                }
            }
            for (auto& k : keys) REQUIRE_FALSE(map.press(k, ++tick, true).consumed);
        }
        CHECK(map.press("Ctrl+Alt+K", 10).consumed);
        CHECK(map.hints(13).size() == 2);
        CHECK(map.hints(14).empty());
        CHECK_FALSE(map.press("Esc", 15).consumed);
        map.press("Ctrl+Alt+K", 16);
        CHECK(map.press("Esc", 17).consumed);
        map.press("Ctrl+Alt+K", 18);
        CHECK_FALSE(map.press("S", 19, true).consumed);
        CHECK(map.hints(19).empty());
        CHECK_FALSE(map.press("?", 21).consumed);
        map.press("Ctrl+Alt+K", 22);
        CHECK(map.hints(20).empty());
        map.select(KeymapPreset::TwoKeyChordEda);
        map.press("p", 23);
        CHECK(map.hints(23) == std::vector<ChordHint>{{"P", "part", "Place part", "Place"},
                                                      {"T", "route", "Place track", "Route"},
                                                      {"V", "via", "Place via", "Route"}});
        CHECK(map.press("T", 24).command_id == "route");
    }
}

TEST_CASE("Override imports are canonical, conflict checked and atomic", "[keymap]") {
    Keymap m;
    CHECK_THROWS(Keymap(KeymapPreset::KiCad10, 0));
    m.import_json(R"({"via":[],"route":["Shift+Cmd+Alt+r","X"]})");
    auto saved = m.export_json();
    CHECK(saved == R"({"route":["Cmd+Alt+Shift+R","X"],"via":[]})");
    m.import_json(saved);
    CHECK(m.export_json() == saved);
    CHECK(m.press("Alt+Cmd+Shift+R", 0).consumed);
    CHECK(m.press("X", 1).command_id == "route");
    for (auto bad : {"[", R"({"via":4})", R"({"via":[],"via":[]})", R"({"new":[]})", R"({"route":["Esc"]})",
                     R"({"route":[1]})", R"({"via":["Foo+X"]})", R"({"via":["Cmd+Cmd+P"]})", R"({"via":["R"]})",
                     R"({"via":["R","P"]})", R"({"route":["V","X"]})", R"({"route":["X"],"move":["x"]})"}) {
        CHECK_THROWS_AS(m.import_json(bad), std::invalid_argument);
        CHECK(m.export_json() == saved);
    }
    m.select(KeymapPreset::CommandAliasEda);
    for (char ch : std::string("rout")) CHECK(m.press({&ch, 1}, 2).consumed);
    CHECK(m.press("e", 3).command_id == "route");
}
} // namespace

namespace {
constexpr double pi = std::numbers::pi, speed = 299792458., z0 = speed * 1.25663706212e-6;
using C = std::complex<double>;
FieldMesh line(std::size_t nx, double dx, double height, std::size_t ny = 1, std::size_t nz = 1) {
    FieldMesh m;
    m.pass = true;
    m.conductors = {"signal", "return"};
    for (std::size_t i = 0; i <= nx; ++i) m.x.push_back(i * dx);
    for (std::size_t i = 0; i <= ny; ++i) m.y.push_back(i * height);
    for (std::size_t i = 0; i <= nz; ++i) m.z.push_back(i * height);
    for (std::size_t i = 0; i < nx; ++i)
        for (std::size_t j = 0; j < ny; ++j) {
            m.copper.push_back({i, j, 0, 0, false});
            m.copper.push_back({i, j, nz, 1, false});
        }
    return m;
}
FdtdRequest duration(std::size_t n) {
    FdtdRequest r;
    r.steps = r.step_limit = n;
    r.magnetic_symmetry = {true, true, false};
    return r;
}
FdtdPort gap() {
    return {{0, 0},
            {1, 1},
            FdtdDirection::positive_x,
            0,
            {0, 1},
            50,
            {50},
            {8e9, 24e9, FdtdLoss::debye},
            {10e9, 16e9, 22e9}};
}
FdtdMaterials scene(std::size_t nx, std::size_t ny, std::size_t nz) {
    FdtdMaterials m;
    m.regions.push_back({{1, 0, 0},
                         {nx, ny, nz},
                         {1.4, {{0.35, 12e-12}}, {{0.2, 2e11, 6e10}}},
                         15000,
                         fit_djordjevic_sarkar(3.6, 0.04, 10e9, 3e9, 40e9)});
    FdtdCopper cu;
    cu.roughness = FdtdRoughness::HuraySnowball;
    cu.snowballs = {{1e-6, 1.5}};
    m.surfaces[0] = m.surfaces[1] = fit_fdtd_surface(cu, 3e9, 40e9, 8);
    return m;
}
std::string bytes(const FdtdResult& r) {
    std::string data(reinterpret_cast<const char*>(r.fields.data()), r.fields.size() * sizeof(r.fields.front()));
    for (auto& t : r.traces) data.append(reinterpret_cast<const char*>(t.data()), t.size() * sizeof(double));
    return data;
}

TEST_CASE("Dispersive 3D fields and port phasors agree across backends", "[material][parity]") {
    auto mesh = line(5, 500, 400, 3, 2);
    mesh.x[2] = 950;
    auto request = duration(100);
    request.cpml[0] = 1;
    request.magnetic_symmetry[0] = false;
    request.initial = {{{2, 1, 0, FdtdSite::Ez}, 1}, {{3, 1, 1, FdtdSite::Hx}, 0.002}};
    request.probes = {{3, 2, 1, FdtdSite::Hy}, {3, 1, 1, FdtdSite::Ex}};
    auto m = scene(5, 3, 2);
    auto ref = solve_fdtd_materials(mesh, request, m);
    REQUIRE(ref.run.complete);
    REQUIRE(ref.budget.dielectric_j > 0);
    REQUIRE(ref.budget.magnetic_j > 0);
    REQUIRE(ref.budget.conductor_j > 0);
    REQUIRE(ref.budget.conductor_w > 0);
    auto pm = scene(2, 1, 1);
    auto port_mesh = line(2, 450, 500);
    auto port_request = duration(2400);
    FdtdMaterialBudget losses;
    auto port = solve_fdtd_material_port(port_mesh, port_request, gap(), pm, &losses);
    REQUIRE(losses.spectrum.size() == port.bins.size());
    for (std::size_t j = 0; j < port.bins.size(); ++j) {
        auto& bin = port.bins[j];
        auto power = losses.spectrum[j];
        REQUIRE(power.conductor_w > 0);
        REQUIRE(power.dielectric_w > 0);
        REQUIRE(power.magnetic_w > 0);
        double load = std::norm(bin.voltage) / 100;
        double balance = (load + power.conductor_w + power.dielectric_w + power.magnetic_w) / bin.accepted_w - 1;
        CAPTURE(balance);
        CHECK(std::abs(balance) < 1e-5);
    }
    CAPTURE(port.peak_j, port.residual_j);
    REQUIRE(port.converged);
    std::vector<FdtdBackend> modes{FdtdBackend::planes};
#ifdef KR_FDTD_METAL
    modes.insert(modes.end(), 5, FdtdBackend::metal);
#endif
    std::string digest;
    for (auto mode : modes) {
        m.backend = pm.backend = mode;
        auto output = solve_fdtd_materials(mesh, request, m);
        if (mode == FdtdBackend::metal) REQUIRE(output.budget.metal_steps == request.steps);
#if defined(__aarch64__) && defined(__ARM_NEON)
        if (mode == FdtdBackend::planes) REQUIRE(output.budget.vector_pairs > 0);
#endif
        REQUIRE(bytes(output.run) == bytes(ref.run));
        REQUIRE(output.budget.conductor_j == ref.budget.conductor_j);
        auto measured = solve_fdtd_material_port(port_mesh, port_request, gap(), pm);
        REQUIRE(measured.converged);
        std::string data = bytes(output.run);
        for (std::size_t i = 0; i < port.bins.size(); ++i) {
            auto& bin = measured.bins[i];
            REQUIRE(bin.s11);
            REQUIRE(std::abs(*bin.s11) <= 1);
            REQUIRE(port.bins[i].s11);
            REQUIRE(std::memcmp(&*bin.s11, &*port.bins[i].s11, sizeof(C)) == 0);
            data.append(reinterpret_cast<const char*>(&*bin.s11), sizeof(C));
        }
        auto hash = input_sha256(data);
        if (digest.empty()) digest = hash;
        REQUIRE(hash == digest);
        std::cout << "parity " << (output.budget.device.empty() ? "planes" : output.budget.device) << " " << hash
                  << '\n';
    }
}
} // namespace

namespace {
constexpr double low = 1e8, high = 40e9, anchor = 2e9;
constexpr std::array models{FdtdRoughness::Smooth, FdtdRoughness::HammerstadJensen, FdtdRoughness::Groisse,
                            FdtdRoughness::HuraySnowball};
FdtdCopper copper(FdtdRoughness model) {
    FdtdCopper cu;
    cu.roughness = model;
    cu.rms_m = 0.8e-6;
    cu.snowballs = {{1.2e-6, 1.1}, {0.3e-6, 0.25}};
    return cu;
}

// Independent dispersion integral for the unplated fixture. Integrate the
// full resistance, subtracting R(f) at the singularity. With f' = f*t^2
// and t = y/(1-y), even the skin-effect tail is finite at y = 1.
double reference_x(const FdtdCopper& cu, double f) {
    auto resistance = [&](double hz) {
        double depth = 1 / std::sqrt(pi * hz * (z0 / speed) * cu.foil.sigma_s_m);
        double k = 1;
        if (cu.roughness == FdtdRoughness::HammerstadJensen)
            k += 2 / pi * std::atan(1.4 * std::pow(cu.rms_m / depth, 2));
        if (cu.roughness == FdtdRoughness::Groisse) k += std::exp(-std::pow(depth / (2 * cu.rms_m), 1.6));
        if (cu.roughness == FdtdRoughness::HuraySnowball)
            for (auto ball : cu.snowballs) {
                double r = ball.radius_m / depth;
                k += 3 * ball.surface_ratio * r * r / (2 * r * r + 2 * r + 1);
            }
        return k * FdtdCopper{}.target(hz).real();
    };
    constexpr int n = 8192;
    double base = resistance(f), sum = 0;
    for (int i = 0; i < n; ++i) {
        double y = (i + 0.5) / n, t = y / (1 - y);
        sum += (resistance(f * t * t) - base) * 2 * t / ((t * t * t * t - 1) * (1 - y) * (1 - y));
    }
    return 2 * sum / (pi * n);
}

TEST_CASE("Copper dispersion follows the full loss spectrum across the fit band", "[material][fit]") {
    for (auto model : models) {
        auto cu = copper(model);
        for (double f : {low, anchor, high}) {
            CAPTURE(model, f);
            auto z = cu.target(f);
            CHECK(std::abs(z.imag() / reference_x(cu, f) - 1) < 1e-7);
            if (model != FdtdRoughness::Smooth) CHECK(z.imag() > z.real());
        }
    }
}

TEST_CASE("Internal inductance slows a standing TEM mode between parallel plates", "[material][phase]") {
    // Fix beta = pi / length with magnetic end walls and measure omega
    // directly from the field. A PEC run cancels the grid's own dispersion.
    constexpr unsigned nx = 24, ny = 3, nz = 2;
    constexpr double f = 10e9, pitch = speed / (2 * nx * f), height = nz * pitch;
    auto mesh = line(nx, pitch * 1e6, pitch * 1e6, ny, nz);
    auto request = duration(2400);
    request.dt = 1 / (96 * f);
    for (unsigned i = 0; i <= nx; ++i)
        for (unsigned j = 0; j <= ny; ++j)
            for (unsigned k = 0; k < nz; ++k)
                request.initial.push_back({{i, j, k, FdtdSite::Ez}, std::cos(pi * i / nx)});
    request.probes = {{3, 1, 1, FdtdSite::Ez}};
    auto velocity = [&](const FdtdSurface& sheet) {
        FdtdMaterials m;
        m.surfaces = {{0, sheet}, {1, sheet}};
        auto result = solve_fdtd_materials(mesh, request, m);
        REQUIRE(result.run.complete);
        const auto& trace = result.run.traces.front();
        std::vector<double> crossings;
        for (std::size_t i = 480; i + 1 < trace.size(); ++i)
            if (trace[i] < 0 && trace[i + 1] >= 0) crossings.push_back(i - trace[i] / (trace[i + 1] - trace[i]));
        REQUIRE(crossings.size() >= 18);
        double period = request.dt * (crossings.back() - crossings.front()) / (crossings.size() - 1);
        return 2 * nx * pitch / period;
    };
    double pec = velocity({});
    for (auto model : models) {
        auto cu = copper(model);
        auto fit = fit_fdtd_surface(cu, low, high);
        double shift = velocity(fit) / pec - 1;
        // Two plates add 2*X/omega to the inductance per square, giving
        // a first-order fractional velocity shift of -X/(omega*mu*h).
        double expected = -cu.target(f).imag() / (2 * pi * f * (z0 / speed) * height);
        std::cout << "model " << int(model) << " dv/v " << shift << " theory " << expected << '\n';
        CHECK(shift < 0);
        CHECK(std::abs(shift / expected - 1) < 0.02);
    }
}

TEST_CASE("Copper fits are positive real and strictly order rough and smooth loss", "[material][fit]") {
    for (auto model : models) {
        auto cu = copper(model);
        auto fit = fit_fdtd_surface(cu, low, high);
        double worst = 0, phase = 0, decay_error = 0;
        CHECK(fit.dc == 1 / (cu.foil.sigma_s_m * cu.foil.thickness_m));
        CHECK(fit.inductance_h >= 0);
        for (auto p : fit.branches) {
            CHECK(p.delta >= 0);
            CHECK(p.tau_s > 0);
        }
        for (int i = 0; i <= 4096; ++i) {
            double f = low * std::pow(high / low, i / 4096.);
            auto target = cu.target(f), actual = fit.at(f);
            auto smooth = std::sqrt(pi * f * (z0 / speed) / cu.foil.sigma_s_m);
            if (model == FdtdRoughness::Smooth) {
                CHECK(std::abs(target.real() / smooth - 1) < 0.0001);
                CHECK(std::abs(target.imag() / smooth - 1) < 0.0001);
                CHECK(std::abs(actual.real() / smooth - 1) < 0.01);
                CHECK(std::abs(actual.imag() / smooth - 1) < 0.01);
            }
            if (model == FdtdRoughness::HuraySnowball) CHECK(actual.real() > smooth);
            CHECK(std::abs((z0 - actual) / (z0 + actual)) <= 1);
            worst = std::max(worst, std::abs(actual.real() / target.real() - 1));
            phase = std::max(phase, std::abs(actual.imag() / target.imag() - 1));
        }
        // Check the sheet in isolation so other losses cannot mask gain.
        auto passive = duration(10000);
        passive.initial = {{{1, 0, 0, FdtdSite::Ez}, 1}, {{1, 1, 0, FdtdSite::Ez}, 1}};
        FdtdMaterials isolated;
        isolated.surfaces = {{0, fit}, {1, fit}};
        auto ring = solve_fdtd_materials(line(2, 500, 500), passive, isolated);
        REQUIRE(ring.run.steps == 10000);
        const auto& history = ring.run.energy;
        double start = history.front().joules;
        double gain = 0;
        for (std::size_t j = 1; j < history.size(); ++j)
            gain = std::max(gain, (history[j].joules - history[j - 1].joules) / start);
        CHECK(gain == 0);
        CHECK(history.back().joules < start);
        CHECK(std::abs((history.back().joules + ring.budget.conductor_j) / start - 1) < 1e-11);
        // TEM standing mode between two impedance sheets. Infer attenuation
        // from the change of total energy over a whole number of cycles.
        for (double f : {low, 1e9, 10e9, high}) {
            constexpr unsigned n = 12;
            double pitch = speed / (2 * n * f), height = 2 * pitch;
            auto mesh = line(n, pitch * 1e6, height * 1e6);
            FdtdMaterials m;
            m.surfaces = {{0, fit}, {1, fit}};
            auto request = duration(1600);
            request.dt = 1 / (40 * f);
            for (unsigned i = 0; i <= n; ++i)
                for (unsigned j : {0, 1})
                    request.initial.push_back({{i, j, 0, FdtdSite::Ez}, std::cos(pi * i / n)});
            auto r = solve_fdtd_materials(mesh, request, m);
            REQUIRE(r.run.complete);
            auto alpha =
                -std::log(r.run.energy.back().joules / r.run.energy[400].joules) / (2 * speed * request.dt * 1200);
            double theory = cu.target(f).real() / (z0 * height);
            decay_error = std::max(decay_error, std::abs(alpha / theory - 1));
        }
        std::cout << "model " << int(model) << " R " << worst << " X " << phase << " alpha " << decay_error
                  << " gain " << gain << '\n';
        CHECK(worst < 0.01);
        CHECK(phase < (model == FdtdRoughness::Smooth ? 0.01 : 0.05));
        CHECK(decay_error < 0.01);
    }
    FdtdCopper plated;
    plated.plating = {{1.4e7, 5e-6, 4}, {4.1e7, 0.1e-6, 1}};
    CHECK(plated.target(anchor).real() > FdtdCopper{}.target(anchor).real());
}
} // namespace

namespace {
TEST_CASE("A lossless sheet inductor stores seed energy without dissipating it", "[material][energy]") {
    auto mesh = line(2, 500, 500);
    auto request = duration(100);
    request.initial = {{{1, 0, 0, FdtdSite::Hy}, 1}};
    auto pec = solve_fdtd_cpu(mesh, request);
    FdtdMaterials m;
    constexpr double inductance = 1e-10;
    m.surfaces[0].inductance_h = inductance;
    auto result = solve_fdtd_materials(mesh, request, m);
    REQUIRE(result.run.complete);
    // The boundary Hy dual cell covers half of one sheet square.
    double stored = 0.5 * inductance * (500e-6 * 500e-6 / 2);
    double initial = result.run.energy.front().joules;
    CHECK(std::abs((initial - pec.energy.front().joules) / stored - 1) < 1e-12);
    CHECK(std::abs(result.run.energy.back().joules / initial - 1) < 1e-12);
    CHECK(result.budget.internal_j > 0);
    CHECK(result.budget.conductor_j == 0);
}

TEST_CASE("Magnetic and dielectric media separately dissipate without gain", "[material][energy]") {
    auto mesh = line(2, 500, 500);
    auto request = duration(10000);
    // Excite the odd TEM mode. A uniform DC component retains energy
    // after decay and makes the final differences roundoff dominated.
    for (unsigned j : {0, 1}) {
        request.initial.push_back({{0, j, 0, FdtdSite::Ez}, 1});
        request.initial.push_back({{2, j, 0, FdtdSite::Ez}, -1});
    }
    for (bool magnetic : {true, false}) {
        auto m = scene(2, 1, 1);
        m.surfaces.clear();
        auto& region = m.regions.front();
        region.first = {0, 0, 0};
        region.magnetic_conductivity = 0;
        if (magnetic)
            region.electric.reset();
        else
            region.magnetic = {};
        auto result = solve_fdtd_materials(mesh, request, m);
        REQUIRE(result.run.steps == 10000);
        const auto& history = result.run.energy;
        double initial = history.front().joules, gain = 0;
        for (std::size_t i = 1; i < history.size(); ++i)
            gain = std::max(gain, (history[i].joules - history[i - 1].joules) / initial);
        std::cout << (magnetic ? "magnetic" : "DS") << " 10000 steps gain " << gain << '\n';
        CHECK(gain == 0);
        double loss = magnetic ? result.budget.magnetic_j : result.budget.dielectric_j;
        CHECK(loss > 0);
        CHECK(std::abs((history.back().joules + loss) / initial - 1) < 1e-11);
    }
}

TEST_CASE("Closed Yee energy includes reversible branch storage and irreversible heat", "[material][energy]") {
    auto mesh = line(3, 500, 400, 2, 2);
    auto m = scene(3, 2, 2);
    auto request = duration(10000);
    request.initial = {{{2, 1, 0, FdtdSite::Ez}, 1}, {{1, 1, 1, FdtdSite::Hy}, 0.001}};
    auto r = solve_fdtd_materials(mesh, request, m);
    REQUIRE(r.run.steps == 10000);
    auto& energy = r.run.energy;
    double initial = energy.front().joules;
    double previous = initial, max_gain = 0;
    for (auto sample : energy) {
        REQUIRE(std::isfinite(sample.joules));
        REQUIRE(sample.joules >= 0);
        max_gain = std::max(max_gain, (sample.joules - previous) / initial);
        previous = sample.joules;
    }
    auto& b = r.budget;
    REQUIRE(b.conductor_j > 0);
    REQUIRE(b.dielectric_j > 0);
    REQUIRE(b.magnetic_j > 0);
    double closure = (previous + b.conductor_j + b.dielectric_j + b.magnetic_j) / initial - 1;
    std::cout << "10000 steps peak gain " << max_gain << " energy balance " << closure << '\n';
    CHECK(max_gain == 0);
    CHECK(std::abs(closure) < 1e-11);
}

TEST_CASE("Wideband dielectric follows the continuous logarithmic spectrum", "[material][dielectric]") {
    constexpr double er = 4.2, loss = 0.018;
    auto integral = [](double f) { return std::log(C(high, f) / C(low, f)); };
    double weight = -loss * er / integral(anchor).imag();
    auto fit = fit_djordjevic_sarkar(er, loss, anchor, low, high);
    double worst_er = 0, worst_tan = 0;
    for (unsigned i = 0; i <= 120; ++i) {
        double f = low * std::pow(high / low, i / 120.);
        C exact = er + weight * (integral(f) - integral(anchor).real()), v = fit.at(f);
        worst_er = std::max(worst_er, std::abs(v.real() / exact.real() - 1));
        worst_tan = std::max(worst_tan, std::abs(v.imag() * exact.real() / (v.real() * exact.imag()) - 1));
        CHECK(v.imag() < 0);
        CHECK(v.real() >= 1);
    }
    std::cout << "DS real " << worst_er << " tan " << worst_tan << '\n';
    CHECK(worst_er < 0.001);
    CHECK(worst_tan < 0.02);
    for (unsigned n = 4; n <= 8; ++n) {
        auto model = fit_djordjevic_sarkar(er, loss, anchor, low, high, n);
        CHECK(std::abs(model.at(anchor) - C(er, -loss * er)) < 1e-13);
        CHECK(model.debye.size() == n);
    }
    auto mesh = line(100, 100, 10000);
    auto r = duration(200);
    r.dt = 0.9998 * 100e-6 / speed;
    r.initial = {{{0, 0, 0, FdtdSite::Ez}, 1}, {{0, 1, 0, FdtdSite::Ez}, 1}};
    r.probes = {{60, 0, 0, FdtdSite::Ez}};
    FdtdMaterials m;
    m.regions.push_back({{0, 0, 0}, {100, 1, 1}, {}, 0, fit});
    auto run = solve_fdtd_materials(mesh, r, m).run;
    double before = 0, peak = 0;
    for (std::size_t i = 0; i <= r.steps; ++i) {
        double amplitude = std::abs(run.traces[0][i]);
        if (i * r.dt < 60 * 100e-6 / speed) before = std::max(before, amplitude);
        peak = std::max(peak, amplitude);
    }
    std::cout << "dielectric before vacuum arrival " << before << " peak " << peak << '\n';
    // Exact stencil support, and a separate bound up to the physical
    // vacuum arrival. Do not clip small pre-arrival samples.
    CHECK(std::all_of(run.traces[0].begin(), run.traces[0].begin() + 60, [](double v) { return v == 0; }));
    CHECK(before < 1e-30);
    CHECK(peak > 0.01);
}

TEST_CASE("Normal incidence on a magnetic slab gives Fresnel amplitudes and delay", "[material][slab]") {
    auto mesh = line(520, 100, 1000);
    auto request = duration(430);
    request.dt = 0.9 * 100e-6 / speed;
    // A Gaussian electric seed splits into two equal waves. The reflected
    // wave from the slab reaches the upstream probe before either end echo.
    for (unsigned i = 0; i <= 520; ++i)
        for (unsigned j : {0, 1})
            request.initial.push_back(
                {{i, j, 0, FdtdSite::Ez}, 2 * std::exp(-std::pow((double(i) - 160) / 18, 2))});
    request.probes = {{230, 0, 0, FdtdSite::Ez}, {330, 0, 0, FdtdSite::Ez}, {380, 0, 0, FdtdSite::Ez}};
    FdtdMaterials m;
    m.regions.push_back({{280, 0, 0}, {520, 1, 1}, {4}});
    auto run = solve_fdtd_materials(mesh, request, m).run;
    auto maximum = [&](int j, int a, int b) {
        auto& v = run.traces[j];
        auto it = std::max_element(v.begin() + a, v.begin() + b);
        return std::pair{*it, it - v.begin()};
    };
    auto reflection = maximum(0, 140, 240).first;
    auto [transmission, start] = maximum(1, 190, 300);
    auto end = maximum(2, 300, 420).second;
    double ratio = 50 * 100e-6 / ((end - start) * request.dt * speed);
    std::cout << "slab R " << reflection << " T " << transmission << " v/c " << ratio << '\n';
    CHECK(std::abs(reflection - 1. / 3) < 0.005);
    CHECK(std::abs(transmission - 4. / 3) < 0.005);
    CHECK(std::abs(ratio - 0.5) < 0.01);
}

TEST_CASE("Legacy PEC and both port modes preserve original bytes", "[material][legacy]") {
    auto mesh = line(2, 450, 500);
    auto r = duration(2400);
    FdtdMaterials m;
    m.surfaces[0] = {};
    m.regions.push_back({{0, 0, 0}, {2, 1, 1}});
    mesh.layers.push_back({"core", "fixture", 0, 500, 2, 0.03});
    for (auto loss : {FdtdLoss::conductivity, FdtdLoss::debye}) {
        auto p = gap();
        p.band.model = loss;
        std::string a, b;
        r.observe = [&](const FdtdResult& step) { a += bytes(step); };
        auto old = solve_fdtd_port(mesh, r, p);
        r.observe = [&](const FdtdResult& step) { b += bytes(step); };
        auto current = solve_fdtd_material_port(mesh, r, p, m);
        REQUIRE(old.converged);
        REQUIRE(current.json() == old.json());
        REQUIRE(a == b);
    }
    r.observe = {};
    r.initial = {{{1, 0, 0, FdtdSite::Ez}, 1}};
    r.probes = {{1, 0, 0, FdtdSite::Ez}};
    auto old = solve_fdtd_cpu(mesh, r);
    auto now = solve_fdtd_materials(mesh, r, m);
    REQUIRE(bytes(now.run) == bytes(old));
    REQUIRE(now.run.energy.size() == old.energy.size());
    for (std::size_t i = 0; i < old.energy.size(); ++i) REQUIRE(now.run.energy[i].joules == old.energy[i].joules);
}
} // namespace

namespace {
TEST_CASE("Regions replace cell permittivity and seed energy before the first step", "[material]") {
    auto mesh = line(3, 500, 500);
    mesh.x[2] = 1300;
    mesh.outlines = {{{-1, -1}, {1600, -1}, {1600, 600}, {-1, 600}}};
    mesh.layers = {{"substrate", "fixture", 0, 500, 4, 0}};
    mesh.bodies = {{"body", "fixture", {0, 0, 400, 500}, 0, 500, 5}};
    auto r = duration(20);
    r.initial = {{{1, 0, 0, FdtdSite::Ez}, 1}};
    auto result = solve_fdtd_cpu(mesh, r);
    auto initial = result.energy[0].joules;
    FdtdMaterials material;
    material.regions = {{{0, 0, 0}, {1, 1, 1}, {}, 0, FdtdMedium{2}},
                        {{1, 0, 0}, {3, 1, 1}, {}, 0, FdtdMedium{2}}};
    r.energy_limit_j = 0.6 * initial;
    auto corrected = solve_fdtd_materials(mesh, r, material).run;
    CHECK(corrected.complete);
    CHECK(std::abs(corrected.energy.front().joules / initial - 2. * 1300 / (5 * 500 + 4 * 800)) < 1e-12);
    r.initial = {{{1, 0, 0, FdtdSite::Hx}, 1}};
    material.regions[0].magnetic.infinity = 4;
    initial = solve_fdtd_cpu(mesh, r).energy[0].joules;
    r.energy_limit_j = 1.5 * initial;
    auto stopped = solve_fdtd_materials(mesh, r, material).run;
    REQUIRE(stopped.stop == FdtdStop::energy_limit);
    REQUIRE(stopped.steps == 0);
    CHECK(std::abs(stopped.energy[0].joules / initial - (4. * 500 + 800) / 1300) < 1e-12);
    material.regions[0].end[0] = 2;
    CHECK_THROWS_AS(solve_fdtd_materials(mesh, r, material), std::invalid_argument);
}

TEST_CASE("Unphysical poles, time steps and double-counted drives are refused", "[material]") {
    auto mesh = line(2, 450, 500);
    auto request = duration(10);
    auto m = scene(2, 1, 1);
    auto r = solve_fdtd_materials(mesh, request, m);
    request.dt = std::nextafter(r.run.cfl, 1.);
    CHECK_THROWS_AS(solve_fdtd_materials(mesh, request, m), std::invalid_argument);
    request.dt = r.run.cfl;
    CHECK(solve_fdtd_materials(mesh, request, m).run.complete);
    mesh.layers = {{"core", "fixture", 0, 500, 2, 0.01}};
    CHECK_THROWS_AS(solve_fdtd_material_port(mesh, request, gap(), m), std::invalid_argument);
    mesh.layers.clear();
    m.regions.front().first[0] = 0;
    CHECK_THROWS_AS(solve_fdtd_material_port(mesh, request, gap(), m), std::invalid_argument);
    m.regions.front().magnetic_conductivity = -1;
    CHECK_THROWS_AS(solve_fdtd_materials(mesh, request, m), std::invalid_argument);
    CHECK_THROWS_AS(fit_djordjevic_sarkar(1, 0.1, anchor, low, high), std::invalid_argument);
    CHECK_THROWS_AS(fit_djordjevic_sarkar(4, 0.1, anchor, low, high, 9), std::invalid_argument);
    CHECK(fit_djordjevic_sarkar(4, 0, anchor, low, high).debye.empty());
    CHECK_THROWS_AS(fit_fdtd_surface({}, high, low), std::invalid_argument);
    FdtdSurface sheet;
    sheet.inductance_h = -1e-12;
    CHECK_THROWS_AS(sheet.at(anchor), std::invalid_argument);
    FdtdCopper foil;
    foil.foil.sigma_s_m = 0;
    CHECK_THROWS_AS(foil.target(anchor), std::invalid_argument);
    foil.foil = {};
    foil.roughness = FdtdRoughness::HuraySnowball;
    foil.snowballs = {{0, 1}};
    CHECK_THROWS_AS(foil.target(anchor), std::invalid_argument);
    FdtdMedium invalid{2, {{-1, 0}}};
    CHECK_THROWS_AS(invalid.at(anchor), std::invalid_argument);
    invalid = {2, {}, {{1, 1, 0}}};
    CHECK_THROWS_AS(invalid.at(anchor), std::invalid_argument);
    FdtdMaterials unsupported;
    unsupported.backend = FdtdBackend::vulkan;
    CHECK_THROWS_AS(solve_fdtd_materials(mesh, request, unsupported), std::invalid_argument);
#ifndef KR_FDTD_METAL
    unsupported.backend = FdtdBackend::metal;
    CHECK_THROWS_AS(solve_fdtd_materials(mesh, request, unsupported), std::invalid_argument);
#endif
}
} // namespace

namespace {
TEST_CASE("Exposed link sidewalls damp tangential H and duplicate faces count once", "[material]") {
    auto mesh = line(4, 400, 400, 3, 3);
    mesh.copper = {{1, 1, 1, 0, true}, {1, 1, 2, 0, false}};
    auto r = duration(1);
    r.initial = {{{0, 1, 1, FdtdSite::Hz}, 0.001}};
    FdtdMaterials m;
    m.surfaces[0] = {0.04};
    auto run = solve_fdtd_materials(mesh, r, m);
    // Hz at the lower end of the link samples half its height.
    double area = 0.5 * std::pow(400e-6, 2);
    double mid = (run.run.fields[5 + 20][FdtdSite::Hz] + 0.001) / 2;
    double heat = 0.04 * area * mid * mid * run.run.dt;
    REQUIRE(heat > 0);
    REQUIRE(std::abs(run.budget.conductor_j / heat - 1) < 1e-12);
    mesh.copper.push_back(mesh.copper.front());
    CHECK(solve_fdtd_materials(mesh, r, m).budget.conductor_j == run.budget.conductor_j);
}

TEST_CASE("Kramers-Kronig reconstruction from the loss spectrum", "[material]") {
    auto fit = fit_djordjevic_sarkar(4.2, 0.018, anchor, low, high);
    // Subtract the numerator at the singular point (principal value of
    // 1/(x^2-1) on the positive axis is zero). Integrate in log frequency.
    for (double f : {low, anchor, high}) {
        double integral = 0;
        constexpr double h = 0.02;
        auto reference = fit.at(f);
        for (int j = -1500; j < 1500; ++j) {
            double x = std::exp((j + 0.5) * h);
            integral += h * x * (reference.imag() - x * fit.at(f * x).imag()) / (x * x - 1);
        }
        CHECK(std::abs(fit.infinity + 2 * integral / pi - reference.real()) < 1e-10);
    }
}
} // namespace
