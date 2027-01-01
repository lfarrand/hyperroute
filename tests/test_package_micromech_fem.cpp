// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/package_micromech_fem.hpp"
#include "kr/board_reliability_mech.hpp"
#include "kr/multiphysics_materials.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace {
using namespace kr::fem;
using Catch::Approx;

kr::MaterialProperty scalar(const char* unit, double v) {
    return {unit, {}, {}, {v}};
}
kr::MultiphysicsMaterial coupon(double e = 1.2e9, double nu = .2, double alpha = 0) {
    return {"cured",
            "Analytical coupon",
            "AGPL-3.0-or-later",
            {{"E", scalar("Pa", e)}, {"nu", scalar("1", nu)}, {"CTE", scalar("1/K", alpha)}}};
}
Material law(const kr::MultiphysicsMaterial& a, Symmetry symmetry = Symmetry::isotropic) {
    Material mat;
    mat.record = kr::select_material(a, {{}, {}, "cured", true});
    mat.symmetry = symmetry;
    return mat;
}
Stage cool(double start = 20, double end = 20) {
    Stage s;
    s.activation_c = start;
    s.temperature_c = end;
    return s;
}
Model patch(Material mat, double start = 20, double end = 20) {
    auto m = free_strip(stack(2, {{1, 0}}, 2, 1), {mat}, {cool(start, end)}).model;
    m.mesh.mode = Mode::plane_strain;
    auto& fixed = m.stages.front().fixed;
    fixed.clear();
    for (size_t i = 0; i < m.mesh.points.size(); ++i) {
        fixed.push_back({i, 0, 0});
        fixed.push_back({i, 1, 0});
    }
    return m;
}
Report run(const Model& m, unsigned workers = 1) {
    auto report = solve(m, workers);
    INFO(report.unassessed);
    REQUIRE(report.unassessed.empty());
    REQUIRE(report.history.size() == m.stages.size());
    return report;
}
void refused(const Model& m, std::string_view why) {
    auto r = solve(m);
    CHECK(r.unassessed.find(why) != std::string::npos);
    CHECK(r.history.empty());
}
double error(double value, double reference) {
    return std::abs((value - reference) / reference);
}
double residual(const State& state) {
    double v = state.balance.free_residual_n;
    for (auto row : {state.balance.force_n, state.balance.moment_n_mm})
        for (double x : row)
            v = std::max(v, std::abs(x));
    return v;
}
} // namespace

TEST_CASE("942 integrates measured expansion across the glass transition", "[package942]") {
    auto a = coupon(1e9, 0);
    auto& p = a.properties;
    p["Tg"] = scalar("K", 350);
    p["CTE"] = {"1/K", {300, 350, 400}, {}, {1e-5, 2e-5, 6e-5}};
    p["E"] = {"Pa", {300, 400}, {}, {1e9, 2e9}};
    auto m = patch(law(a), 26.85, 126.85);
    auto s = run(m).history.front();
    CHECK(s.samples.front().stress[0] == Approx(-5.5));
    CHECK(probe(m, s, 0, {.5, .5, 0, 0}).stress[1] == Approx(-5.5));
    m.stages[0] = cool(126.85, 26.85);
    m.stages[0].fixed = patch(law(a)).stages[0].fixed;
    CHECK(run(m).history.front().samples.front().stress[0] == Approx(2.75));
    p["CTE"] = {"1/K", {300, 350, 400}, {}, {1. / 300, 1. / 350, 1. / 400}, 0, true};
    m = patch(law(a), 26.85, 126.85);
    CHECK(run(m).history.front().samples.front().stress[2] == Approx(-2000 * std::log(4. / 3)));
    p.erase("CTE");
    p["CTE_xy"] = scalar("1/K", 15e-6);
    p["CTE_z_below_Tg"] = scalar("1/K", 45e-6);
    p["CTE_z_above_Tg"] = scalar("1/K", 180e-6);
    m = patch(law(a), 126.85, 26.85);
    auto q = run(m).history.front().samples.front();
    CHECK(q.stress[0] == Approx(1.5));
    CHECK(q.stress[2] == Approx(11.25));
    CHECK(run(patch(law(a), 26.85, 76.85)).history.front().samples.front().stress[2] == Approx(-3.375));
    CHECK(run(patch(law(a), 76.85, 126.85)).history.front().samples.front().stress[2] == Approx(-18));
    p["CTE_z"] = scalar("1/K", 50e-6);
    m = patch(law(a), 26.85, 126.85);
    m.stages[0].nodal_c.assign(m.mesh.points.size(), 126.85);
    m.stages[0].swelling.assign(12, .001);
    CHECK(run(m).history.front().samples.front().stress[2] == Approx(-12));
}

