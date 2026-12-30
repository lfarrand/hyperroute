// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/ai_engineering_workflows.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace {
using namespace kr::ai_workflows;
using std::string;

const string board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (segment (start 4 5) (end 14 5) (width 0.25) (layer "F.Cu") (net "VBUS"))
 (footprint "Connector" (layer "F.Cu") (at 4 5)
  (property "Reference" "J1" (at 0 -2) (layer "F.SilkS"))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "VBUS"))
  (pad "2" smd rect (at 0 1) (size 1 1) (layers "F.Cu") (net "GND"))
  (pad "3" smd rect (at 0 2) (size 1 1) (layers "F.Cu") (net "H"))
  (pad "4" smd rect (at 0 3) (size 1 1) (layers "F.Cu") (net "L")))
 (footprint "Logic" (layer "F.Cu") (at 12 6)
  (property "Reference" "U1" (at 0 -2) (layer "F.SilkS"))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "D0"))
  (pad "2" smd rect (at 0 1) (size 1 1) (layers "F.Cu") (net "D1"))
  (pad "3" smd rect (at 0 2) (size 1 1) (layers "F.Cu") (net "P0"))
  (pad "4" smd rect (at 0 3) (size 1 1) (layers "F.Cu") (net "N0"))
  (pad "5" smd rect (at 0 4) (size 1 1) (layers "F.Cu") (net "P1"))
  (pad "6" smd rect (at 0 5) (size 1 1) (layers "F.Cu") (net "N1")))
 (footprint "Resistor" (layer "F.Cu") (at 9 2)
  (property "Reference" "R1" (at 0 -2) (layer "F.SilkS"))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "GND")))))";
const string sha = kr::input_sha256(board);
const Location anchor{"J1", "VBUS", 4000, 5000};

void exports(const auto& result) {
    const auto json = to_json(result);
    kr::detail::JsonValue root;
    string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("schema_version").int_val == 1);
    CHECK(root.obj_val.at("board_sha256").str_val == sha);
    CHECK(json == to_json(result));
    const auto html = to_html(result);
    CHECK(html == to_html(result));
    CHECK(html.find(sha) != string::npos);
    CHECK(html.find("<script") == string::npos);
    CHECK(html.find("https://") == string::npos);
}

std::vector<Measurement> clean(Discipline d, const kr::KiCadPcb&, std::string_view digest) {
    constexpr std::array values{50, 900, 600, 5100, 1800, 5200, 0, 0};
    constexpr std::array limits{100, 1000, 500, 5000, 2000, 5500, 0, 0};
    const auto i = static_cast<std::size_t>(d);
    return {{anchor, values[i], limits[i], Provenance::VerifiedBySolver, string(digest), "fixture run 9", 0}};
}

TEST_CASE("Eight independent pre-fab checks require current, located evidence", "[ai_workflows]") {
    const auto ok = run_red_team_review(board, anchor, clean);
    REQUIRE(ok.signoff_verdict == Verdict::ReadyForHumanReview);
    CHECK(ok.pass_count == 8);
    CHECK(ok.findings.size() == 8);
    exports(ok);

    auto incomplete = run_red_team_review(board, anchor, [](auto d, const auto& pcb, auto digest) {
        auto rows = clean(d, pcb, digest);
        if (d == Discipline::ConnectorAmpacity) rows.front().limit.reset();
        if (d == Discipline::CrystalStartupMargin) rows.clear();
        return rows;
    });
    CHECK(incomplete.signoff_verdict == Verdict::IncompleteUnassessed);
    CHECK(incomplete.unassessed_count == 2);
    CHECK(incomplete.pass_count == 6);
    for (const auto& f : incomplete.findings) {
        CHECK(f.evidence.board_sha256 == sha);
        CHECK(f.evidence.at == anchor);
        if (f.severity == Severity::Unassessed) CHECK(f.evidence.provenance == Provenance::Unassessed);
    }
    const auto skipped = run_red_team_review(board, anchor, {});
    CHECK(skipped.pass_count == 0);
    CHECK(skipped.unassessed_count == 8);
    exports(skipped);
    REQUIRE_THROWS_AS(run_red_team_review(board, {}, clean), std::invalid_argument);
}

