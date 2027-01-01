// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/multiphysics_materials.hpp"
#include "kr/board_reliability_mech.hpp"
#include "kr/fdtd_materials.hpp"
#include "kr/stackup_dispersion.hpp"
#include "kr/thermal_dc.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;

MultiphysicsMaterial coupon() {
    std::ifstream input(KR_SOURCE_DIR "/examples/materials.json");
    return read_materials_json(std::string(std::istreambuf_iterator<char>(input), {})).at("analytical-epoxy");
}

TEST_CASE("940 checks the ledger and the bounds of every record", "[materials]") {
    auto db = baseline_materials();
    db.emplace("analytical-epoxy", coupon());
    REQUIRE(db.size() == 20);
    const auto json = materials_json(db);
    CHECK(materials_json(read_materials_json(json)) == json);
    CHECK(json.find("\"process_form\"") != std::string::npos);
    for (const auto& [id, m] : db) {
        CAPTURE(id);
        CHECK_FALSE(m.source.empty());
        CHECK(m.license.starts_with("AGPL-3.0-or-later"));
        for (const auto& [name, p] : m.properties) {
            CAPTURE(name);
            CHECK(p.plus_minus > 0);
            CHECK_FALSE(p.unit.empty());
        }
        auto bad = m;
        bad.source.clear();
        CHECK_THROWS_AS(materials_json({{id, bad}}), std::invalid_argument);
        bad = m;
        bad.license = " ";
        CHECK_THROWS_AS(materials_json({{id, bad}}), std::invalid_argument);
    }
    auto label = coupon();
    label.source = "A \\ \"source\" \xc2\xb5 \xe2\x82\xac \xf0\x9f\x8c\x90";
    const auto labelled = materials_json({{"coupon", label}});
    CHECK(read_materials_json(labelled).at("coupon").source == label.source);
    for (const auto* text : {"\t", "\x80", "\xe0", "\xc3!", "\xed\xa0\x80", "\xf4\x90\x80\x80"}) {
        label.source = text;
        CHECK_THROWS_AS(materials_json({{"coupon", label}}), std::invalid_argument);
    }
    auto old = materials_json({{"Cu", db.at("Cu")}});
    old.erase(old.find("process_form"), 8);
    CHECK(read_materials_json(old).at("Cu").form == "bulk");
    old.insert(old.find("\"form\""), "\"process_form\":\"bulk\",");
    CHECK_THROWS_AS(read_materials_json(old), std::invalid_argument);
    auto m = coupon();
    auto& p = m.properties;
    p.at("Prony.g.2").values = {0.7};
    CHECK_THROWS_AS(materials_json({{"polymer", m}}), std::invalid_argument);
    p.at("Prony.g.2").values = {0.2};
    p.at("Prony.g.2").temperature_k = {300};
    CHECK_THROWS_AS(materials_json({{"polymer", m}}), std::invalid_argument);
    for (auto axis : {std::vector<double>{1, 0}, {0, 0}, {-0.1, 1}, {0, 1.1}, {0, 0.5, 1}}) {
        auto invalid = coupon();
        invalid.properties.at("E").cure_fraction = axis;
        CHECK_THROWS_AS(materials_json({{"polymer", invalid}}), std::invalid_argument);
    }
    for (const auto* name : {"k", "sigma", "Dk", "Df", "C_sat", "E", "cp", "D_m"}) {
        auto invalid = coupon();
        invalid.properties[name] = {"1", {}, {}, {-1}};
        CHECK_THROWS_AS(materials_json({{"polymer", invalid}}), std::invalid_argument);
    }
}

