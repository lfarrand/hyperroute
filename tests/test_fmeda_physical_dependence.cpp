// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/fmeda_physical_dependence.hpp"
#include "kr/multiphysics_materials.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::dfa;
using Catch::Approx;

migration::Study climate() {
    migration::Study e;
    e.laminate = "L";
    e.construction = "P";
    e.weave = {45, {1, .2}, {1, .2}, {}};
    e.a = {0, 0, .05};
    e.b = {2, 0, .05};
    e.mission = {{1, 85, .85, 12}};
    e.dwell_s = 1;
    e.minimum_w = .7;
    e.minimum_tension_mpa = 5;
    e.surface = {migration::Feature::pad,
                 migration::Feature::pad,
                 {{0, 1, migration::Barrier::none, migration::Residue::ionic, {false}}}};
    MultiphysicsMaterial resin{"cured", "Test lot", "AGPL-3.0-or-later", {}};
    resin.properties["D_m"] = {"m^2/s", {358.15}, {}, {1e-6}};
    resin.properties["C_sat"] = {"kg/m^3", {}, {}, {2}};
    resin.properties["beta_m"] = {"m^3/kg", {}, {}, {.001}};
    auto& m = e.moisture;
    m.mesh.points = {{{0, 0, 0}}, {{2, 0, 0}}, {{2, 1, 0}}, {{0, 1, 0}}};
    m.mesh.cells = {{{0, 1, 2}, 0}, {{0, 2, 3}, 1}};
    m.initial.assign(4, .85);
    m.materials.resize(2);
    for (auto& material : m.materials)
        material.record = select_material(resin, {});
    e.interface_nodes = {0, 2};
    m.schedule = {
        {85, 1, 1, {{{0, 1}, fem::Exposure::saturation, .85}, {{2, 3}, fem::Exposure::saturation, .85}}}};
    fem::Model model;
    model.mesh = m.mesh;
    model.materials.resize(2);
    for (auto& material : model.materials)
        material.stiffness = fem::isotropic(1000, 0);
    fem::Stage stage;
    stage.activation_c = stage.temperature_c = 85;
    for (size_t i = 0; i < 4; ++i) {
        stage.fixed.push_back({i, 0, .01 * m.mesh.points[i][0]});
        stage.fixed.push_back({i, 1, 0});
    }
    model.stages.push_back(stage);
    e.mechanics = fem::solve(model);
    return e;
}