TEST_CASE("Power trace budgets use board geometry and require thermal inputs", "[ai_workflows]") {
    TraceBudget load{anchor, 0, 1000, 35, 20, 25, 10};
    auto run = [&] {
        return run_red_team_review(board, anchor, [&](auto d, const auto& pcb, auto digest) {
            if (d == Discipline::PowerTree) return std::vector{assess_trace_drop(pcb, load)};
            return clean(d, pcb, digest);
        });
    };
    const auto rated = run();
    CHECK(rated.signoff_verdict == Verdict::HoldBlockers);
    CHECK(rated.findings.front().evidence.measured == 21);
    CHECK(rated.findings.front().evidence.provenance == Provenance::VerifiedBySolver);
    load.max_drop_mv = 21;
    CHECK(run().signoff_verdict == Verdict::ReadyForHumanReview);
    load.thickness_um = 0;
    CHECK(run().unassessed_count == 1);
    load.thickness_um = 35;
    load.at.net = "GND";
    CHECK(run().unassessed_count == 1);
    load.at = anchor;
    load.rise_c.reset();
    CHECK(run().signoff_verdict == Verdict::IncompleteUnassessed);
}

TEST_CASE("A connector overload precedes the located return-path warning", "[ai_workflows]") {
    const Location split{"U1", "P0", 12345, -501};
    const auto report = run_red_team_review(board, anchor, [&](auto d, const auto& pcb, auto digest) {
        auto rows = clean(d, pcb, digest);
        if (d == Discipline::ConnectorAmpacity)
            rows.front() = {anchor, 3100, 2000, Provenance::CitedDatasheet, sha, "J1 data & limits", 6};
        if (d == Discipline::ReturnPathContinuity)
            rows.front() = {split, 1, 0, Provenance::VerifiedBySolver, sha, "plane sweep", 0};
        return rows;
    }, [](const Finding&) { return "Check \"J1\"\n<script> & load"; });
    REQUIRE(report.signoff_verdict == Verdict::HoldBlockers);
    CHECK(report.critical_count == 1);
    CHECK(report.warning_count == 1);
    CHECK(report.pass_count == 6);
    const auto& first = report.findings.at(0);
    CHECK(first.severity == Severity::Critical);
    CHECK(first.evidence.at == anchor);
    CHECK(first.evidence.provenance == Provenance::CitedDatasheet);
    CHECK(report.findings.at(1).evidence.at == split);
    CHECK(report.findings.at(1).evidence.provenance == Provenance::VerifiedBySolver);
    CHECK(to_html(report).find("&lt;script&gt; &amp; load") != string::npos);
    exports(report);
}

TEST_CASE("Stale, unlocated and uncited evidence cannot promote a finding", "[ai_workflows]") {
    auto run = [](bool reverse) {
        return run_red_team_review(board, anchor, [=](auto d, const auto& pcb, auto digest) {
            auto m = clean(d, pcb, digest).front();
            if (d == Discipline::HotPlugOvershoot) m.measured = 5600;
            if (d == Discipline::PowerTree) m.board_sha256 = "stale";
            if (d == Discipline::ConnectorAmpacity) m.provenance = Provenance::CitedDatasheet;
            if (d == Discipline::DecouplingPlacement) m.at.ref = "C404";
            if (d == Discipline::CrystalStartupMargin) m.source.clear();
            if (d == Discipline::BomAndObsolescence) m.limit = 3;
            if (d == Discipline::ResetAndBootStraps) m.measured = -1;
            std::vector<Measurement> rows{m};
            if (d == Discipline::ReturnPathContinuity) {
                m.at.x_um = 35;
                rows.push_back(m);
            }
            if (reverse) std::ranges::reverse(rows);
            return rows;
        });
    };
    const auto result = run(false);
    CHECK(result.unassessed_count == 5);
    CHECK(result.critical_count == 2);
    CHECK(result.signoff_verdict == Verdict::HoldBlockers);
    CHECK(result.findings.front().severity == Severity::Blocker);
    CHECK(to_json(run(true)) == to_json(result));
    CHECK(to_html(run(true)) == to_html(result));
}

RoutingState baseline() {
    return {sha, {"D0", "D1", "P0", "N0"}, {"rules-v1", true, true, true, {{"gap", "J1", "F.Cu", 1, 2}}}};
}

