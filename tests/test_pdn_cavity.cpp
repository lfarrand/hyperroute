// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/pdn_cavity.hpp"
#include "kr/routing_plan.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <fstream>
#include <sstream>

namespace {
using namespace kr;
using Catch::Approx;
const std::string folder = KR_SOURCE_DIR "/tests/fixtures/pdn_cavity/";
const std::string spec = "+3V3=U1.1:U2.1:1500:10:50:3.135:3.465";

std::string fixture(const std::string& file) {
    std::ifstream in(folder+file);
    REQUIRE(in.good());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

UnifiedAuditOptions options() {
    UnifiedAuditOptions opt;
    const auto plan = parse_routing_plan_json(fixture("plan.json"));
    REQUIRE(plan.ok);
    opt.board_audit.pdn_impedance.emplace().rail_targets = plan.plan.pdn_rails;
    opt.board_audit.pdn_cavity = parse_pdn_cavity(spec);
    return opt;
}

PdnCavityReport check(const KiCadPcb& pcb, const UnifiedAuditOptions& opt) {
    const auto& model = *opt.board_audit.pdn_impedance;
    return audit_pdn_cavity(pcb, *opt.board_audit.pdn_cavity, model, audit_pdn_impedance(pcb, model));
}

TEST_CASE("Cavity modes, port transfer and load margins enter both reports without copper edits", "[item407]") {
    const auto text = fixture("rail.kicad_pcb");
    const auto pcb = read_kicad_pcb(text);
    const auto opt = options();
    const auto first = run_unified_board_audit(pcb, nullptr, opt);
    REQUIRE_FALSE(first.pcb_modified);
    REQUIRE(format_board_audit_json(first.board_audit).find("\"pdn_cavity\"") != std::string::npos);
    REQUIRE(pcb.serialize() == text);
    REQUIRE(first.board_audit.pdn_cavity);
    const auto& report = *first.board_audit.pdn_cavity;
    INFO(report.ac_reason);
    INFO(report.step_reason);
    REQUIRE(report.ac);
    const auto& ac = *report.ac;
    REQUIRE(ac.method == "rectangle");
    REQUIRE(ac.modes.size() == 4);
    for (const auto& [mode, hz] : ac.modes) {
        const double m = mode[0]-'0', n = mode[2]-'0';
        REQUIRE(hz == Approx(299792458.0/4*std::hypot(m/0.120, n/0.075)).epsilon(0.02));
    }
    REQUIRE(ac.sweep.front().hz == 0);
    REQUIRE(ac.sweep.back().hz == 1.5e9);
    REQUIRE(ac.sweep.front().z21.real() == Approx(0.01));
    REQUIRE(ac.sweep.front().z11.real() > ac.sweep.front().z21.real());
    REQUIRE(ac.sweep.back().z11 != ac.sweep.back().z21);
    REQUIRE(ac.target_ohm == Approx(0.0825));
    REQUIRE(ac.above_target > 0);
    REQUIRE_FALSE(ac.peaks.empty());
    REQUIRE(ac.peaks.front().branch == "C1");
    REQUIRE(report.step);
    const auto& step = *report.step;
    // The 1 GHz PEX circuit has a different mesh from the fixed near.cir.
    // See the ngspice refinements in the item 407 sweep.
    REQUIRE(-step.dv_min == Approx(3.3 - 2.606692).epsilon(0.02));
    REQUIRE(step.dv_max == Approx(3.927411 - 3.3).epsilon(0.02));
    REQUIRE(step.pex_hz == 1e9);
    REQUIRE(step.max_step_s < 2e-12);
    REQUIRE(step.refinement_error_v < 0.002);
    REQUIRE(step.confirmation_s == Approx(300e-9));
    REQUIRE_FALSE(step.settling_s);
    REQUIRE_FALSE(step.settling_reason.empty());
    REQUIRE(step.lower_margin_v == Approx(0.165 + step.dv_min));
    REQUIRE(step.upper_margin_v == Approx(0.165 - step.dv_max));
    const auto second = run_unified_board_audit(pcb, nullptr, opt);
    const auto json = format_unified_audit_json(first);
    const auto html = render_unified_audit_html(first);
    REQUIRE(json == format_unified_audit_json(second));
    REQUIRE(html == render_unified_audit_html(second));
    REQUIRE(json.find("\"pdn_cavity\"") != std::string::npos);
    REQUIRE(html.find("Anti-resonance peaks") != std::string::npos);
    REQUIRE(json.find("\"settling_status\":\"unconfirmed\"") != std::string::npos);
    REQUIRE(json.find("\"settling_s\":null") != std::string::npos);
    REQUIRE(html.find("Settling unconfirmed") != std::string::npos);
    REQUIRE(html.find("Lower margin") != std::string::npos);
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(format_pdn_cavity_json(report)).parse(parsed, error));
    REQUIRE_FALSE(run_unified_board_audit(pcb).board_audit.pdn_cavity);
}

TEST_CASE("PEX step is sensitive to capacitor population and distance", "[item407]") {
    auto text = fixture("rail.kicad_pcb");
    const auto opt = options();
    const auto near_cap = check(read_kicad_pcb(text), opt);
    text.replace(text.find("(at 12 15)"), 10, "(at 42 15)");
    const auto far_cap = check(read_kicad_pcb(text), opt);
    text.erase(text.find("(footprint \"Capacitor"), text.find("(zone ")-text.find("(footprint \"Capacitor"));
    const auto no_cap = check(read_kicad_pcb(text), opt);
    INFO(near_cap.step_reason << far_cap.step_reason << no_cap.step_reason);
    REQUIRE(near_cap.step);
    REQUIRE(far_cap.step);
    REQUIRE(no_cap.step);
    REQUIRE(near_cap.step->dv_min > far_cap.step->dv_min);
    REQUIRE(near_cap.step->dv_min > no_cap.step->dv_min);
}

TEST_CASE("Plane mesh excludes the KiCad cutout and rejects isolated islands", "[item407]") {
    auto text = fixture("rail.kicad_pcb");
    text.insert(text.find("(filled_polygon"), "(polygon (pts (xy 45 22.5) (xy 75 22.5) (xy 75 52.5) (xy 45 52.5)))\n");
    auto opt = options();
    opt.board_audit.pdn_cavity = parse_pdn_cavity("+3V3=U1.1:U2.1:1550");
    auto pcb = read_kicad_pcb(text);
    const auto r = check(pcb, opt);
    INFO(r.ac_reason);
    REQUIRE(r.ac);
    REQUIRE(r.ac->method == "mesh");
    // Hz from Meep 1.36.0 at 24 cells per 15 mm. See the item 407 sweep.
    const std::vector<double> reference{512677603.516, 845771447.448, 1157559173.619, 1291590961.232, 1500502851.524};
    REQUIRE(r.ac->modes.size() == reference.size());
    for (std::size_t i = 0; i < reference.size(); ++i)
        REQUIRE(r.ac->modes[i].second == Approx(reference[i]).epsilon(0.10));
    REQUIRE_FALSE(r.step);
    REQUIRE(r.step_reason.find("rise time") != std::string::npos);
    pcb.zones.front().cutouts_um = {{{60000,0},{80000,0},{80000,75000},{60000,75000}}};
    REQUIRE(check(pcb, opt).ac_reason.find("disconnected") != std::string::npos);
}

TEST_CASE("Pulse refinement separates the fixed circuit from the output interval", "[item407]") {
    const auto original = fixture("near.cir");
    for (const auto* dt : {"1.0416666666666666e-11", "6.9444444444444442e-12", "5.2083333333333331e-12",
                           "4.1666666666666668e-12", "3.8461538461538464e-12"}) {
        auto deck = original;
        deck.replace(deck.find(".tran ")+6, deck.find(" 3.700000")-deck.find(".tran ")-6, dt);
        CAPTURE(dt);
        const auto sim = simulate_spice_pulse(deck, 3.135, 3.465);
        // Fixed mesh, ngspice 42, 31.25 fs maximum step.
        REQUIRE(sim.minimum == Approx(2.591126).margin(0.003));
        REQUIRE(sim.maximum == Approx(3.992483).margin(0.003));
        REQUIRE_FALSE(sim.settling_s);
        REQUIRE_FALSE(sim.reason.empty());
    }
    auto extended = original;
    extended.replace(extended.find("3.700000"), extended.find("\n.probe")-extended.find("3.700000"), "4.5e-7");
    const auto sim = simulate_spice_pulse(extended, 3.135, 3.465);
    REQUIRE_FALSE(sim.settling_s);
    REQUIRE(sim.minimum == Approx(2.591126).margin(0.003));
}

TEST_CASE("A final-sample crossing does not establish settling", "[item407]") {
    const std::string deck = "I1 0 out PULSE(0 1 0 1 1 1 20)\nR1 out 0 1\nC1 out 0 1\n.tran 0.1 10\n.probe out\n.end\n";
    const double release = (1-std::exp(-1.0))*(1-std::exp(-2.0));
    const auto late = simulate_spice_pulse(deck, -1, release*std::exp(-7.0)*1.00001);
    REQUIRE_FALSE(late.settling_s);
    REQUIRE(late.reason.find("confirmation") != std::string::npos);
    const auto early = simulate_spice_pulse(deck, -1, 0.1);
    REQUIRE(early.settling_s);
    REQUIRE(*early.settling_s == Approx(std::log(release/0.1)).margin(early.max_step_s));
    REQUIRE(early.guard_s == Approx(3.5));
    REQUIRE(simulate_spice_pulse(deck, -1, 1).settling_s == 0);
    auto excessive = deck;
    excessive.replace(excessive.find(".tran 0.1"), 9, ".tran 1e-10");
    REQUIRE_THROWS_WITH(simulate_spice_pulse(excessive, -1, 1),
                        "Pulse convergence not established within the sample or matrix work limit.");
    const auto a = simulate_spice("I1 0 out PULSE(0 1 0 1 1 1 4)\nR1 out 0 1\nC1 out 0 1\n.tran 1 1.5\n.probe out\n.end\n");
    REQUIRE(a.json.find("backward-euler") != std::string::npos);
    REQUIRE(a.probes.front().samples[1].real() == Approx(0.5));
}

TEST_CASE("The AC sweep limit cannot select the transient mesh or step", "[item407]") {
    const auto pcb = read_kicad_pcb(fixture("rail.kicad_pcb"));
    auto opt = options();
    const auto base = check(pcb, opt);
    REQUIRE(base.step);
    for (double f : {1e9, 1.25e9, 1.75e9, 1.875e9, 2e9}) {
        opt.board_audit.pdn_cavity->f_max_hz = f;
        auto r = check(pcb, opt);
        REQUIRE(r.ac);
        REQUIRE(r.ac->sweep.back().hz == f);
        REQUIRE(r.step);
        REQUIRE(r.step->deck == base.step->deck);
        REQUIRE(r.step->dv_min == base.step->dv_min);
        REQUIRE(r.step->dv_max == base.step->dv_max);
    }
    opt.board_audit.pdn_cavity->hold_s = 1;
    auto r = check(pcb, opt);
    REQUIRE_FALSE(r.step);
    REQUIRE(r.step_reason.find("sample limit") != std::string::npos);
}

TEST_CASE("A load without a copper path has no PEX margin or AC result", "[item407]") {
    auto pcb = read_kicad_pcb(fixture("rail.kicad_pcb"));
    pcb.footprints.front().pads.front().copper_layers = {"B.Cu"};
    const auto r = check(pcb, options());
    REQUIRE(r.ac_reason.find("No path") != std::string::npos);
    REQUIRE(r.step_reason.find("no DC path") != std::string::npos);
}

TEST_CASE("Incomplete and invalid cavity inputs cannot produce a verdict", "[item407]") {
    for (const auto* bad : {"bad", "n=a:b", "n=a.1:a.1", "n=a.1:b.1:nan", "n=a.1:b.1:3:1",
                            "n=a.1:b.1:200:10:1:3:2", "n=a.1:b.1:1:0:3:1:2"})
        REQUIRE_THROWS_AS(parse_pdn_cavity(bad), std::invalid_argument);
    REQUIRE(parse_pdn_cavity("n=a.1:b.1").f_max_hz == 1e9);
    auto pcb = read_kicad_pcb(fixture("rail.kicad_pcb"));
    auto opt = options();
    auto& t = opt.board_audit.pdn_impedance->rail_targets.front();
    t.vrm_l_h.reset();
    const auto missing = check(pcb, opt);
    REQUIRE_FALSE(missing.ac);
    REQUIRE_FALSE(missing.step);
    REQUIRE(format_pdn_cavity_json(missing).find("unassessed") != std::string::npos);
    REQUIRE(render_pdn_cavity_html(missing).find("VRM resistance") != std::string::npos);
    t.vrm_l_h = 0;
    t.current_step_a.reset();
    const auto partial = check(pcb, opt);
    REQUIRE(partial.ac);
    REQUIRE_FALSE(partial.ac->target_ohm);
    REQUIRE_FALSE(partial.step);
    REQUIRE(render_pdn_cavity_html(partial).find("Target unassessed") != std::string::npos);
    REQUIRE(format_pdn_cavity_json(partial).find("\"target_ohm\":null") != std::string::npos);
    opt.board_audit.pdn_cavity->f_max_hz = -1;
    REQUIRE_THROWS_AS(check(pcb, opt), std::invalid_argument);
    opt.board_audit.pdn_cavity->f_max_hz = 1e9;
    auto unknown = fixture("rail.kicad_pcb");
    unknown.replace(unknown.find("\"1u\""), 4, "\"TBD\"");
    const auto skipped = check(read_kicad_pcb(unknown), opt);
    REQUIRE(skipped.ac_reason.find("capacitance") != std::string::npos);
    REQUIRE_FALSE(skipped.step);
    pcb.stackup.dielectrics.front().loss_tangent.reset();
    REQUIRE(check(pcb, opt).ac_reason.find("Df") != std::string::npos);
    std::ostringstream out, err;
    REQUIRE(run_cli({"--pdn-cavity", "invalid"}, out, err) != 0);
    REQUIRE(run_cli({"--pdn-cavity"}, out, err) != 0);
    REQUIRE(run_cli({"--pcb-in", folder+"rail.kicad_pcb", "--plan", folder+"plan.json",
                     "--pdn-cavity", "+3V3=U1.1:U2.1"}, out, err) == 0);
    REQUIRE(out.str().find("pdn_rails=1") != std::string::npos);
}
}  // namespace
