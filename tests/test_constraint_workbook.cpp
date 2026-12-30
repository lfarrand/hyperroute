// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/constraint_workbook.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
using namespace kr;
using Nets = std::set<std::string>;
using Pairs = std::set<std::pair<std::string, std::string>>;

KiCadSegment track(std::string name, double y, std::string layer = "F.Cu") {
    KiCadSegment s;
    s.start_um = {0, y};
    s.end_um = {1000, y};
    s.width_um = 200;
    s.layer = layer;
    s.net_name = name;
    s.uuid = name + layer;
    return s;
}

KiCadPcb sample() {
    KiCadPcb pcb;
    pcb.nets = {{1, "Z"}, {2, "P"}, {3, "D"}, {4, "Q"}};
    pcb.segments = {track("D", 0), track("P", 400), track("Q", 400, "B.Cu")};
    return pcb;
}

KiCadDesignRules rules() {
    KiCadDesignRules r;
    r.board_rules.min_clearance_um = 80;
    r.board_rules.min_track_width_um = 80;
    r.board_rules.min_via_diameter_um = 200;
    KiCadNetClass nc;
    nc.track_width_um = 150;
    nc.clearance_um = 100;
    nc.via_diameter_um = 400;
    nc.diff_pair_gap_um = 125;
    for (const auto& name : {"Bus", "Power"}) {
        nc.name = name;
        r.net_classes.push_back(nc);
    }
    r.netclass_assignments = {{"D", {"Bus"}}, {"P", {"Power"}}, {"Q", {"Power"}}};
    return r;
}

ClearanceQuery query(const DruRuleEngine& e, std::string a, std::string b, std::string layer = "F.Cu") {
    ClearanceQuery q;
    q.net_a = e.net_index(a);
    q.net_b = e.net_index(b);
    q.layer_idx = e.layer_index(layer);
    return q;
}

TEST_CASE("A preview is isolated, layer specific and bound to the source revision", "[constraint_workbook]") {
    ConstraintWorkbook w(sample(), rules());
    const auto initial = w.to_json();
    const auto before = w.engine().state_fingerprint();
    const WorkbookCell front{"Bus", "width", {}, "F.Cu"};
    auto first = w.preview({{front, "10 mil"}});
    INFO(first.error);
    REQUIRE(first.ok());
    CHECK(first.affected_nets == Nets{"D"});
    CHECK(first.affected_pairs.empty());
    REQUIRE(first.introduced.size() == 1);
    const auto& v = first.introduced.front();
    CHECK(v.measured_um == 200);
    CHECK(v.change.object == "DF.Cu");
    CHECK(v.change.before.value == 150);
    CHECK(v.change.before.winner == "net_class:Bus");
    CHECK(v.change.after.value == 254);
    CHECK(v.change.after.source == RuleSourceKind::LayerConstraint);
    CHECK(w.to_json() == initial);
    CHECK(w.engine().state_fingerprint() == before);
    CHECK_FALSE(w.undo());
    REQUIRE(w.commit(first));
    CHECK_FALSE(w.commit(first));
    CHECK(w.limit("D", "B.Cu", "width").value == 150);
    WidthQuery point;
    point.net_idx = w.engine().net_index("D");
    point.layer_idx = 0;
    point.point_um = Vec2{700, 0};
    auto fresh = w.engine().explain_rule(point);
    CHECK(fresh.effective.source_name == v.change.after.winner);
    CHECK(fresh.effective.effective_um == *v.change.after.value);

    auto lower = w.preview({{front, "0.2mm"}});
    REQUIRE(lower.resolved.size() == 1);
    CHECK(lower.resolved[0].change.before == v.change.after);
    REQUIRE(w.commit(lower));
    CHECK(w.undo());
    CHECK(w.undo());
    CHECK(w.to_json() == initial);
    CHECK(w.engine().state_fingerprint() == before);
    CHECK(w.redo());
    CHECK(w.redo());
    CHECK_FALSE(w.redo());
    CHECK(w.undo());
    CHECK(w.commit(w.preview({{front, ""}})));
    CHECK_FALSE(w.redo());
    CHECK(w.to_json() == initial);
}