TEST_CASE("Rank only independently verified repairs with no new DRC faults", "[ai_workflows]") {
    const auto before = baseline();
    const std::map<string, OpenNet> opens{{"D0", {910000, 75, "R1", true, {}}}};
    auto verify = [&](const Repair& repair) {
        auto after = before;
        after.open_nets.clear();
        if (repair.kind == RepairKind::WidenRoutingCorridor)
            after.drc.faults.insert({"gap", "U1", "F.Cu", 3, 4});
        if (repair.kind == RepairKind::AddMicroviaOrLayerChange) {
            after.open_nets = {"D1"};
            after.drc.faults.clear();
        }
        if (repair.kind == RepairKind::RelocateBlockingPassive) after.open_nets = {"D1", "P0", "N0"};
        return after;
    };
    auto r = plan_unblock_repairs(board, before, opens, {}, verify);
    REQUIRE(r.ranked.size() == 2);
    REQUIRE(r.rejected.size() == 1);
    CHECK(r.rejected.front().recovered_nets.size() == 4);
    CHECK(r.rejected.front().new_drc == 1);
    CHECK(r.rejected.front().drc_after == 2);
    CHECK(r.ranked[0].repair.kind == RepairKind::AddMicroviaOrLayerChange);
    CHECK(r.ranked[0].recovered_nets == std::vector<string>{"D0", "N0", "P0"});
    CHECK(r.ranked[0].new_drc == 0);
    CHECK(r.ranked[0].drc_after == 0);
    CHECK(r.ranked[0].drc_delta == -1);
    CHECK(r.ranked[1].recovered_nets.size() == 1);
    CHECK(r.ranked[1].new_drc == 0);
    CHECK(r.ranked[1].repair.steps.size() == 3);
    CHECK(to_json(r).find("\"drc_delta\":-1") != string::npos);
    exports(r);
    const auto unverified = plan_unblock_repairs(board, before, opens);
    CHECK(unverified.ranked.empty());
    CHECK(unverified.rejected.size() == 3);
    CHECK_FALSE(unverified.rejected.front().new_drc.has_value());
    exports(unverified);
}

TEST_CASE("Count-neutral DRC replacements, regressions and missing evidence fail closed", "[ai_workflows]") {
    auto before = baseline();
    std::map<string, OpenNet> opens{{"D0", {1, 45, "", false, {}}}};
    auto after = before;
    auto run = [&] { return plan_unblock_repairs(board, before, opens, {}, [&](const Repair&) { return after; }); };
    CHECK(run().rejected.at(0).rejection == "No open net recovered");
    after.open_nets = {"P1"};
    CHECK(run().rejected.at(0).rejection == "New open net");
    after.open_nets.clear();
    after.drc.faults = {{"gap", "J1", "F.Cu", 1, 3}};
    CHECK(run().rejected.at(0).new_drc == 1);
    after.drc.faults.clear();
    after.drc.rules_revision = "stale";
    CHECK(run().ranked.empty());
    after.drc = before.drc;
    after.drc.locks_preserved = false;
    CHECK(run().ranked.empty());
    opens.at("D0").conflict_ppm = 1000001;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    before.board_sha256 = "incorrect";
    CHECK_THROWS_AS(run(), std::invalid_argument);
}

TEST_CASE("Only contract-approved swaps enter trials, with stable conflict tie breaks", "[ai_workflows]") {
    const auto contract = kr::parse_swap_contract_json(R"({"schema_version":1,"groups":[
        {"name":"bank","type":"pins","ref":"U1","pins":["1","2"]},
        {"name":"pairs","type":"pairs","ref":"U1","pairs":[
            {"name":"a","p":"3","n":"4"},{"name":"b","p":"5","n":"6"}]}]})");
    const std::vector<kr::SwapMove> pins{{{"U1", "1"}, {"U1", "2"}}, {{"U1", "2"}, {"U1", "1"}}};
    const std::vector<kr::SwapMove> pairs{{{"U1", "3"}, {"U1", "5"}}, {{"U1", "4"}, {"U1", "6"}},
                                          {{"U1", "5"}, {"U1", "3"}}, {{"U1", "6"}, {"U1", "4"}}};
    const std::map<string, OpenNet> opens{{"D0", {100, 0, "", false, {pins, pins, {pins.front()}}}},
                                          {"P0", {900, 0, "", false, {pairs, pins}}}};
    auto run = [&](bool clear) {
        return plan_unblock_repairs(board, baseline(), opens, contract, [&](const Repair& repair) {
            auto result = baseline();
            result.open_nets.erase(repair.net);
            if (clear && repair.net == "D0") result.drc.faults.clear();
            return result;
        });
    };
    auto r = run(false);
    REQUIRE(r.ranked.size() == 2);
    CHECK(r.ranked.front().repair.kind == RepairKind::SwapDiffPairAssignment);
    CHECK(r.ranked.front().repair.moves == pairs);
    CHECK(r.ranked.back().repair.kind == RepairKind::SwapFpgaBankPins);
    CHECK(run(true).ranked.at(0).repair.net == "D0");
    exports(r);
}