struct Fixture {
    Board board;
    Study study;
    Fixture() {
        auto& s = study.safety;
        s.evidence = s.current = {"test", std::string(64, 'a'), std::string(64, 'b')};
        s.lifetime_h = 10000;
        s.proximity_mm = .1;
        s.goals["stop"].beta_ccf[{"A", "B"}] = 0;
        study.background_source = "Separate assemblies";
        study.iec = {"High demand trial", 400, 2};
        board.layers.push_back({"top"});
        for (int i = 0; i < 2; ++i) {
            const std::string ref = i ? "B" : "A", other = i ? "A" : "B";
            const std::string jack = "J" + ref, clock = "X" + ref;
            const double x = i * 2000.;
            const int base = i * 4;
            for (const auto* prefix : {"out", "rail", "return", "clock"})
                board.nets.emplace_back().name = prefix + ref;
            auto pad = [&](const std::string& part, const char* pin, int offset, double y) {
                board.nets[base + offset].pads.push_back(int(board.pads.size()));
                board.pads.push_back(
                    {part, pin, base + offset, {x, y}, {{-1, Shape::circle({x, y}, 100)}}});
            };
            pad(ref, "1", 0, 0);
            pad(ref, "2", 1, -300);
            pad(ref, "3", 2, -600);
            pad(ref, "4", 3, -900);
            pad(clock, "1", 3, -1500);
            pad(jack, "1", 0, 4000);
            board.fixed_wires.push_back({base, 0, 100, {{x, 0}, {x, 4000}}});
            study.channels[i] = {"1",           "2", "3", {{"4", clock}}, "1", "Coverage trial " + ref,
                                 100. * (i + 1)};
            s.bom[ref] = {"block" + ref, "rail" + ref, "package" + ref, jack, x / 1000, 0};
            auto& model = s.models[ref];
            model.source = FmedaSource::Supplier;
            model.citation = "Rate table " + ref;
            model.lambda_fit = 100. * (i + 1);
            model.temperature = FmedaTemperature{85, .4, {{85, 1}}};
            FmedaDiagnostic d{other, "out" + other, .5, .6, 10, 1, {}};
            auto mode = [&](FmedaMode key, double f, FmedaFault fault, bool monitor) {
                auto& split = model.modes[key];
                split.fraction = f;
                auto& effect = split.by_goal["stop"];
                effect.fault = fault;
                effect.consequence = "Trial " + ref;
                if (monitor)
                    effect.diagnostic = d;
            };
            mode(FmedaMode::Open, .2, FmedaFault::Safe, false);
            mode(FmedaMode::Short, .1, FmedaFault::SinglePointFault, false);
            mode(FmedaMode::Drift, .2, FmedaFault::ResidualFault, true);
            mode(FmedaMode::StuckLow, .5, FmedaFault::DetectedMultiPointFault, true);
        }
        auto& p = study.physical;
        p.source = "Field measurements 12";
        p.transfer_ohm = .01;
        p.step_a = 1;
        p.supply_margin_v = .1;
        p.hotspot_mm = {1, 0};
        p.hot_radius_mm = .9;
        p.sample_radius_mm = .5;
        p.strain_limit = .02;
        p.mutual_h = 1e-9;
        p.slew_a_s = 1e6;
        p.mutual_f = 1e-12;
        p.slew_v_s = 1e7;
        p.victim_ohm = 100;
        p.noise_margin_v = .1;
        p.bridge_mm = .2;
        p.environment = climate();
    }
    void share(int pad, int net) {
        auto& p = board.pads[pad];
        std::erase(board.nets[p.net].pads, pad);
        p.net = net;
        board.nets[net].pads.push_back(pad);
    }
    Dossier run(unsigned workers = 1) const {
        return assess(board, study, workers);
    }
};

TEST_CASE("1007 checks both fault orders and the two sets of assumptions", "[dfa1007]") {
    Fixture f;
    const auto r = f.run();
    INFO(r.unassessed);
    REQUIRE(r.metrics);
    CHECK(r.witnesses.empty());
    CHECK(r.cuts.empty());
    REQUIRE(r.worksheet.size() == 8);
    const auto& m = *r.metrics;
    CHECK(m.rates.total() == Approx(300));
    CHECK(m.rates.safe == Approx(60));
    CHECK(m.rates.spf == Approx(30));
    CHECK(m.rates.rf == Approx(30));
    CHECK(m.rates.mpf_l == Approx(60));
    CHECK(m.rates.mpf_d == Approx(120));
    CHECK(m.iso.spfm == Approx(.8));
    CHECK(m.iso.lfm == Approx(.75));
    // A first gives 20 * 50 * 120. B first gives 40 * 100 * 60.
    CHECK(r.worksheet[3].dual_fit == Approx(.00012));
    CHECK(r.worksheet[7].dual_fit == Approx(.00024));
    CHECK(r.worksheet[3].citation == "Rate table A");
    CHECK(r.worksheet[7].coverage_proof == "Coverage trial B");
    CHECK(m.iso.dual_fit == Approx(.00036));
    CHECK(m.iso.pmhf_fit == Approx(60.00036));
    CHECK(m.iec.safe_fraction == Approx(.6));
    CHECK(m.iec.dangerous_detected_fit == Approx(120));
    CHECK(m.iec.dangerous_undetected_fit == Approx(120));
    // Undetected faults have 202 hours of exposure. Detected faults have two.
    CHECK(m.iec.dual_fit == Approx(.0009888));
    CHECK(m.iec.high_demand_per_h == Approx(60.0009888e-9));
    f.study.iec.proof_test_h = 800;
    const auto changed = f.run();
    REQUIRE(changed.metrics);
    CHECK(changed.metrics->iso.pmhf_fit == m.iso.pmhf_fit);
    CHECK(changed.metrics->iec.dual_fit > m.iec.dual_fit);
}