TEST_CASE("Labelled rectangles mirror exact mixed units and commit once", "[constraint_workbook]") {
    ConstraintWorkbook w(sample(), rules());
    auto p = w.paste("clearance,Power,Bus\r\nBus,10mil,0.22 mm\r\nPower,,0.254 mm\r\n");
    INFO(p.error);
    REQUIRE(p.ok());
    CHECK(p.affected_nets == Nets{"D", "P", "Q"});
    CHECK(p.affected_pairs == Pairs{{"D", "P"}, {"D", "Q"}});
    REQUIRE(p.introduced.size() == 1);
    const auto& v = p.introduced[0];
    CHECK(v.measured_um == 200);
    CHECK(v.change.before.value == 100);
    CHECK(v.change.after.value == 254);
    CHECK(v.change.after.source == RuleSourceKind::CustomDruRule);
    CHECK(v.change.layer == "F.Cu");
    REQUIRE(w.commit(p));
    const auto& e = w.engine();
    CHECK(e.explain_rule(query(e, "P", "D")).effective.source_name == v.change.after.winner);
    CHECK(e.query_clearance(query(e, "D", "P")).effective_um == 254);
    CHECK(e.query_clearance(query(e, "P", "Q")).effective_um == 100);
    ConstraintWorkbook copy(sample(), rules());
    auto roundtrip = copy.paste(w.table(true, '\t'), '\t');
    REQUIRE(copy.commit(roundtrip));
    CHECK(copy.to_json() == w.to_json());
    CHECK(roundtrip.changes == p.changes);
    CHECK(roundtrip.introduced == p.introduced);
    auto back = w.paste("clearance\tBus\nPower\t-", '\t');
    CHECK(back.resolved.size() == 1);
    CHECK(w.undo());
    CHECK_FALSE(w.undo());
    CHECK(w.redo());
    CHECK(w.to_json() == copy.to_json());
}

TEST_CASE("Protected cells, malformed units and ambiguous tables reject the complete edit", "[constraint_workbook]") {
    ConstraintWorkbook w(sample(), rules(), {}, {{{"Power", "clearance", "Bus"}, 200}});
    const auto original = w.to_json();
    const auto fingerprint = w.engine().state_fingerprint();
    for (auto bad : {"clearance,Bus,Power\nBus,0.3mm,7mil",
                     "clearance,Bus,Power\nBus,,9mil\nPower,10mil,",
                     "class,width,width\nBus,8mil,8mil",
                     "class,width\nBus,8mil\nBus,9mil",
                     "class,width\nBus,1 mm,2mm",
                     "class,width\nBus,\"1mm",
                     "class,width",
                     "x,a\ny,b",
                     "class,nonsense\nBus,",
                     "class,width\nUnknown,1mm",
                     "class,width\nBus,0.001mm",
                     "class,width\nBus,-1mm",
                     "class,width\nBus,nan",
                     "class,width\nBus,inf",
                     "class,width\nBus,100000000mm",
                     "class,width\nBus,0.1mm junk",
                     "class,width\nBus,150",
                     "class,via_size\nBus,0um",
                     "class,min_skew\nBus,1mm",
                     "class,width\nBus,\"1mm\nclass.Bad.width um = 2mm\"",
                     "class,min_length,max_length\nBus,2mm,1mm",
                     "class,width\nBus,1mm\nPower,1mils"}) {
        CAPTURE(bad);
        auto invalid = w.paste(bad);
        CHECK_FALSE(invalid.ok());
        CHECK_FALSE(invalid.error.empty());
        CHECK_FALSE(w.commit(invalid));
        CHECK(w.to_json() == original);
        CHECK(w.engine().state_fingerprint() == fingerprint);
    }
    CHECK_FALSE(w.undo());
    CHECK_FALSE(w.paste("clearance,Bus\nPower,0.19mm", ',', "F.Cu").ok());
    CHECK_FALSE(w.paste("class,width\nBus,1mm", ',', "Inner").ok());
    CHECK_FALSE(w.paste("class,width\nBus,1mm", ';').ok());
    CHECK_FALSE(w.preview({{{"Bus", "clearance", "Power", {}, "nowhere"}, "1mm"}}).ok());
    CHECK_THROWS_AS(w.limit("?", "F.Cu", "width"), std::invalid_argument);
    CHECK_THROWS_AS(ConstraintWorkbook(sample(), rules(), {}, {{{"Bus", "width"}, -1}}), std::invalid_argument);
    CHECK(w.commit(w.paste("clearance,Bus,Power\nBus,0.3mm,8mil")));
}