Design design() {
    return {board, {{"VBUS", 5000}, {"GND", 0}, {"H", 5000}, {"L", 5000}}, {"D9"}, {}};
}

Insertion usb() {
    Insertion r;
    r.intent = Intent::AddUsbCEsdAndReversePolarity;
    r.anchor = "J1";
    r.input = "VBUS";
    r.ground = "GND";
    r.output = "VSAFE";
    r.references = {{"vbus_tvs", "D1"}, {"series_diode", "D2"}};
    r.zone = "within 2 mm of J1";
    r.keepout = "connector shell";
    r.width_um = 500;
    r.clearance_um = 200;
    return r;
}

// Synthetic catalogue records for the fixture only.
std::optional<Part> parts(std::string_view role) {
    Part p{"TEST-" + string(role), "5 V", string(role), "Test:SMD", "Fixture sheet", 3, 5000,
           {{"K", "1"}, {"A", "2"}}};
    if (role == "ldo") {
        p.pins = {{"IN", "1"}, {"GND", "2"}, {"OUT", "3"}};
        p.regulated_mv = 3300;
        p.value = "3.3 V";
    }
    if (role == "input_cap" || role == "output_cap") {
        p.value = "1 uF";
        p.pins = {{"P", "1"}, {"N", "2"}};
    }
    if (role == "supervisor") p.pins = {{"VDD", "1"}, {"GND", "2"}, {"RESET", "3"}};
    if (role == "can_tvs") p.pins = {{"H", "1"}, {"L", "2"}, {"GND", "3"}};
    return p;
}

TEST_CASE("USB-C input protection stages matched patches with one undo after approval", "[ai_workflows]") {
    auto live = design();
    auto r = usb();
    auto p = plan_codesign_insertion(live, r, parts);
    REQUIRE(p.refusal.empty());
    CHECK(p.human_approval_required);
    REQUIRE(p.schematic.symbols.size() == 2);
    REQUIRE(p.pcb.footprints.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& s = p.schematic.symbols[i];
        CHECK(s.ref == p.pcb.footprints[i].ref);
        CHECK(s.part.footprint == p.pcb.footprints[i].package);
        CHECK(s.nets == p.pcb.footprints[i].pads);
        CHECK_FALSE(s.part.mpn.empty());
        CHECK_FALSE(s.part.value.empty());
    }
    CHECK(p.schematic.symbols[0].nets == Connections{{"1", "VBUS"}, {"2", "GND"}});
    CHECK(p.schematic.symbols[1].nets == Connections{{"1", "VSAFE"}, {"2", "VBUS"}});
    CHECK(p.schematic.new_nets.at("VSAFE") == 5000);
    CHECK(p.pcb.width_um == 500);
    CHECK(p.pcb.clearance_um == 200);
    CHECK(p.pcb.zone == r.zone);
    CHECK(p.pcb.keepout == r.keepout);
    CHECK_FALSE(p.schematic.erc.empty());
    for (auto tool : {"ngspice", "KiCad ERC", "KiCad DRC"})
        CHECK(std::ranges::any_of(p.pcb.verification, [&](const auto& step) { return step.find(tool) != string::npos; }));
    exports(p);
    CHECK_FALSE(stage_insertion(live, r, parts, p, false));
    auto modified = p;
    modified.pcb.footprints.clear();
    CHECK_FALSE(stage_insertion(live, r, parts, modified, true));
    live.board += "\n";
    CHECK_FALSE(stage_insertion(live, r, parts, p, true));
    live.board = board;
    REQUIRE(stage_insertion(live, r, parts, p, true));
    CHECK_FALSE(stage_insertion(live, r, parts, p, true));
    CHECK(live.pending.size() == 1);
    live.domains["VBUS"] = 4500;
    CHECK(plan_codesign_insertion(live, r, parts).refusal.find("Pending voltage") != string::npos);
    live.domains["VBUS"] = 5000;
    live.domains["VSAFE"] = 5000;
    CHECK(plan_codesign_insertion(live, r, parts).refusal.find("Pending net") != string::npos);
    live.domains.erase("VSAFE");
    live.schematic_refs.insert("D1");
    CHECK(plan_codesign_insertion(live, r, parts).refusal.find("Pending RefDes") != string::npos);
    live.schematic_refs.erase("D1");
    r.output = "SAFE2";
    CHECK_FALSE(plan_codesign_insertion(live, r, parts).refusal.empty());
    live.board += "\n";
    CHECK_FALSE(plan_codesign_insertion(live, r, parts).refusal.empty());
    REQUIRE(live.undo());
    CHECK(live.pending.empty());
    CHECK_FALSE(live.undo());
}

