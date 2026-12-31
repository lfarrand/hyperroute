// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiphysics_materials.hpp"
#include "kr/physics_eval_harness.hpp"
#include "kr/stackup_dispersion.hpp"
#include "kr/tsv_rc_extract.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <future>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using Catch::Approx;
using namespace kr;
using namespace kr::physics;

TEST_CASE("940 canonical materials preserve metadata, measured axes and item 650 units") {
    auto db = baseline_materials();
    REQUIRE(db.size() == 19);
    for (const auto& [id, m] : db) {
        INFO(id);
        CHECK_FALSE(m.source.empty());
        CHECK_FALSE(m.license.empty());
        CHECK_FALSE(m.properties.empty());
    }
    const auto json = materials_json(db);
    CHECK(materials_json(read_materials_json(json)) == json);
    CHECK_THROWS_AS(read_materials_json("{"), std::invalid_argument);
    auto wrong = json;
    wrong.replace(wrong.find(materials_schema), materials_schema.size(), "wrong");
    CHECK_THROWS_AS(read_materials_json(wrong), std::invalid_argument);
    wrong = json;
    wrong.replace(wrong.find("source"), 6, "absent");
    CHECK_THROWS_AS(read_materials_json(wrong), std::invalid_argument);
    auto& fr = db.at("FR-4");
    const PropertyContext rf{300, 1e9, "cured"};
    const Laminate laminate{2116, 55, *resolve_property(fr, "Dk", rf).value,
                             *resolve_property(fr, "Df", rf).value, *rf.frequency_hz};
    CHECK(laminate.dk == 4.17);
    CHECK(laminate.df == 0.0161);
    CHECK(resolve_property(fr, "Dk", {}).diagnostic == "missing_frequency");
    const auto& cu = db.at("Cu");
    CHECK(resolve_property(cu, "sigma", {}).diagnostic == "missing_temperature");
    CHECK(resolve_property(cu, "sigma", rf).diagnostic == "process_form_mismatch");
    CHECK(resolve_property(cu, "Dk", {}).diagnostic == "property_absent");
    CHECK(resolve_property(cu, "sigma", {290, {}, "bulk"}).diagnostic == "out_of_measured_range");
    auto over = resolve_property(cu, "sigma", {400, {}, "bulk", true});
    REQUIRE(over.value);
    CHECK(*over.value < 45e6);
    CHECK_FALSE(over.warning.empty());
    CHECK_FALSE(resolve_property(fr, "Df", {300, -1, "cured", true}).value);
    fr.license = " ";
    CHECK_THROWS_AS(materials_json(db), std::invalid_argument);
    fr.license = "test";
    fr.source.clear();
    CHECK_THROWS_AS(resolve_property(fr, "Df", rf), std::invalid_argument);
}

TEST_CASE("940 grid interpolation, transition and viscoelastic ledger") {
    MultiphysicsMaterial m{"cured", "test specimen", "test only", {}};
    auto& p = m.properties;
    p["Dk"] = {"1", {300, 400}, {1e8, 1e10}, {2, 4, 6, 8}, 0.05};
    p["D_m"] = {"m^2/s", {100, 400}, {}, {1e-12, 16e-12}, 1e-13, true};
    p["Tg"] = {"K", {}, {}, {350}};
    p["CTE"] = {"1/K", {300, 350, 400}, {}, {1e-5, 2e-5, 6e-5}};
    p["Prony.g.1"] = {"1", {}, {}, {0.1}};
    CHECK_THROWS_AS(materials_json({{"incomplete", m}}), std::invalid_argument);
    p["Prony.tau.1"] = {"s", {}, {}, {5}};
    p["C_sat"] = {"kg/m^3", {}, {}, {0.1}};
    p["beta_m"] = {"1", {}, {}, {0.01}};
    auto encoded = materials_json({{"test", m}});
    CHECK(materials_json(read_materials_json(encoded)) == encoded);
    auto sample = resolve_property(m, "Dk", {325, 5.05e9, "cured"});
    CHECK(sample.value.value() == Approx(4).margin(1e-12));
    CHECK(sample.plus_minus == 0.05);
    CHECK(sample.unit == "1");
    CHECK_FALSE(resolve_property(m, "Dk", {325, 1e11, "cured"}).value);
    p["Dk"].log_log = true;
    CHECK(resolve_property(m, "Dk", {300, 1e9, "cured"}).value.value() ==
          Approx(std::sqrt(8.)).margin(1e-12));
    CHECK(resolve_property(m, "D_m", {200, {}, "cured"}).value.value() ==
          Approx(4e-12).epsilon(1e-12));
    for (double t : {350 - 1e-8, 350., 350 + 1e-8})
        CHECK(resolve_property(m, "CTE", {t, {}, "cured"}).value.value() == Approx(2e-5).margin(1e-12));
    p["Dk"] = {"1", {}, {1e-200, 1e200}, {1, 4}, 0.1, true};
    CHECK(resolve_property(m, "Dk", {{}, 1., "cured"}).value.value() == Approx(2).margin(1e-12));
    p["CTE"].temperature_k[1] = 351;
    CHECK_THROWS_AS(resolve_property(m, "CTE", {}), std::invalid_argument);
    p["CTE"].temperature_k[1] = 300;
    CHECK_THROWS_AS(materials_json({{"bad", m}}), std::invalid_argument);
    p.erase("CTE");
    p["D_m"].values.front() = 0;
    CHECK_THROWS_AS(materials_json({{"bad", m}}), std::invalid_argument);
    p["D_m"].values.pop_back();
    CHECK_THROWS_AS(materials_json({{"bad", m}}), std::invalid_argument);
}