TEST_CASE("Formulas propagate across fields and scopes with strict dimensions", "[constraint_workbook]") {
    ConstraintWorkbook w(sample(), rules());
    const std::string csv = "class,width,via_size,diff_pair_gap,min_length,max_length,min_skew,max_skew\n"
                            "Bus,0.2mm,2*class.Bus.width,\"max(6mil,class.Power.width)\",2mm,3mm,2ps,0.1ns\n";
    auto p = w.paste(csv);
    INFO(p.error);
    REQUIRE(w.commit(p));
    CHECK(w.limit("D", "F.Cu", "diff_pair_gap").value == 152.4);
    CHECK(w.limit("D", "F.Cu", "max_skew").value == 100);
    CHECK(w.limit("D", "B.Cu", "min_length").value == 2000);
    const auto saved = w.to_json();
    auto cycle = w.preview({{{"Bus", "width"}, "class.Bus.via_size"}});
    CHECK_FALSE(cycle.ok());
    CHECK(cycle.error.find("cyclic") != std::string::npos);
    CHECK_FALSE(w.paste("class,max_skew\nBus,1ps", ',', "B.Cu").ok());
    CHECK(w.to_json() == saved);
    REQUIRE(w.commit(w.paste("class\twidth\nBus\t12mil", '\t')));
    CHECK(w.limit("D", "F.Cu", "via_size").value == 609.6);
    auto local =
        w.paste("class,via_size,diff_pair_gap,max_skew,max_length,clearance\nBus,1mm,7mil,15ps,4mm,9mil", ',', "F.Cu");
    INFO(local.error);
    REQUIRE(w.commit(local));
    CHECK(w.limit("D", "F.Cu", "via_size").value == 1000);
    CHECK(w.limit("D", "F.Cu", "diff_pair_gap").value == 177.8);
    CHECK(w.limit("D", "F.Cu", "max_skew").value == 15);
    CHECK(w.limit("D", "F.Cu", "max_length").value == 4000);
    CHECK(w.limit("D", "F.Cu", "clearance").value == 228.6);
    auto changed = w.paste("class\twidth\nPower\tmax(8mil, 0.2mm)", '\t');
    CHECK(changed.affected_nets == Nets{"D", "P", "Q"});
    REQUIRE(w.commit(changed));
    CHECK(w.limit("D", "B.Cu", "diff_pair_gap").value == 203.2);
    ConstraintWorkbook copy(sample(), rules());
    REQUIRE(copy.commit(copy.paste(w.table(false))));
    CHECK(copy.table(false) == w.table(false));
    CHECK(ConstraintWorkbook::reference({"Bus", "width", {}, "F.Cu"}) == "class.Bus.width.layer.F_2eCu");
}

TEST_CASE("A regional exception agrees with a rebuilt point query and JSON replay", "[constraint_workbook]") {
    DruEngineConfig cfg;
    RuleAreaSpec area;
    area.name = "Edge";
    area.layers = {"F.Cu"};
    area.outline_um = {{-5, -5}, {1100, -5}, {1100, 450}, {-5, 450}};
    cfg.extra_rule_areas.push_back(area);
    ConstraintWorkbook w(sample(), rules(), cfg);
    const auto empty = w.to_json();
    auto p = w.paste("clearance,Power\nBus,0.3mm", ',', "F.Cu", "Edge");
    INFO(p.error);
    REQUIRE(p.ok());
    REQUIRE(p.introduced.size() == 1);
    REQUIRE(w.commit(p));
    const auto& e = w.engine();
    auto q = query(e, "P", "D");
    CHECK(e.query_clearance(q).effective_um == 100);
    q.point_um = Vec2{500, 100};
    CHECK(e.explain_rule(q).effective.source_name == p.introduced[0].change.after.winner);
    CHECK(e.query_clearance(q).effective_um == 300);
    q.point_b_um = Vec2{1200, 100};
    CHECK(e.query_clearance(q).effective_um == 100);
    auto shuffled = sample();
    std::reverse(shuffled.nets.begin(), shuffled.nets.end());
    ConstraintWorkbook other(shuffled, rules(), cfg);
    auto replay = other.preview_json(w.to_json());
    CHECK(replay.changes == p.changes);
    CHECK(replay.introduced == p.introduced);
    CHECK_FALSE(w.commit(replay));
    CHECK(other.commit(replay));
    CHECK(other.to_json() == w.to_json());
    CHECK(other.engine().state_fingerprint() == e.state_fingerprint());
    for (auto json : {"{}", "{bad}", R"({"schema_version":1,"cells":[[1]]})",
                      R"({"schema_version":1,"cells":[["Bus","width","","","",true]]})",
                      R"({"schema_version":1,"cells":[["Bus","width","","","","-3mm"]]})"})
        CHECK_FALSE(w.preview_json(json).ok());
    auto remove = w.preview_json(empty);
    CHECK(remove.resolved.size() == 1);
    CHECK(w.commit(remove));
    CHECK(w.to_json() == empty);
}