TEST_CASE("1007 retains each physical feature and charges its event", "[dfa1007]") {
    Fixture f;
    auto& p = f.study.physical;
    Path path = Path::power;
    std::string feature;
    SECTION("Shared return") {
        f.share(8, 2);
        feature = "net returnA";
    }
    SECTION("Shared rail") {
        f.share(7, 1);
        f.study.safety.bom.at("B").rail = "railA";
        feature = "net railA";
    }
    SECTION("Transfer impedance") {
        p.transfer_ohm = .1;
        feature = "transfer A.3 B.3";
    }
    SECTION("One clock with two outputs") {
        f.board.pads[10].ref = "XA";
        f.board.pads[10].pin = "2";
        f.study.channels[1].timing_sources["4"] = "XA";
        path = Path::timing;
        feature = "tree XA/clockA XA/clockB";
    }
    SECTION("One hot spot") {
        p.hot_radius_mm = 1;
        path = Path::heat;
        feature = "hot spot A.1 B.1";
    }
    SECTION("One load at both contacts") {
        p.strain_limit = .005;
        path = Path::strain;
        feature = "stage 0 cells 1 0";
    }
    SECTION("Mutual inductance") {
        p.mutual_h = 1e-6;
        path = Path::electromagnetic;
        feature = "pickup A.1 B.1";
    }
    SECTION("Mutual capacitance") {
        p.mutual_f = 1e-9;
        path = Path::electromagnetic;
        feature = "pickup A.1 B.1";
    }
    SECTION("Bridge between connector contacts") {
        p.bridge_mm = 1.8;
        path = Path::local;
        feature = "connector JA.1 JB.1";
    }
    SECTION("One package") {
        f.study.safety.bom.at("B").package = "packageA";
        path = Path::local;
        feature = "package packageA";
    }
    SECTION("Overlapping corridors") {
        f.board.layers.push_back({"bottom"});
        f.board.fixed_wires[1].layer = 1;
        f.board.fixed_wires[0].pts = {{0, 0}, {2100, 2000}, {0, 4000}};
        path = Path::local;
        feature = "corridor A.1/2 B.1/2";
    }
    SECTION("Glass bundle") {
        p.environment.weave.angle_deg = 0;
        path = Path::migration;
        feature = "fibre A.1 B.1 warp 0";
    }
    SECTION("Wet surface") {
        p.environment.surface.spans[0].wet[0] = true;
        path = Path::migration;
        feature = "film A.1 B.1 0 1";
    }
    const auto blocked = f.run();
    CHECK_FALSE(blocked.metrics);
    CHECK(blocked.unassessed == "Missing common cause for " + feature);
    f.study.causes[path] = {"event", "Trial 2", .1};
    const auto r = f.run();
    INFO(r.unassessed);
    REQUIRE(r.metrics);
    REQUIRE(r.witnesses.size() == 1);
    CHECK(r.witnesses[0].path == path);
    CHECK(r.witnesses[0].feature == feature);
    CHECK(r.witnesses[0].event == "event");
    REQUIRE(r.cuts.size() == 1);
    CHECK(r.cuts[0].fit == Approx(6));
    CHECK(r.metrics->beta == Approx(.1));
    CHECK(r.metrics->common_fit == Approx(6));
    CHECK(r.metrics->iso.dual_fit == Approx(.0003078));
    CHECK(r.metrics->iso.pmhf_fit == Approx(66.0003078));
    CHECK(r.metrics->iec.high_demand_per_h == Approx(66.000845424e-9));
}