TEST_CASE("940 checks all three coordinates and keeps the transition continuous", "[materials]") {
    const auto m = coupon();
    double error = 0;
    double previous = 0;
    for (int i = 0; i <= 100; ++i) {
        const double t = 300 + i;
        const PropertyContext q{t, 3e9, "cured", false, 0.75};
        const double dk = resolve_property(m, "Dk", q).value.value();
        CHECK(dk >= previous);
        previous = dk;
        error = std::max(error, std::abs(dk - (4.75 + i / 100.)));
        const double diffusion = resolve_property(m, "D_m", q).value.value();
        error = std::max(error, std::abs(diffusion / (t * t * 1e-16) - 1));
    }
    CHECK(error < 1e-12);
    for (double t : {300., 325., 350. - 1e-8, 350., 350. + 1e-8, 375., 400.}) {
        const auto cte = resolve_property(m, "CTE", {t, {}, "cured"}).value.value();
        const double expected = 2e-5 + (t - 350) * (t < 350 ? 2e-7 : 8e-7);
        CHECK(std::abs(cte - expected) < 1e-12);
    }
    CHECK(resolve_property(m, "E", {350, {}, "cured"}).diagnostic == "missing_cure");
    CHECK(resolve_property(m, "E", {{}, {}, "cured", false, 1}).diagnostic == "missing_temperature");
    CHECK(resolve_property(m, "Df", {350, {}, "cured"}).diagnostic == "missing_frequency");
    CHECK(resolve_property(m, "k", {}).diagnostic == "property_absent");
    CHECK(resolve_property(m, "E", {350, {}, "bulk"}).diagnostic == "process_form_mismatch");
    CHECK_THROWS_WITH(select_material(m, {350, {}, "plated"}), "process_form_mismatch");
    for (double x : {0., 0.5e9, 10e9, std::numeric_limits<double>::infinity()}) {
        const auto outside = resolve_property(m, "Dk", {350, x, "cured", false, 1});
        CHECK_FALSE(outside.value);
        CHECK(outside.diagnostic == "out_of_measured_range");
    }
    CHECK_FALSE(resolve_property(m, "E", {350, {}, "cured", true, 1.1}).value);
    CHECK_FALSE(resolve_property(m, "E", {350, {}, "cured", false, 0.4}).value);
    CHECK_FALSE(resolve_property(m, "E", {401, {}, "cured", false, 1}).value);
    auto over = resolve_property(m, "Dk", {350, 11e9, "cured", true, 1});
    REQUIRE(over.value);
    CHECK(*over.value == 5.25);
    CHECK(over.warning == "extrapolated_outside_measured_range");
    CHECK_FALSE(resolve_property(m, "E", {600, {}, "cured", true, 1}).value);
    auto narrow = m;
    const double near = std::nextafter(1e20, 0.);
    narrow.properties.at("D_m").values = {1e20, near};
    const auto y = resolve_property(narrow, "D_m", {350, {}, "cured"}).value.value();
    CHECK(y >= near);
    CHECK(y <= 1e20);
}

TEST_CASE("940 thermal DC selects a copper curve and retains its provenance", "[materials]") {
    ThermalDcBoard b;
    b.domain_um = {0, 0, 2000, 1000};
    b.stackup = ThermalDcStackup::make_uniform(1, 35, 1600);
    b.pours.push_back({"PWR", 0, {{0, 0}, {2000, 0}, {2000, 1000}, {0, 1000}}, {}, "strip"});
    for (int i : {0, 1}) {
        auto& pad = b.pads.emplace_back();
        pad.net = "PWR";
        pad.ref = pad.id = i ? "J2" : "J1";
        pad.pin = "1";
        pad.shape_um = Shape::rect(i * 1500, 0, i * 1500 + 500, 1000);
        pad.center_um = {250. + i * 1500, 500};
        b.pad_currents.push_back({"PWR", pad.ref, "1", i ? -1. : 1., {}});
    }
    ThermalDcOptions opt;
    opt.cell_size_um = 500;
    auto& mat = b.materials;
    mat.ambient_c = 40;
    const auto db = baseline_materials();
    const auto& plated = db.at("Cu-plated");
    mat.select_copper({plated, {313.15, {}, "plated"}});
    const double sigma = 1 / (2.6e-8 * 1.0786);
    CHECK(std::abs(mat.copper_k_w_mk - 2.44e-8 * 313.15 * sigma) < 1e-12);
    CHECK(mat.copper_sigma_at(60) < mat.copper_sigma_at(40));
    CHECK_THROWS_WITH(mat.copper_sigma_at(101), "out_of_measured_range");
    const auto dc = solve_dc_net(b, "PWR", opt);
    REQUIRE(dc.ok);
    CHECK(std::abs(dc.effective_resistance_ohm * sigma * 35e-6 / 1.5 - 1) < 1e-9);
    const auto report = solve_coupled_thermal_dc(b, opt);
    REQUIRE(report.ok);
    CHECK(report.materials.front().source == plated.source);
    CHECK(report.materials[1].value == mat.copper_k_w_mk);
    CHECK_THROWS_WITH(mat.select_copper({db.at("Cu"), {}}), "missing_temperature");
    CHECK_THROWS_WITH(mat.select_copper({db.at("AlN"), {}}), "property_absent");
    auto bad = plated;
    bad.properties.at("sigma").values[0] = 0;
    CHECK_THROWS_AS(mat.select_copper({bad, {300, {}, "plated"}}), std::invalid_argument);
    CHECK(mat.copper_sigma_at(40) == report.materials.front().value);
}