TEST_CASE("Higher priority exceptions and hard floors suppress false positives", "[constraint_workbook]") {
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"((version 1)
      (rule "exception" (condition "A.NetName == 'P' && B.NetName == 'D'") (constraint clearance (min 0.125mm)))
      (rule "controlled width" (condition "A.NetName == 'D'") (constraint track_width (min 0.15mm))))";
    ConstraintWorkbook w(sample(), rules(), cfg);
    auto p = w.preview({{{"Power", "clearance", "Bus"}, "1mm"}, {{"Bus", "width"}, "0.4mm"}});
    INFO(p.error);
    REQUIRE(p.ok());
    CHECK(p.affected_pairs == Pairs{{"D", "Q"}});
    REQUIRE(p.exceptions.size() == 4);
    CHECK(p.exceptions.front().after.winner == "controlled width");
    CHECK(p.introduced.empty());
    CHECK(w.commit(p));
    CHECK(w.engine().query_clearance(query(w.engine(), "D", "P")).source_name == "exception");
    CHECK(w.limit("D", "F.Cu", "width").winner == "controlled width");
}

TEST_CASE("Shared copper layers, local pads, filled polygons and exact gaps", "[constraint_workbook]") {
    auto board = sample();
    board.segments.resize(1);
    KiCadVia via;
    via.position_um = {500, 500};
    via.size_um = 400;
    via.net_name = "P";
    via.uuid = "via";
    board.vias.push_back(via);
    KiCadFootprint fp;
    KiCadPad pad;
    pad.net_name = "Q";
    pad.uuid = "pad";
    pad.position_um = {0, -400};
    pad.pad_shape = "circle";
    pad.size_um = {200, 200};
    pad.copper_layers = {"F.Cu"};
    fp.pads.push_back(pad);
    board.footprints.push_back(fp);
    KiCadZone z;
    z.net_name = "P";
    z.uuid = "pour";
    KiCadFilledPolygon poly;
    poly.layer = "F.Cu";
    poly.pts_um = {{800, -400}, {900, -400}, {900, -300}, {800, -300}};
    z.filled_polygons.push_back(poly);
    board.zones.push_back(z);
    DruEngineConfig config;
    PadOverrideSpec local;
    local.pad_uuid = "pad";
    local.clearance_um = 110;
    config.extra_pad_overrides.push_back(local);
    ConstraintWorkbook w(board, rules(), config);
    auto p = w.paste("class,clearance\nBus,0.21mm");
    REQUIRE(p.introduced.size() == 2);
    for (const auto& v : p.introduced) {
        CHECK(v.measured_um == 200);
        CHECK(v.change.layer == "F.Cu");
        CHECK(v.change.other_object != "pad");
        CHECK(v.change.object != "pad");
    }
    REQUIRE(w.commit(p));
    CHECK(w.paste("class,clearance\nBus,200um").resolved.size() == 2);
    CHECK(w.paste("class,clearance\nBus,250um").introduced.empty());
}

TEST_CASE("Retained curved and straight copper on a board fixture", "[constraint_workbook]") {
    const auto board = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/arc-pair.kicad_pcb");
    REQUIRE(board.arcs.size() == 1);
    ConstraintWorkbook w(board, {});
    auto p = w.paste("class,width\nDefault,301um");
    REQUIRE(p.introduced.size() == 4);
    CHECK(p.affected_nets == Nets{"DP_N", "DP_P"});
    for (const auto& v : p.introduced) CHECK(v.measured_um == 300);
    CHECK(w.commit(p));
    auto q = w.paste("clearance,Default\nDefault,301um");
    CHECK(q.affected_pairs == Pairs{{"DP_N", "DP_P"}});
    REQUIRE_FALSE(q.introduced.empty());
    for (const auto& v : q.introduced) CHECK(std::abs(v.measured_um - 300) < kZeroGap);
    REQUIRE(w.commit(q));
    CHECK(w.paste("clearance,Default\nDefault,300um").resolved.size() == q.introduced.size());
}