TEST_CASE("942 rejects incomplete data before it returns any stage", "[package942]") {
    auto a = coupon();
    a.properties["E"] = {"Pa", {290, 310}, {}, {1e9, 2e9}};
    auto m = patch(law(a));
    m.stages.push_back(m.stages.front());
    m.stages.back().temperature_c = 40;
    refused(m, "out_of_measured_range");
    m.stages.back().nodal_c.assign(m.mesh.points.size(), 20);
    m.stages.back().nodal_c[0] = 37;
    refused(m, "out_of_measured_range");
    refused(patch(law(a), 40, 20), "out_of_measured_range");
    m = patch(law(a));
    m.stages.front().temperature_c = Stage::unset_c;
    refused(m, "missing temperature");
    m.stages.front().activation_c.reset();
    refused(m, "missing activation");
    m = patch(law(a));
    m.materials[0].record =
        std::make_shared<kr::MaterialSelection>(kr::MaterialSelection{a, {{}, {}, "plated", true}});
    refused(m, "process_form_mismatch");
    a.properties.erase("nu");
    refused(patch(law(a)), "property_absent");
    a = coupon();
    a.properties.erase("CTE");
    refused(patch(law(a)), "property_absent");
    a = coupon();
    a.properties["E"].unit = "MPa";
    refused(patch(law(a)), "unit_mismatch");
    m = patch(law(coupon()));
    m.mesh.points[1] = m.mesh.points[0];
    refused(m, "degenerate");
    m.mesh.cells[0].nodes[1] = m.mesh.cells[0].nodes[0];
    refused(m, "repeated");
    CHECK_FALSE(solve(m, 0).unassessed.empty());
    CHECK(std::string_view(Report::scope).find("fracture prediction or fatigue-life certification") !=
          std::string_view::npos);
}

TEST_CASE("942 resolves the orthotropic and coupled stiffness entries in Pa", "[package942]") {
    auto a = coupon();
    auto& p = a.properties;
    p.erase("CTE");
    p["CTE_x"] = scalar("1/K", 1e-5);
    p["CTE_y"] = scalar("1/K", 2e-5);
    p["CTE_z"] = scalar("1/K", 3e-5);
    Matrix c = orthotropic({1000, 1500, 3000}, {.12, .13, .14}, {400, 500, 600});
    c[0][3] = c[3][0] = 5;
    for (auto symmetry : {Symmetry::orthotropic, Symmetry::anisotropic}) {
        for (int i = 0; i < 6; ++i)
            for (int j = i; j < 6; ++j)
                if (symmetry == Symmetry::anisotropic || j < 3 || i == j)
                    p["C" + std::to_string(i + 1) + std::to_string(j + 1)] = scalar("Pa", c[i][j] * 1e6);
        auto s = run(patch(law(a, symmetry), 20, 120)).history.front().samples.front();
        CHECK(s.stress[0] == Approx(-.001 * (c[0][0] + 2 * c[0][1] + 3 * c[0][2])));
        CHECK(s.stress[3] == Approx(symmetry == Symmetry::anisotropic ? -.005 : 0));
    }
    p.erase("C56");
    refused(patch(law(a, Symmetry::anisotropic)), "property_absent");
    p["C11"] = scalar("Pa", -1);
    refused(patch(law(a, Symmetry::orthotropic)), "unsupported");
}