TEST_CASE("940 uses the trace frequency for the laminate", "[materials]") {
    StackupModel stack;
    auto& laminate = stack.library.materials["core"];
    laminate.record = select_material(coupon(), {350, {}, "cured", true, 0.75});
    auto& foils = stack.regions["board"].foils;
    foils.resize(2);
    foils[0].layer = "F.Cu";
    foils[1].layer = "B.Cu";
    foils[0].thickness_um = foils[1].thickness_um = 18;
    foils[0].below.push_back({"core", PlyKind::Core, 200});
    foils[1].reference_plane = true;
    auto sample = stack.library.sample("core", 5e9);
    CHECK(sample.dk() == 5);
    CHECK(std::abs(sample.df() - 0.02) < 1e-12);
    StackupTrace trace{"board", "F.Cu", LineGeometry::Microstrip, 5e9, 200};
    const auto line = ImpedanceSynthesizer(stack).solve(trace);
    CHECK(line.impedance_ohm > 0);
    CHECK(line.dielectric_db_per_m > 0);
    CHECK_THROWS_WITH(stack.library.sample("core", 10e9), "out_of_measured_range");
    CHECK_THROWS_AS(stack.to_json(), std::invalid_argument);
    auto m = coupon();
    m.properties.at("Df").unit = "percent";
    laminate.record = select_material(m, {350, {}, "cured", false, 1});
    CHECK_THROWS_WITH(stack.library.sample("core", 2e9), "unit_mismatch");
}

TEST_CASE("940 samples the ply and checks both faces and the reference", "[materials]") {
    MechBoard b;
    b.a_mm = 160;
    b.b_mm = 100;
    b.bare_mass_g = 40;
    b.mount = MechMount::simply_supported_4_edges;
    b.reference_c = 30;
    b.interface_c = {50, 103.7};
    auto& ply = b.layers.emplace_back();
    ply.thickness_mm = 1;
    ply.matrix_record = select_material(coupon(), {{}, {}, "cured", false, 0.75});
    auto screen = [&] { return BoardMechReliabilityScreener::screen(b, {}).warpage; };
    auto w = screen();
    REQUIRE(w.verdict != MechVerdict::UNASSESSED);
    CHECK(std::abs(w.top_cte_ppm_k[0] - 20) < 1e-12);
    CHECK(std::abs(w.a_n_m[0][0] / (4.5e6 / 0.91) - 1) < 1e-12);
    b.interface_c = {25, 105};
    CHECK_THROWS_WITH(screen(), "out_of_measured_range");
    b.interface_c = {50, 130};
    CHECK_THROWS_WITH(screen(), "out_of_measured_range");
    b.interface_c = {50, 100};
    b.reference_c = 20;
    CHECK_THROWS_WITH(screen(), "out_of_measured_range");
}

TEST_CASE("940 checks the FDTD band and reproduces the explicit fit at one and four workers", "[materials]") {
    FieldMesh mesh;
    mesh.pass = true;
    mesh.x = {0, 250, 500};
    mesh.y = mesh.z = {0, 500};
    mesh.layers = {{"core", "test", 0, 500, 2, 0}};
    FdtdRequest r;
    r.steps = r.step_limit = 100;
    r.magnetic_symmetry = {true, true, false};
    r.initial = {{{1, 0, 0, FdtdSite::Ez}, 1}};
    FdtdMaterials materials;
    materials.dielectric_band = {1e9, 9e9, FdtdLoss::djordjevic_sarkar};
    auto& region = materials.regions.emplace_back();
    region.first = {0, 0, 0};
    region.end = {2, 1, 1};
    region.electric = fit_djordjevic_sarkar(5, 0.02, 5e9, 1e9, 9e9);
    auto run = [&] { return solve_fdtd_materials(mesh, r, materials); };
    const auto expected = run();
    REQUIRE(expected.run.complete);
    REQUIRE(expected.budget.dielectric_j > 0);
    region.dielectric = select_material(coupon(), {350, {}, "cured", true, 0.75});
    CHECK_THROWS_AS(run(), std::invalid_argument);
    region.electric.reset();
    auto bytes = [](const FdtdMaterialResult& result) {
        std::string data;
        for (const auto& field : result.run.fields)
            data.append(reinterpret_cast<const char*>(field.data()), field.size() * sizeof(double));
        for (const auto& e : result.run.energy)
            data.append(reinterpret_cast<const char*>(&e.joules), sizeof(double));
        return data;
    };
    for (auto workers : {1, 4}) {
        r.workers = workers;
        for (int i = 0; i < 3; ++i) CHECK(bytes(run()) == bytes(expected));
    }
    materials.dielectric_band->high_hz = 10e9;
    CHECK_THROWS_WITH(run(), "out_of_measured_range");
    materials.dielectric_band = {0.9e9, 9e9, FdtdLoss::djordjevic_sarkar};
    CHECK_THROWS_WITH(run(), "out_of_measured_range");
    materials.dielectric_band.reset();
    CHECK_THROWS_AS(run(), std::invalid_argument);
}

TEST_CASE("940 gives the same canonical bytes on concurrent reads", "[materials]") {
    const auto db = baseline_materials();
    const auto expected = materials_json(db);
    for (int n : {1, 4}) {
        for (int repeat = 0; repeat < 3; ++repeat) {
            std::vector<std::future<std::string>> jobs;
            for (int i = 0; i < n; ++i)
                jobs.emplace_back(std::async(std::launch::async, [&] {
                    return materials_json(read_materials_json(materials_json(db)));
                }));
            for (auto& job : jobs) CHECK(job.get() == expected);
        }
    }
}
} // namespace