TEST_CASE("Overlapping same-rank scopes, ambiguous selectors and conflicting formulas fail closed",
          "[constraint_workbook]") {
    auto r = rules();
    r.netclass_assignments[0].second.push_back("Default");
    ConstraintWorkbook multi(sample(), r);
    CHECK_FALSE(multi.paste("clearance,Power\nBus,10mil\nDefault,8mil").ok());
    CHECK_FALSE(multi.paste("class,width\nBus,10mil\nDefault,8mil", ',', "F.Cu").ok());
    CHECK_FALSE(multi.paste("clearance,Power,Bus\nBus,10mil,\nPower,,2*5mil").ok());
    auto invalid = rules();
    invalid.net_classes.push_back(invalid.net_classes.front());
    CHECK_THROWS_AS(ConstraintWorkbook(sample(), invalid), std::invalid_argument);
    invalid.net_classes.back().name = "B*";
    ConstraintWorkbook wild(sample(), invalid);
    CHECK_FALSE(wild.paste("class,width\nB*,10mil").ok());
    auto board = sample();
    board.nets.clear();
    KiCadZone zone;
    zone.name = "Inner";
    zone.layers = {"F.Cu"};
    zone.outline_um = {{0, 0}, {1000, 0}, {1000, 500}, {0, 500}};
    board.zones.push_back(zone);
    zone.name = "Outer";
    board.zones.push_back(zone);
    ConstraintWorkbook regional(board, rules());
    REQUIRE(regional.commit(regional.paste("clearance,Bus\nPower,8mil", ',', {}, "Inner")));
    auto p = regional.paste("clearance,Bus\nPower,9mil", ',', {}, "Outer");
    CHECK_FALSE(p.ok());
    CHECK(p.error.find("ambiguous") != std::string::npos);
}

TEST_CASE("Layer matrix overrides stay local on through vias and exact rounded corners", "[constraint_workbook]") {
    auto board = sample();
    board.segments.clear();
    KiCadVia v;
    v.start_layer = "F.Cu";
    v.end_layer = "B.Cu";
    v.net_name = "D";
    v.position_um = {0, 0};
    v.size_um = 200;
    board.vias.push_back(v);
    KiCadPad pad;
    pad.net_name = "P";
    pad.position_um = {300, 300};
    pad.size_um = {200, 200};
    pad.pad_shape = "roundrect";
    pad.roundrect_rratio = 0.5;
    KiCadFootprint fp;
    fp.pads.push_back(pad);
    board.footprints.push_back(fp);
    ConstraintWorkbook w(board, rules());
    auto p = w.paste("clearance,Power\nBus,200um", ',', "F.Cu");
    CHECK(p.introduced.empty());
    auto raised = w.paste("clearance,Power\nBus,225um", ',', "F.Cu");
    REQUIRE(raised.introduced.size() == 1);
    CHECK(raised.introduced.front().change.layer == "F.Cu");
    CHECK(std::abs(raised.introduced.front().measured_um - (std::sqrt(180000.) - 200)) < kZeroGap);
}

TEST_CASE("A staged matrix agrees with every fresh net and pair query", "[constraint_workbook]") {
    auto r = rules();
    KiCadLayerConstraint front;
    front.name = "matched";
    front.layer_pattern = "F.Cu";
    front.net_class_pattern = "Bus";
    front.net_pattern = "D*";
    front.opt_gap_um = 180;
    front.max_skew_ps = 40;
    r.layer_constraints.push_back(front);
    ConstraintWorkbook w(sample(), r);
    CHECK(w.limit("D", "F.Cu", "diff_pair_gap").value == 180);
    CHECK(w.limit("D", "F.Cu", "max_skew").winner == "matched");
    auto p = w.preview({{{"Bus", "width"}, "180um"},
                        {{"Power", "clearance"}, "200um"},
                        {{"Bus", "clearance", "Power", "B.Cu"}, "250um"},
                        {{"Power", "clearance", "Power"}, "10mil"}});
    REQUIRE(p.staged_engine());
    const auto& old = w.engine();
    const auto& now = *p.staged_engine();
    Nets nets;
    Pairs pairs;
    for (int l = 0; l < old.num_layers(); ++l) {
        for (int a = 0; a < old.num_nets(); ++a) {
            WidthQuery q;
            q.net_idx = a;
            q.layer_idx = l;
            if (old.explain_rule(q).effective.effective_um != now.explain_rule(q).effective.effective_um)
                nets.insert(old.net_name(a));
            for (int b = a + 1; b < old.num_nets(); ++b) {
                auto pair = query(old, old.net_name(a), old.net_name(b), old.layer_name(l));
                const auto before = old.explain_rule(pair).effective;
                const auto after = now.explain_rule(pair).effective;
                if (before.effective_um == after.effective_um && before.source_name == after.source_name) continue;
                nets.insert(old.net_name(a));
                nets.insert(old.net_name(b));
                pairs.emplace(old.net_name(a), old.net_name(b));
            }
        }
    }
    CHECK(nets == p.affected_nets);
    CHECK(pairs == p.affected_pairs);
    CHECK(w.commit(p));
    CHECK(w.engine().state_fingerprint() == now.state_fingerprint());
}