TEST_CASE("942 verifies both shear and proportional relaxation after two WLF holds", "[package942]") {
    auto a = coupon();
    auto& p = a.properties;
    p["Prony.g.1"] = scalar("1", .3);
    p["Prony.g.2"] = scalar("1", .2);
    p["Prony.tau.1"] = scalar("s", 2);
    p["Prony.tau.2"] = scalar("s", 8);
    p["WLF.C1"] = scalar("1", 2);
    p["WLF.C2"] = scalar("K", 10);
    p["WLF.Tref"] = scalar("K", 293.15);
    for (auto mode : {Relaxation::shear, Relaxation::proportional}) {
        auto m = patch(law(a), 20, 30);
        m.materials[0].relaxation = mode;
        auto& s = m.stages.front();
        for (auto& bc : s.fixed)
            if (!bc.axis)
                bc.value = .01 * m.mesh.points[bc.node][mode == Relaxation::shear ? 1 : 0];
        if (mode == Relaxation::proportional) {
            m.mesh.mode = Mode::plane_stress;
            for (auto& bc : s.fixed)
                if (bc.axis)
                    bc.value = -.002 * m.mesh.points[bc.node][1];
        }
        Stage hold = s;
        hold.hold_s = .1;
        m.stages.insert(m.stages.end(), 2, hold);
        auto r = run(m);
        double expected =
            (mode == Relaxation::shear ? 5 : 12) * (.5 + .3 * std::exp(-1.) + .2 * std::exp(-.25));
        double measured = r.history.back().samples.front().stress[mode == Relaxation::shear ? 3 : 0];
        CHECK(error(measured, expected) < .001);
        CHECK_THROWS_AS(probe(m, r.history.front(), 0, {1, 0, 0, 0}), std::invalid_argument);
    }
    refused(patch(law(a), 20, 10), "WLF range");
    p.erase("WLF.C2");
    refused(patch(law(a)), "property_absent");
}

TEST_CASE("942 checks the force and moment sums with a load at a support", "[package942]") {
    auto strip = free_strip(stack(4, {{1, 0}}, 8, 2), {law(coupon())}, {cool()});
    auto& m = strip.model;
    m.stages.front().loads = {{strip.middle, 1, -10}, {strip.right, 1, -3}, {strip.right, 0, 2}};
    auto s = run(m).history.front();
    CHECK(s.reaction[strip.right][1] == Approx(8));
    CHECK(s.reaction[strip.left][0] == Approx(-2));
    CHECK(s.reaction[strip.left][1] == Approx(5));
    CHECK(residual(s) < 1e-9);
}

TEST_CASE("942 checks Lame stresses in the outer wall of a compound cylinder", "[package942]") {
    for (bool quadratic : {false, true}) {
        auto m = via(1, 2, 3, 1, 32, 2, 0, law(coupon(1e9, 0)), law(coupon(2e9, 0)), 20, 20);
        if (quadratic)
            elevate(m.mesh);
        auto& s = m.stages.front();
        s.fixed.clear();
        for (size_t i = 0; i < m.mesh.points.size(); ++i) {
            auto [r, z, unused] = m.mesh.points[i];
            s.fixed.push_back({i, 1, 0});
            if (r == 1) {
                double w = quadratic ? (z == .25 || z == .75 ? 4. : 2.) / 12 : .5;
                s.loads.push_back({i, 0, std::numbers::pi * w * (z == 0 || z == 1 ? 1 : 2)});
            }
        }
        auto state = run(m).history.front();
        // Continuity of radial displacement at r=2 sets the interface pressure.
        double pressure = (4. / 3) / (10. / 3 + 13. / 5);
        double sr = 0, sh = 0, volume = 0;
        for (const auto& q : state.samples) {
            double r = q.position[0];
            if (r >= 2.25 && r <= 2.75 && q.position[1] >= .1 && q.position[1] <= .9) {
                sr += q.volume * pressure * .8 * (1 - 9 / (r * r));
                sh += q.volume * pressure * .8 * (1 + 9 / (r * r));
                volume += q.volume;
            }
        }
        auto result = ring(m, state, 2.25, 2.75, .1);
        REQUIRE(result);
        CHECK(error(result->radial_mpa, sr / volume) < (quadratic ? .001 : .01));
        CHECK(error(result->hoop_mpa, sh / volume) < (quadratic ? .001 : .01));
    }
}