TEST_CASE("1007 counts an initiator once and keeps both paths", "[dfa1007]") {
    Fixture f;
    auto& s = f.study;
    s.physical.hot_radius_mm = 1;
    s.physical.strain_limit = .005;
    s.causes[Path::heat] = s.causes[Path::strain] = {"reflow", "Trial 3", .1};
    const auto shared = f.run();
    REQUIRE(shared.metrics);
    REQUIRE(shared.witnesses.size() == 2);
    CHECK(shared.witnesses[0].event == shared.witnesses[1].event);
    CHECK(shared.cuts.size() == 1);
    CHECK(shared.metrics->iso.pmhf_fit == Approx(66.0003078));
    s.causes[Path::strain].beta = .2;
    CHECK_FALSE(f.run().metrics);
    s.causes[Path::strain].event = "shock";
    s.safety.goals.at("stop").beta_ccf.begin()->second = .05;
    const auto distinct = f.run();
    REQUIRE(distinct.metrics);
    REQUIRE(distinct.cuts.size() == 3);
    CHECK(distinct.metrics->common_fit == Approx(21));
    CHECK(distinct.metrics->iso.dual_fit == Approx(.00019305));
    CHECK(distinct.metrics->iso.pmhf_fit == Approx(81.00019305));
    s.causes[Path::strain].beta = .85;
    CHECK_FALSE(f.run().metrics);
    s.causes[Path::strain].beta = 0;
    CHECK_FALSE(f.run().metrics);
    s.physical.strain_limit = .03;
    CHECK_FALSE(f.run().metrics);
}

TEST_CASE("1007 withholds both totals for incomplete evidence", "[dfa1007]") {
    Fixture f;
    auto& s = f.study;
    auto& p = s.physical;
    auto& a = s.safety.models.at("A");
    auto& d = *a.modes.at(FmedaMode::Drift).by_goal.at("stop").diagnostic;
    SECTION("Missing rate") {
        a.lambda_fit.reset();
    }
    SECTION("No source") {
        a.source = FmedaSource::Unknown;
    }
    SECTION("Empty citation") {
        a.citation = " ";
    }
    SECTION("Missing coverage") {
        d.dc_spf.reset();
    }
    SECTION("Missing measurement") {
        d.measured_s.reset();
    }
    SECTION("Unknown mechanism") {
        d.mechanism = "C";
    }
    SECTION("Wrong signal") {
        d.signal = "outA";
    }
    SECTION("No test record") {
        s.channels[1].coverage_proof.clear();
    }
    SECTION("Missing exposure") {
        s.channels[1].proof_test_h = 0;
    }
    SECTION("Different temperature") {
        a.temperature->time_fraction_by_c = {{50, 1}};
    }
    SECTION("Missing temperature") {
        a.temperature.reset();
    }
    SECTION("Missing mission") {
        p.environment.mission.clear();
    }
    SECTION("Stale revision") {
        s.safety.current.variant = "old";
    }
    SECTION("Missing cut set") {
        s.safety.goals.at("stop").beta_ccf.clear();
    }
    SECTION("Missing background") {
        s.safety.goals.at("stop").beta_ccf.begin()->second.reset();
    }
    SECTION("Missing partner") {
        s.safety.bom.erase("B");
    }
    SECTION("No mechanical result") {
        p.environment.mechanics.history.clear();
    }
    SECTION("No sample at the pad") {
        p.sample_radius_mm = .01;
    }
    SECTION("No field data") {
        p.source.clear();
    }
    SECTION("No mutual capacitance") {
        p.mutual_f = unknown;
    }
    SECTION("No thermal data") {
        p.hot_radius_mm = unknown;
    }
    SECTION("No wet film history") {
        p.environment.surface.spans[0].wet.clear();
    }
    SECTION("Wrong hole") {
        p.environment.b.x = 3;
    }
    SECTION("Missing survey link") {
        p.environment.surface.spans[0].b = 2;
    }
    SECTION("Open netlist") {
        f.board.pins_not_found.push_back({1, "JZ.3"});
    }
    SECTION("Signal plane") {
        f.board.planes.emplace_back().net = 0;
    }
    SECTION("Signal via") {
        f.board.fixed_vias.emplace_back().net = 0;
    }
    SECTION("Timing input on a rail") {
        f.share(9, 1);
        f.share(10, 1);
    }
    SECTION("No connector") {
        f.board.pads.pop_back();
    }
    SECTION("No route") {
        f.board.fixed_wires.pop_back();
    }
    SECTION("Broken route") {
        f.board.fixed_wires[0].pts.front().x = 10;
    }
    SECTION("Missing pin") {
        f.board.nets[0].pads.clear();
    }
    SECTION("No timing source") {
        s.channels[0].timing_sources.clear();
    }
    SECTION("Unknown pin") {
        f.board.pads[4].ref = "A";
        f.board.pads[4].pin = "5";
    }
    SECTION("Unknown IEC interval") {
        s.iec.proof_test_h = 0;
    }
    SECTION("No workers") {
        CHECK_FALSE(f.run(0).metrics);
        return;
    }
    const auto r = f.run();
    CHECK_FALSE(r.metrics);
    CHECK_FALSE(r.unassessed.empty());
    CHECK(r.cuts.empty());
    CHECK(r.worksheet.empty());
}