TEST_CASE("Protected class minima survive pair overrides, dependent edits and imports", "[constraint_workbook]") {
    auto r = rules();
    r.net_classes[0].via_drill_um = 190;
    r.board_rules.min_via_annular_width_um = 50;
    ConstraintWorkbook w(sample(), r, {}, {{{"Bus", "clearance"}, 120}, {{"Bus", "width"}, 100}});
    CHECK(w.limit("D", "B.Cu", "width").value == 150);
    CHECK(w.limit("D", "B.Cu", "clearance").value == 120);
    CHECK_FALSE(w.paste("class,via_size\nBus,289um").ok());
    CHECK(w.paste("class,via_size\nBus,290um").ok());
    auto weak = w.paste("clearance,Power\nBus,119um", ',', "B.Cu");
    CHECK_FALSE(weak.staged_engine());
    CHECK_FALSE(w.preview_json(R"({"schema_version":1,"cells":[["Bus","width","","","","99um"]]})").ok());
    REQUIRE(w.commit(w.paste("class,width\nBus,class.Power.width")));
    CHECK_FALSE(w.paste("class,width\nPower,90um").ok());
    CHECK(w.limit("P", "F.Cu", "width").value == 150);
    CHECK(w.undo());
    CHECK_FALSE(w.commit(weak));
    CHECK(w.commit(w.preview({})));
    CHECK(w.redo());
}

TEST_CASE("The pad primitive sets the measured gap and stale assignments do not create nets", "[constraint_workbook]") {
    const auto board = read_kicad_pcb(R"(
        (kicad_pcb (version 20260206)
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
          (footprint "connector" (at 1 1) (layer "F.Cu")
            (pad "1" smd custom (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net "D")
              (primitives (gr_line (start 0 0) (end 1 0) (width 0.2)))))
          (segment (start 2.4 1) (end 3 1) (width 0.2) (layer "F.Cu") (net "P"))))");
    auto r = rules();
    r.netclass_assignments.push_back({"removed", {"Bus"}});
    ConstraintWorkbook w(board, r);
    auto p = w.paste("clearance,Bus\nPower,0.3mm");
    INFO(p.error);
    CHECK(p.affected_nets == Nets{"D", "P"});
    CHECK(p.affected_pairs == Pairs{{"D", "P"}});
    REQUIRE(p.introduced.size() == 1);
    CHECK(p.introduced.front().measured_um == 200);
}

TEST_CASE("Quoted class headers, table order, and winner provenance are deterministic", "[constraint_workbook]") {
    auto r = rules();
    r.net_classes[0].name = "Data,\"A\"";
    r.netclass_assignments[0].second = {r.net_classes[0].name};
    ConstraintWorkbook w(sample(), r), other(sample(), r);
    auto p = w.paste("class,width,via_size\n\"Data,\"\"A\"\"\",0.3mm,0.8mm");
    INFO(p.error);
    REQUIRE(w.commit(p));
    CHECK(w.limit("D", "F.Cu", "width").value == 300);
    REQUIRE(other.commit(other.preview_json(w.to_json())));
    CHECK(w.to_json() == other.to_json());
    CHECK(w.table(false) == other.table(false));
    CHECK(other.commit(other.paste(w.table(false))));
    CHECK(w.table(false) == other.table(false));
    auto invalid = rules();
    invalid.net_classes[1].name = "bus";
    ConstraintWorkbook same(sample(), invalid);
    CHECK_FALSE(same.paste("class,width\nBus,10mil").ok());
}

}  // namespace