Benchmark fixture(Reference group = Reference::A) {
    Benchmark b;
    b.id = "fixture";
    b.source = "synthetic verification fixture";
    b.reference = {{Support::point, 0, "tip", "unit current", group, 900, 1100, false}, 1, 1000};
    b.observed = b.reference;
    b.tolerance = 0.01;
    const std::string sha(64, 'a');
    b.provenance = {sha, sha, sha, {"linear"}, {}};
    return b;
}

TEST_CASE("941 grades and frozen binary64 tolerances") {
    CHECK(grade(0.001) == 1);
    CHECK(grade(0.01) == 2);
    CHECK(grade(0.1) == 3);
    CHECK(grade(0.101) == 4);
    CHECK_THROWS_AS(grade(-1), std::invalid_argument);
    auto b = fixture(Reference::B);
    CHECK_FALSE(evaluate(b).passed);
    b.tolerance_sha = tolerance_lock(b.id, b.provenance.spec_sha, *b.tolerance);
    CHECK(b.tolerance_sha == "5f8adf3037dbd4d800f0289b4c1726139d857f926662ab1deb82ab0fa5641ac1");
    CHECK(evaluate(b).passed);
    b.tolerance = std::nextafter(*b.tolerance, 1.);
    CHECK_FALSE(evaluate(b).passed);
    b.tolerance.reset();
    CHECK_THROWS_AS(evaluate(b), std::invalid_argument);
    b = fixture(Reference::C);
    b.scale = Scale::amplitude_db;
    b.reference.sample = -20;
    b.observed.sample = -20 + 20 * std::log10(1.005);
    CHECK(evaluate(b).raw_error == Approx(0.005));
    CHECK(evaluate(b).passed);
    b.scale = Scale::power_db;
    CHECK(evaluate(b).raw_error == Approx(0.010025));
    b.observed.sample = {0, 1};
    CHECK_THROWS_AS(evaluate(b), std::invalid_argument);
    b = fixture();
    b.provenance.missing.emplace_back("boundary condition");
    CHECK_FALSE(evaluate(b).passed);
    b.provenance.engine_sha.clear();
    CHECK_THROWS_AS(evaluate(b), std::invalid_argument);
}

TEST_CASE("941 narrow series RLC response retains complex sample error") {
    auto b = fixture();
    // Series circuit, R=1, L=1/(2*pi*linewidth), C chosen for f0.
    auto current = [](double f0) {
        const double f = 1000, linewidth = 0.1;
        return 1. / std::complex<double>{1, (f - f0 * f0 / f) / linewidth};
    };
    b.resonance = Resonance{1000, 1000.0009, 0.1, 0.001};
    b.reference.sample = current(1000);
    b.observed.sample = current(b.resonance->observed_hz);
    const auto result = evaluate(b);
    CHECK(result.linewidth_fraction.value() == Approx(0.009));
    CHECK(result.raw_error > 0.017);
    CHECK_FALSE(result.passed);
    b.tolerance = 0.02;
    CHECK(evaluate(b).passed);
    b.resonance->spacing_hz = 0.1;
    CHECK(evaluate(b).diagnostics.front() == "unresolved_linewidth");
    b.resonance->observed_hz = 1001;
    CHECK(evaluate(b).diagnostics.size() == 2);
    b.resonance->linewidth_hz = 0;
    CHECK_FALSE(evaluate(b).passed);
}