TEST_CASE("942 compares offset stress and top pad motion for plated holes and TSVs", "[package942]") {
    for (double bore : {0., .3}) {
        auto cell = [&](int sectors) {
            auto m = via(bore, 1, 2, 2, 10, 12, sectors, law(coupon(110e9, .3, 17e-6)),
                         law(coupon(130e9, .25, 3e-6)), 150, 25, {{}, 1.5, .1});
            auto s = run(m).history.front();
            CHECK(residual(s) < 1e-9);
            CHECK_FALSE(ring(m, s, 1, 2, 0));
            CHECK_FALSE(ring(m, s, 1, 2, 1.1));
            auto v = ring(m, s, 1.1, 1.6, .4);
            REQUIRE(v);
            return *v;
        };
        auto axis = cell(0), solid = cell(64);
        CHECK(error(solid.radial_mpa, axis.radial_mpa) < .05);
        CHECK(error(solid.hoop_mpa, axis.hoop_mpa) < .05);
        CHECK(error(solid.axial_mpa, axis.axial_mpa) < .05);
        CHECK(error(solid.protrusion_mm, axis.protrusion_mm) < .05);
    }
}

TEST_CASE("942 imposes the pitch strain on a square periodic array", "[package942]") {
    auto a = law(coupon(100e9, .25, 1e-5));
    auto m = via(0, 1, 3, 2, 4, 4, 4, a, a, 20, 120, {.001, 1.5, .1});
    auto s = run(m).history.front();
    CHECK(residual(s) < 1e-9);
    for (size_t i = 0; i < s.displacement.size(); ++i)
        for (int j = 0; j < 3; ++j)
            REQUIRE(s.displacement[i][j] == Approx(.001 * m.mesh.points[i][j]).margin(1e-12));
    auto v = ring(m, s, 1.1, 1.8, .2);
    REQUIRE(v);
    CHECK(std::abs(v->hoop_mpa) < 1e-9);
    CHECK(v->protrusion_mm == Approx(.0001));
    CHECK_THROWS_AS(via(0, 1, 2, 2, 3, 3, 0, a, a, 20, 120, {.001, 3, .1}), std::invalid_argument);
}

TEST_CASE("942 compares simultaneous activation with the Item 671 laminate", "[package942]") {
    kr::MechBoard board;
    board.a_mm = 40;
    board.b_mm = 4;
    board.bare_mass_g = 1;
    board.mount = kr::MechMount::simply_supported_strip;
    board.reference_c = 150;
    board.reflow_c = 25;
    std::vector<Layer> layers{{1, 0}, {.125, 1}, {.375, 2}};
    std::vector<Material> laws;
    for (auto [thickness, index, birth] : layers) {
        double e = std::array{70., 5., 110.}[index];
        double alpha = std::array{4., 25., 17.}[index];
        board.layers.push_back({thickness, {e, 0, alpha, {}, {}, {}}});
        laws.push_back(law(coupon(e * 1e9, 0, alpha * 1e-6)));
    }
    auto reference = kr::BoardMechReliabilityScreener::screen(board, {}).warpage.curvature_per_m[0];
    auto mesh = stack(40, layers, 80, 2);
    elevate(mesh);
    auto strip = free_strip(mesh, laws, {cool(150, 25)});
    auto s = run(strip.model).history.front();
    double curvature = 8000 * bow(s, strip.left, strip.middle, strip.right) / (40 * 40);
    CHECK(error(curvature, reference) < .01);
}