TEST_CASE("No partial patch survives an unsafe insertion", "[ai_workflows]") {
    auto live = design();
    auto r = usb();
    Catalogue lookup = parts;
    auto refused = [&](std::string_view reason) {
        const auto p = plan_codesign_insertion(live, r, lookup);
        INFO(p.refusal);
        CHECK(p.refusal.find(reason) != string::npos);
        CHECK(p.schematic.symbols.empty());
        CHECK(p.pcb.footprints.empty());
        CHECK(p.schematic.new_nets.empty());
        CHECK_FALSE(stage_insertion(live, r, lookup, p, true));
        exports(p);
    };
    SECTION("3.3 V clamp on 12 V VBUS") {
        live.domains["VBUS"] = 12000;
        lookup = [](auto role) {
            auto p = parts(role);
            p->rated_mv = role == "vbus_tvs" ? 3300 : 15000;
            return p;
        };
        refused("Voltage domain mismatch at D1");
    }
    SECTION("existing PCB and schematic references and internal duplicates") {
        for (auto ref : {"J1", "D9", "D1", ""}) {
            r.references["series_diode"] = ref;
            refused("RefDes");
        }
    }
    SECTION("existing net") {
        r.output = "P0";
        refused("colliding net");
        r.output = "GND";
        refused("colliding net");
    }
    SECTION("missing inventory and placement rules") {
        lookup = {};
        refused("Unverified");
        r.zone.clear();
        refused("constraints");
        r.anchor = "J2";
        refused("Anchor");
    }
    SECTION("missing ground and missing or duplicate pin numbers") {
        live.domains.erase("GND");
        refused("ground");
        live = design();
        lookup = [](auto role) {
            auto p = parts(role);
            p->pins.erase("K");
            return p;
        };
        refused("Incomplete pinout");
        lookup = [](auto role) {
            auto p = parts(role);
            p->pins["K"] = "2";
            return p;
        };
        refused("duplicate pin");
    }
}

TEST_CASE("Rail, bus, reset and declarative blocks share preflight and export", "[ai_workflows]") {
    auto live = design();
    auto r = usb();
    r.references = {{"ldo", "U2"}, {"input_cap", "C1"}, {"output_cap", "C2"},
                    {"can_tvs", "D1"}, {"supervisor", "U3"}};
    auto plan = [&] { return plan_codesign_insertion(live, r, parts); };
    r.intent = Intent::AddDecoupledLdoRail;
    CHECK_FALSE(plan().refusal.empty());
    r.output_mv = 1800;
    CHECK_FALSE(plan().refusal.empty());
    r.output_mv = 3300;
    auto p = plan();
    REQUIRE(p.schematic.symbols.size() == 3);
    CHECK(p.schematic.new_nets.at("VSAFE") == 3300);
    exports(p);
    r.intent = Intent::AddResetSupervisor;
    CHECK(plan().schematic.symbols.at(0).nets.at("3") == "VSAFE");
    r.intent = Intent::AddCanTransceiverProtection;
    CHECK_FALSE(plan().refusal.empty());
    r.input = "H";
    r.output = "L";
    CHECK(plan().pcb.footprints.at(0).pads.at("2") == "L");
    r.intent = Intent::Custom;
    CHECK_FALSE(plan().refusal.empty());
    r.custom = {{"input_cap", "C3", {{"P", "H"}, {"N", "GND"}}},
                {"series_diode", "D7", {{"A", "H"}, {"K", "OUT"}}}};
    r.custom_nets = {{"OUT", 5000}};
    auto custom = plan();
    REQUIRE(custom.refusal.empty());
    exports(custom);
    std::ranges::reverse(r.custom);
    CHECK(to_json(custom) == to_json(plan()));
    CHECK(to_html(custom) == to_html(plan()));
    r.custom_nets["UNUSED"] = 100;
    CHECK_FALSE(plan().refusal.empty());
}
}  // namespace