TEST_CASE("1007 keeps a late alarm in the residual rate and applies the mission rate", "[dfa1007]") {
    Fixture f;
    auto& a = f.study.safety.models.at("A");
    a.modes.at(FmedaMode::Drift).by_goal.at("stop").diagnostic->measured_s = 11;
    const auto r = f.run();
    REQUIRE(r.metrics);
    CHECK(r.metrics->rates.rf == Approx(40));
    CHECK(r.metrics->iso.pmhf_fit == Approx(70.00032));
    a.temperature->reference_c = 25;
    const auto hot = f.run();
    REQUIRE(hot.metrics);
    CHECK(hot.metrics->rates.rf > r.metrics->rates.rf);
    CHECK(hot.worksheet.at(0).row.acceleration > 1);
}

// Use exact floating-point text. Do not compare addresses or structure padding.
std::string bytes(const Dossier& r) {
    std::ostringstream os;
    os << std::hexfloat << r.unassessed << r.goal << r.revision.variant << r.revision.netlist_sha256
       << r.revision.bom_sha256 << r.physical_source << r.background_source << r.signal_contacts[0]
       << r.signal_contacts[1] << r.refs.first << r.refs.second << r.iec.source << r.iec.proof_test_h
       << r.iec.repair_h;
    for (const auto& w : r.witnesses)
        os << int(w.path) << w.feature << w.event << w.value << w.limit;
    for (const auto& c : r.cuts)
        os << c.cause.event << c.cause.source << c.cause.beta << c.fit;
    const auto rates = [&](const FmedaRates& x) {
        os << x.safe << x.spf << x.rf << x.mpf_l << x.mpf_d << x.mpf_p;
    };
    for (const auto& c : r.worksheet) {
        const auto& x = c.row;
        os << x.ref << x.block << x.goal << x.reason << int(*x.mode) << int(x.effect.fault)
           << x.effect.consequence << *x.fraction << *x.base_fit << *x.acceleration
           << x.injected_ohm.value_or(-1) << x.detection_s.value_or(-1) << x.detection;
        if (const auto& d = x.effect.diagnostic)
            os << d->mechanism << d->signal << d->dc_spf.value_or(-1) << d->dc_mpf.value_or(-1)
               << d->interval_s << d->measured_s.value_or(-1);
        rates(*x.rates);
        os << int(c.source) << c.citation << c.coverage_proof << c.exposure_h << c.dual_fit
           << c.iec_dual_fit;
    }
    const auto& m = r.metrics.value();
    rates(m.rates);
    os << m.beta << m.common_fit << m.iso.spfm << m.iso.lfm << m.iso.dual_fit << m.iso.pmhf_fit
       << m.iec.safe_fraction << m.iec.dangerous_detected_fit << m.iec.dangerous_undetected_fit
       << m.iec.dual_fit << m.iec.high_demand_per_h;
    return os.str();
}

TEST_CASE("1007 repeats the dossier with one and four workers", "[dfa1007]") {
    Fixture f;
    f.study.physical.environment.weave.angle_deg = 0;
    f.study.physical.environment.surface.spans[0].wet[0] = true;
    f.study.causes[Path::migration] = {"humidity", "Trial 4", .1};
    const auto reference = f.run();
    REQUIRE(reference.metrics);
    CHECK(reference.witnesses.size() == 2);
    CHECK(reference.cuts.size() == 1);
    const auto expected = bytes(reference);
    for (unsigned workers : {1u, 4u})
        for (int run = 0; run < 3; ++run)
            CHECK(bytes(f.run(workers)) == expected);
}
} // namespace