TEST_CASE("942 retains the bent core at bond time and releases the fixture", "[package942]") {
    auto build = [](bool reverse) {
        size_t bottom = reverse ? 1 : 0, top = 1 - bottom;
        auto mesh = stack(
            20, {{.25, 2, bottom}, {.125, 1, bottom}, {1, 0}, {.125, 1, top}, {.25, 2, top}}, 40, 2);
        elevate(mesh);
        auto strip = free_strip(
            mesh, {law(coupon(70e9, 0, 4e-6)), law(coupon(5e9, 0, 25e-6)), law(coupon(110e9, 0, 17e-6))},
            {cool(150, 80), cool(80, 80), cool(80, 20), cool(20, 20)});
        auto& m = strip.model;
        // Use the same glass midplane for both fixtures and both readings.
        auto node = [&](double x) {
            auto it = std::find(mesh.points.begin(), mesh.points.end(), Vec{x, .875, 0});
            return static_cast<size_t>(it - mesh.points.begin());
        };
        strip.left = node(0);
        strip.middle = node(10);
        strip.right = node(20);
        for (auto& s : m.stages)
            s.fixed = {{strip.left, 0, 0}, {strip.left, 1, 0}, {strip.right, 1, 0}};
        m.stages[2].fixed.push_back({strip.middle, 1, 0});
        auto r = run(m);
        auto deflection = [&](size_t stage) {
            return bow(r.history[stage], strip.left, strip.middle, strip.right);
        };
        REQUIRE(std::abs(deflection(0)) > .001);
        CHECK(deflection(1) == Approx(deflection(0)).epsilon(1e-7));
        CHECK(std::abs(deflection(2)) < 1e-12);
        CHECK(std::abs(deflection(3)) > .001);
        m.stages[1].activation_c = 81;
        refused(m, "equilibrate");
        m.stages[1].activation_c.reset();
        refused(m, "missing activation");
        return deflection(3);
    };
    double forward = build(false), reverse = build(true);
    CHECK(forward * reverse < 0);
    CHECK(error(forward, -reverse) < .01);
}