TEST_CASE("941 ideal conducting wedge point is singular but finite volume converges") {
    auto b = fixture();
    b.reference.probe.metallic_corner = b.observed.probe.metallic_corner = true;
    CHECK(evaluate(b).diagnostics.front() == "singular_point");
    // Exterior angle 3*pi/2: |E| = r^(-1/3), mean over a unit sector
    // extruded through unit depth = integral 2*r^(2/3) dr = 6/5.
    auto average = [](int cells) {
        double sum = 0;
        for (int i = 0; i < cells; ++i) sum += 2 * std::pow((i + 0.5) / cells, 2. / 3);
        return sum / cells;
    };
    b.reference.probe.support = Support::volume;
    b.reference.probe.extent = 3 * std::numbers::pi / 4;
    CHECK_FALSE(evaluate(b).passed);
    b.observed.probe = b.reference.probe;
    b.reference.sample = 1.2;
    b.observed.sample = average(32);
    b.refinement = Refinement{average(8), average(16), average(32)};
    auto score = evaluate(b);
    CHECK(score.passed);
    CHECK(score.raw_error < 0.02);
    CHECK(score.convergence->order > 1.5);
    CHECK(score.convergence->uncertainty < 0.001);
    CHECK(richardson({17, 5, 2}).order == Approx(2));
    CHECK(richardson({17, 5, 2}).uncertainty == Approx(1));
    CHECK_FALSE(richardson({1, 2, 2}).resolved);
    b.refinement = Refinement{1, 2, 1};
    CHECK_FALSE(evaluate(b).passed);
    b.observed.probe.excitation = "different";
    CHECK(evaluate(b).diagnostics.front() == "probe_mismatch");
}

package::TsvGeometry via_fixture() {
    return {200, {{4.9, 58e6}, {5, 2e6}}, 5, 5.1, 3.9, 100, true,
            package::TsvEnds::neglect_fringing, 0.02};
}

TEST_CASE("947 filled via axial and radial limits, mesh and thread independence") {
    using namespace kr::package;
    auto via = via_fixture();
    const auto db = baseline_materials();
    via.conductors.front().sigma_s_m =
        resolve_property(db.at("Cu"), "sigma", {293.15, {}, "bulk"}).value.value();
    const auto rc = extract_tsv_rc(via);
    REQUIRE(rc.status == "verified");
    const double conductance = std::numbers::pi * (4.9 * 4.9 * 58 + (25 - 4.9 * 4.9) * 2) / 200;
    const double cap = 2 * std::numbers::pi * 8.8541878128e-12 * 3.9 * 200e-6 / std::log(5.1 / 5);
    CHECK(rc.r_ohm == Approx(1 / conductance).epsilon(0.01));
    CHECK(rc.c_f == Approx(cap).epsilon(0.01));
    CHECK(rc.c_refinement < 0.01);
    CHECK(rc.liner_cells >= 8);
    CHECK(rc.depletion == "unassessed");
    std::vector<std::future<TsvRc>> runs;
    for (int i = 0; i < 4; ++i) runs.push_back(std::async(std::launch::async, extract_tsv_rc, via));
    for (auto& run : runs) {
        auto result = run.get();
        CHECK(result.c_f == rc.c_f);
        CHECK(result.r_ohm == rc.r_ohm);
    }
    via.liner_outer_um = 5.01;
    CHECK(extract_tsv_rc(via).diagnostic == "under_resolved_liner");
    via.radial_step_um = 0.002;
    CHECK(extract_tsv_rc(via).c_f > rc.c_f);
    Section section;
    section.l_h = 1e-9;
    CHECK(attach_tsv_rc(section, via).status == "verified");
    CHECK(section.l_h == 1e-9);
    CHECK(attach_tsv_rc(section, via).diagnostic == "duplicate_parasitics");
    section.r_ohm = 0;
    CHECK(attach_tsv_rc(section, via).diagnostic == "duplicate_parasitics");
    CHECK(section.r_ohm == 0);
}

TEST_CASE("947 refuses incomplete or inconsistent stack and unresolved radial fields") {
    using namespace kr::package;
    Section section;
    CHECK(attach_tsv_rc(section, {}).status == "unassessed");
    CHECK(section.r_ohm == 0);
    auto via = via_fixture();
    via.substrate_sigma_s_m.reset();
    CHECK(extract_tsv_rc(via).diagnostic == "missing_grounded_substrate");
    via = via_fixture();
    via.ends = TsvEnds::unspecified;
    CHECK(extract_tsv_rc(via).diagnostic == "unspecified_ends");
    via = via_fixture();
    via.radial_step_um = 1e-12;
    CHECK(extract_tsv_rc(via).diagnostic == "mesh_limit");
    via.conductors[0].sigma_s_m = std::numeric_limits<double>::infinity();
    CHECK(extract_tsv_rc(via).diagnostic == "invalid_conductor");
    via = via_fixture();
    via.liner_inner_um = 4;
    CHECK(extract_tsv_rc(via).diagnostic == "invalid_liner");
    via.conductors = {{0.01, 58e6}};
    via.liner_inner_um = 0.01;
    via.radial_step_um = 1;
    CHECK(extract_tsv_rc(via).diagnostic == "refinement_failed");
}
}  // namespace