namespace {
std::string bytes(const Report& report) {
    std::string result;
    auto append = [&](auto value) {
        result.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    for (const auto& s : report.history) {
        append(s.balance.force_n);
        append(s.balance.moment_n_mm);
        append(s.balance.free_residual_n);
        for (auto v : s.displacement)
            append(v);
        for (auto v : s.reaction)
            append(v);
        for (auto& q : s.samples) {
            append(q.position);
            append(q.stress);
            append(q.strain);
            append(q.volume);
            append(q.cell);
        }
    }
    return result;
}
} // namespace

TEST_CASE("942 reproduces the complete stage fields with one and four workers", "[package942]") {
    auto a = coupon(5e9, .25, 25e-6);
    a.properties["Prony.g.1"] = scalar("1", .3);
    a.properties["Prony.tau.1"] = scalar("s", 2);
    auto mesh = stack(8, {{1, 0}, {.125, 1}, {.25, 2}, {.125, 3, 1}}, 8, 1);
    auto strip = free_strip(mesh,
                            {law(coupon(70e9, .2, 4e-6)), law(a), law(coupon(110e9, .3, 17e-6)),
                             law(coupon(60e9, .2, 10e-6))},
                            {cool(150, 100), cool(100, 20)});
    strip.model.stages.back().hold_s = 2;
    auto expected = bytes(run(strip.model));
    for (int i = 0; i < 3; ++i) {
        CHECK((bytes(run(strip.model)) == expected));
        CHECK((bytes(run(strip.model, 4)) == expected));
    }
}

TEST_CASE("942 solves bump and die strips with a finite joint", "[package942]") {
    for (auto make : {bump, die_underfill}) {
        auto mesh = make(8, 4, {1, 0}, {.125, 1}, {.5, 2}, 16, 2);
        auto strip = free_strip(
            mesh,
            {law(coupon(20e9, .2, 17e-6)), law(coupon(5e9, .25, 25e-6)), law(coupon(130e9, .25, 3e-6))},
            {cool(150, 25)});
        auto s = run(strip.model).history.front();
        CHECK(std::abs(bow(s, strip.left, strip.middle, strip.right)) > .001);
        CHECK(residual(s) < 1e-9);
    }
    CHECK_THROWS_AS(free_strip(stack(3, {{1, 0}}, 3, 1), {}, {}), std::invalid_argument);
}

TEST_CASE("942 compares square arrays with circular cells at the same pitch strain", "[package942]") {
    for (double bore : {0., .3})
        for (double outer : {4., 6., 8.}) {
            CAPTURE(bore, outer);
            auto cell = [&](int sectors) {
                auto m = via(bore, 1, outer, 2, 24, 12, sectors, law(coupon(110e9, .3, 17e-6)),
                             law(coupon(130e9, .25, 3e-6)), 150, 25, {-375e-6, 1.5, .1});
                auto s = run(m).history.front();
                auto v = ring(m, s, 1.1, 1.45, .4);
                REQUIRE(v);
                return *v;
            };
            auto axis = cell(0), solid = cell(6);
            CHECK(error(solid.radial_mpa, axis.radial_mpa) < .05);
            CHECK(error(solid.hoop_mpa, axis.hoop_mpa) < .05);
            CHECK(error(solid.axial_mpa, axis.axial_mpa) < .05);
            CHECK(error(solid.protrusion_mm, axis.protrusion_mm) < .05);
        }
}

TEST_CASE("942 checks the element map at the corners and in the interior", "[package942]") {
    auto mesh = stack(2, {{1, 0}}, 2, 1);
    elevate(mesh);
    auto m = free_strip(mesh, {law(coupon())}, {cool()}).model;
    m.mesh.points[m.mesh.cells.front().nodes[3]] = {.1, 0, 0};
    refused(m, "folded");
    CHECK_FALSE(ring(m, {}, .1, 1, .1));
}

TEST_CASE("942 integrates each measured cure plane before mixing the strains", "[package942]") {
    auto a = coupon(1e9, 0);
    a.properties["CTE"] = {"1/K", {300, 400}, {}, {1. / 300, 1. / 400, .001, .001}, 0, true, {0, 1}};
    auto mat = law(a);
    refused(patch(mat, 26.85, 126.85), "missing_cure");
    mat.record = kr::select_material(a, {{}, {}, "cured", false, .5});
    auto s = run(patch(mat, 26.85, 126.85)).history.front();
    CHECK(s.samples.front().stress[0] == Approx(-500 * (std::log(4. / 3) + .1)));
}

TEST_CASE("942 scales the stored branch strain with the current modulus", "[package942]") {
    auto a = coupon();
    a.properties["E"] = {"Pa", {293.15, 303.15}, {}, {1.2e9, 2.4e9}};
    a.properties["Prony.g.1"] = scalar("1", .3);
    a.properties["Prony.tau.1"] = scalar("s", 2);
    auto m = patch(law(a));
    for (auto& bc : m.stages.front().fixed)
        if (!bc.axis)
            bc.value = .01 * m.mesh.points[bc.node][1];
    m.stages.front().hold_s = 2;
    auto hot = m.stages.front();
    hot.temperature_c = 30;
    m.stages.push_back(hot);
    auto s = run(m).history.back();
    CHECK(s.samples.front().stress[3] == Approx(10 * (.7 + .3 * std::exp(-2.))));
}

TEST_CASE("942 returns the same first material error for all worker counts", "[package942]") {
    auto a = coupon(), b = coupon();
    a.properties.erase("E");
    b.properties["nu"].unit = "Pa";
    auto m = free_strip(stack(2, {{1, 0}, {1, 1}, {1, 2}, {1, 3}}, 2, 1),
                        {law(coupon()), law(a), law(b), law(coupon())}, {cool()})
                 .model;
    refused(m, "property_absent");
    CHECK(solve(m, 2).unassessed == solve(m, 1).unassessed);
    CHECK(solve(m, 4).unassessed == solve(m, 1).unassessed);
}
