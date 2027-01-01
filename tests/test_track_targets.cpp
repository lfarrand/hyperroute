// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <locale>

#include "fixtures.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/routing_plan.hpp"
#include "route_checks.hpp"

using namespace kr;
using namespace krtest;

namespace {
Board channel(double half_gap) {
    BoardSpec spec;
    spec.layers = 1;
    spec.with_via = false;
    spec.width = 200;
    spec.clearance = 100;
    spec.comps = {{"SMD1", "U1", 3000, 5000}, {"SMD1", "U2", 17000, 5000}};
    spec.nets = {{"A", {"U1-1", "U2-1"}}};
    Board board = read_dsn(make_dsn(spec));
    board.nets[0].class_name = "Power";
    board.pads.push_back({"J1", "1", -1, {10000, 0}, {{0, Shape::rect(9000, -100, 11000, 5000 - half_gap)}}});
    board.pads.push_back({"J1", "2", -1, {10000, 10000}, {{0, Shape::rect(9000, 5000 + half_gap, 11000, 10100)}}});
    return board;
}

RoutingPlan targets() {
    auto parsed = parse_routing_plan_json(R"({
        "schema_version": 1,
        "stages": [{"stage": "route", "params": {"track_targets": [
            {"name":"rail","kind":"width","class":"Pow*","minimum_um":200,"nominal_um":500},
            {"name":"socket","kind":"part","part":"J1","minimum_um":100,"nominal_um":300}
        ]}}]
    })");
    REQUIRE(parsed.ok);
    return parsed.plan;
}

RoutingPlanRunnerOptions options() {
    RoutingPlanRunnerOptions o;
    o.threads_override = 1;
    o.base_options.grid_um = 50;
    return o;
}

void check_refusal(const Board& b, RoutingPlan& p, const RoutingPlanRunnerOptions& o, const std::string& rule) {
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    for (int i = 0; i < 2; ++i) {
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE(r.stages.size() == 1);
        INFO(r.stages[0].error);
        CHECK_FALSE(r.stages[0].ok);
        CHECK(r.stages[0].error.starts_with(rule + " nominal value is below"));
        CHECK(r.stages[0].expansions == 0);
        std::reverse(ts.begin(), ts.end());
    }
}
}  // namespace

TEST_CASE("a wide channel meets both nominal targets", "[track_targets][wide]") {
    const auto b = channel(700);
    const auto p = targets();
    const auto report = RoutingPlanRunner(options()).run(b, p);
    REQUIRE(report.ok);
    REQUIRE(copper_connected(b, report.result, 0));
    CHECK(verify_routes(b, report.result, options().base_options).empty());
    REQUIRE_FALSE(report.result.nets[0].wires.empty());
    for (const auto& w : report.result.nets[0].wires) {
        CHECK(w.width == 500);
        for (std::size_t k = 1; k < w.pts.size(); ++k)
            for (const auto& pad : b.pads)
                if (pad.ref == "J1")
                    CHECK(dist_segment_shape(w.pts[k-1], w.pts[k], pad.copper.front().shape) - w.width / 2 >= 310);
    }
    REQUIRE(report.stages.size() == 1);
    CHECK(report.stages[0].shortfalls.empty());
    CHECK(b.nets[0].width == 200);
    CHECK(b.pad_clearances.empty());
}

TEST_CASE("shortfall JSON uses decimal points and unsigned zero", "[track_targets]") {
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    struct RestoreLocale {
        std::locale previous;
        ~RestoreLocale() { std::locale::global(previous); }
    } restore;
    std::locale::global(std::locale(restore.previous, new Comma));
    const auto text = detail::track_shortfalls_json({
        {"pin\"1", "part", "A", "J1-1", "F.Cu", {-0.0, 1.5}, {3, 5.5}, 100, 300, 150.25}});
    CHECK(text == R"([{"rule": "pin\"1", "kind": "part", "net": "A", "other": "J1-1", "layer": "F.Cu", "start_um": [0, 1.5], "end_um": [3, 5.5], "length_um": 5, "minimum_um": 100, "nominal_um": 300, "actual_um": 150.25}])");
    auto b = channel(700);
    b.nets[0].min_width = 500.125;
    const auto r = RoutingPlanRunner(options()).run(b, targets());
    REQUIRE(r.stages.size() == 1);
    CHECK(r.stages.front().error == "rail nominal value is below the minimum of 500.125 um");
}

TEST_CASE("a narrow channel has one local reduction and measured gaps", "[track_targets]") {
    const auto b = channel(250);
    const auto p = targets();
    const auto report = RoutingPlanRunner(options()).run(b, p);
    REQUIRE(report.stages.size() == 1);
    INFO(report.stages[0].error);
    REQUIRE(report.ok);
    CHECK(verify_routes(b, report.result, options().base_options).empty());
    REQUIRE(copper_connected(b, report.result, 0));
    const auto& wires = report.result.nets[0].wires;
    REQUIRE(wires.size() == 3);
    CHECK(wires.front().width == 500);
    CHECK(wires[1].width == 200);
    CHECK(wires.back().width == 500);
    const auto& rows = report.stages[0].shortfalls;
    REQUIRE(rows.size() == 7);  // The width span and three sections beside each pad.
    CHECK(rows[0].rule == "rail");
    CHECK(rows[0].actual_um == 200);
    CHECK(rows[0].minimum_um == 200);
    CHECK(rows[0].nominal_um == 500);
    CHECK(norm(rows[0].end - rows[0].start) == Catch::Approx(2600));
    int full = 0;
    for (std::size_t i = 1; i < rows.size(); ++i) {
        CHECK(rows[i].rule == "socket");
        CHECK(rows[i].layer == "F.Cu");
        CHECK(rows[i].net == "A");
        CHECK(rows[i].actual_um >= 110);
        CHECK(rows[i].actual_um < 300);
        CHECK(rows[i].minimum_um == 100);
        CHECK(rows[i].nominal_um == 300);
        if (norm(rows[i].end - rows[i].start) > 2000) {
            CHECK(rows[i].actual_um == Catch::Approx(150));
            ++full;
        }
    }
    CHECK(full == 2);
    const auto json = format_plan_report_json(report, false);
    CHECK(json.find("\"width_reductions\": 1") != std::string::npos);
    CHECK(json.find("\"length_um\"") != std::string::npos);
    auto parallel = options();
    parallel.threads_override = 4;
    const auto again = RoutingPlanRunner(parallel).run(b, p);
    CHECK(detail::track_shortfalls_json(again.stages[0].shortfalls) == detail::track_shortfalls_json(rows));
}

TEST_CASE("track targets preserve the electrical and class floors", "[track_targets]") {
    auto b = channel(250);
    auto p = targets();
    auto o = options();
    SECTION("a forbidden reduction cannot cross this gap") {
        o.base_options.no_neckdown_classes = {"Pow*"};
    }
    SECTION("a width floor obstructs the minimum trial") {
        b.nets[0].min_width = 350;
    }
    SECTION("a clearance floor obstructs the minimum trial") {
        o.base_options.min_clearance_um = 180;
    }
    SECTION("a high-current trace needs more space") {
        NetCurrentSpec current;
        current.net = "A";
        current.current_a = 5;
        o.base_options.net_currents.push_back(current);
    }
    const auto report = RoutingPlanRunner(o).run(b, p);
    REQUIRE_FALSE(report.ok);
    REQUIRE(report.stages.size() == 1);
    if (o.base_options.net_currents.empty()) {
        REQUIRE(report.result.nets.size() == 1);
        CHECK_FALSE(copper_connected(b, report.result, 0));
    } else {
        CHECK(report.stages[0].error.find("electrical width") != std::string::npos);
    }
    CHECK(verify_routes(b, report.result, o.base_options).empty());
}

TEST_CASE("a wider nominal trial does not raise the electrical minimum", "[track_targets]") {
    const auto b = channel(700);
    auto p = targets();
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    ts.push_back({"inner", "width", 200, 450, "Power", {}, {}, {}, {}});
    auto o = options();
    NetCurrentSpec current;
    current.net = "A";
    current.current_a = 0.5;
    o.base_options.net_currents.push_back(current);
    const auto r = RoutingPlanRunner(o).run(b, p);
    REQUIRE(r.stages.size() == 1);
    INFO(r.stages.front().error);
    REQUIRE(r.ok);
    CHECK(copper_connected(b, r.result, 0));
    CHECK(verify_routes(b, r.result, o.base_options).empty());
    CHECK(r.stages.front().shortfalls.empty());
    REQUIRE_FALSE(r.result.nets[0].wires.empty());
    for (const auto& w : r.result.nets[0].wires) CHECK(w.width == 500);
}

TEST_CASE("a nominal target cannot weaken a rule", "[track_targets]") {
    auto b = channel(700);
    auto p = targets();
    auto o = options();
    SECTION("width") { b.nets[0].min_width = 501; }
    SECTION("a pad override") { b.pad_clearances.push_back({"pin", -1, 301, b.pads.back().copper, {}}); }
    SECTION("part clearance") { o.base_options.min_clearance_um = 301; }
    SECTION("edge clearance") {
        auto& t = std::get<RouteStageParams>(p.stages.front().params).track_targets.back();
        t.kind = "edge";
        t.part.clear();
    }
    SECTION("a missing rule area is an error") {
        std::get<RouteStageParams>(p.stages.front().params).track_targets.front().area = "U42";
    }
    SECTION("a missing layer is an error") {
        std::get<RouteStageParams>(p.stages.front().params).track_targets.front().layer = "B.Cu";
    }
    SECTION("CDT cannot bypass the check") { o.base_options.topological_cdt = true; }
    SECTION("arcs cannot bypass the check") { o.base_options.arc_fillets = true; }
    SECTION("tangent paths cannot bypass the check") { o.base_options.tangent_paths = true; }
    SECTION("a width fallback cannot override a target") { o.base_options.power_width_fallback = true; }
    const auto r = RoutingPlanRunner(o).run(b, p);
    REQUIRE(r.stages.size() == 1);
    CHECK_FALSE(r.stages[0].ok);
    CHECK_FALSE(r.stages[0].error.empty());
    CHECK(r.stages[0].expansions == 0);
}

TEST_CASE("the route plan preserves targets and rejects invalid dimensions and selectors", "[track_targets]") {
    auto plan = targets();
    auto& ts = std::get<RouteStageParams>(plan.stages.front().params).track_targets;
    ts[0].layer = "F.Cu";
    ts[0].area = "Patch";
    ts.push_back({"isolate", "pair", 100, 300, "Power", "RF", {}, {}, {}});
    ts.push_back({"edge", "edge", 500, 700, {}, {}, {}, {}, {}});
    for (const auto& text : {serialize_routing_plan_json(plan), serialize_plugin_routing_plan_json(plan)}) {
        auto parsed = parse_routing_plan_json(text);
        REQUIRE(parsed.ok);
        auto it = std::find_if(parsed.plan.stages.begin(), parsed.plan.stages.end(),
                               [](const auto& s) { return s.kind == PlanStageKind::Route; });
        REQUIRE(it != parsed.plan.stages.end());
        CHECK(std::get<RouteStageParams>(it->params).track_targets == ts);
    }
    SECTION("nominal below minimum") { ts[0].nominal_um = 199; }
    SECTION("duplicate rule") { ts[0].name = "socket"; }
    SECTION("invalid kind") { ts[0].kind = "track"; }
    SECTION("layer on edge") { ts.back().layer = "F.Cu"; }
    SECTION("missing part") { ts[1].part.clear(); }
    SECTION("missing group") { ts[2].other_class.clear(); }
    SECTION("zero minimum") { ts[0].minimum_um = 0; }
    CHECK_FALSE(validate_routing_plan(plan).empty());
    for (const std::string value : {"{}", "[3]", "[{\"widt\":10}]", "[{\"class\":\" \"}]"}) {
        auto parsed = parse_routing_plan_json(
            R"({"schema_version":1,"stages":[{"stage":"route","params":{"track_targets":)" + value + "}}]}");
        REQUIRE_FALSE(parsed.ok);
        CHECK(parsed.errors[0].path.starts_with("stages[0].params.track_targets"));
    }
}

TEST_CASE("every target must meet all the minima for its scope", "[track_targets]") {
    auto b = channel(700);
    auto p = targets();
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    auto o = options();
    std::string rule = "rail";
    SECTION("overlapping class and layer") {
        ts.push_back({"other", "width", 501, 600, "Power", {}, {}, "F.Cu", {}});
    }
    SECTION("a prohibited reduction raises the floor to the nominal value") {
        o.base_options.no_neckdown_classes = {"Power"};
        ts.push_back({"other", "width", 200, 600, "P?wer", {}, {}, {}, {}});
    }
    SECTION("overlapping part references") {
        ts.push_back({"other", "part", 301, 400, {}, {}, "J?", {}, {}});
        rule = "socket";
    }
    SECTION("two edge rules") {
        ts.push_back({"outline", "edge", 500, 700, {}, {}, {}, {}, {}});
        ts.push_back({"other", "edge", 701, 800, {}, {}, {}, {}, {}});
        rule = "outline";
    }
    check_refusal(b, p, o, rule);
}

TEST_CASE("shortfalls use the local width and part floors before the static margin", "[track_targets]") {
    auto b = channel(280);
    auto p = targets();
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    ts.push_back({"other", "width", 240, 450, "Power", {}, {}, "F.Cu", {}});
    ts.push_back({"pins", "part", 120, 250, {}, {}, "J?", {}, {}});
    auto o = options();
    o.base_options.clearance_margin_um = 30;
    const auto r = RoutingPlanRunner(o).run(b, p);
    REQUIRE(r.stages.size() == 1);
    INFO(r.stages[0].error);
    REQUIRE(r.ok);
    CHECK(copper_connected(b, r.result, 0));
    CHECK(verify_routes(b, r.result, o.base_options).empty());
    const auto& rows = r.stages[0].shortfalls;
    REQUIRE_FALSE(rows.empty());
    CHECK(rows.front().rule == "rail");
    CHECK(rows.front().minimum_um == 240);
    CHECK(rows.front().actual_um == 240);
    for (const auto& rule : {"socket", "pins"})
        CHECK(std::any_of(rows.begin(), rows.end(), [&](const auto& row) {
            return row.rule == rule && row.minimum_um == 120 && row.actual_um >= 150 && row.actual_um < row.nominal_um;
        }));
    o.base_options.clearance_margin_um = 50;
    const auto blocked = RoutingPlanRunner(o).run(b, p);
    CHECK_FALSE(blocked.ok);
}

TEST_CASE("separate layers keep independent width floors", "[track_targets]") {
    auto b = channel(700);
    b.layers.push_back({"B.Cu"});
    auto p = targets();
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    ts.front().layer = "F.Cu";
    ts.push_back({"back", "width", 600, 700, "Power", {}, {}, "B.Cu", {}});
    const auto r = RoutingPlanRunner(options()).run(b, p);
    REQUIRE(r.ok);
    CHECK(verify_routes(b, r.result, options().base_options).empty());
    CHECK(copper_connected(b, r.result, 0));
    REQUIRE_FALSE(r.result.nets[0].wires.empty());
    for (const auto& w : r.result.nets[0].wires) {
        CHECK(w.layer == 0);
        CHECK(w.width == 500);
    }
}

TEST_CASE("a native pad clearance still needs the static margin above nominal", "[track_targets]") {
    const auto pcb = read_kicad_pcb(R"PCB((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (net 1 "A")))PCB");
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU((version 1) (rule "at J1"
        (condition "A.NetName == 'A' && B.Type == 'Pad' && B.Reference == 'J1'")
        (constraint clearance (min 0.145mm))))DRU";
    SECTION("the rule selects the pad by reference") {}
    SECTION("the rule also selects the track by its position") {
        RuleAreaSpec area;
        area.name = "Channel";
        area.layers = {"F.Cu"};
        area.outline_um = {{9000, -4900}, {11000, -4900}, {11000, -5100}, {9000, -5100}};
        cfg.extra_rule_areas.push_back(area);
        cfg.raw_dru_text = R"DRU((version 1) (rule "at J1 in channel"
            (condition "A.intersectsArea('Channel') && B.Reference == 'J1'")
            (constraint clearance (min 0.145mm))))DRU";
    }
    auto engine = DruRuleEngine::compile(pcb, {}, cfg);
    REQUIRE(engine.ok());
    auto o = options();
    o.base_options.dru_engine = &engine;
    auto p = targets();
    std::get<RouteStageParams>(p.stages.front().params).track_targets.back().nominal_um = 145;
    // The gap is 150 um. The native rule and the margin require 155 um.
    const auto r = RoutingPlanRunner(o).run(channel(250), p);
    REQUIRE(r.stages.size() == 1);
    INFO(r.stages[0].error);
    CHECK_FALSE(r.ok);
    CHECK(r.stages[0].error.find("clearance margin at J1") != std::string::npos);
}

TEST_CASE("a higher floor applies only on the specified layer in the named area", "[track_targets]") {
    const auto pcb = read_kicad_pcb(R"PCB((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (net 1 "A")))PCB");
    DruEngineConfig cfg;
    RuleAreaSpec area;
    area.name = "Patch";
    area.layers = {"F.Cu"};
    area.outline_um = {{5500, -4000}, {7500, -4000}, {7500, -6000}, {5500, -6000}};
    cfg.extra_rule_areas.push_back(area);
    area.name = "Exit";
    for (auto& pt : area.outline_um) pt.x += 7000;
    cfg.extra_rule_areas.push_back(area);
    area.name = "End";
    for (auto& pt : area.outline_um) pt.x += 1000;
    cfg.extra_rule_areas.push_back(area);
    auto engine = DruRuleEngine::compile(pcb, {}, cfg);
    REQUIRE(engine.ok());
    auto o = options();
    o.base_options.dru_engine = &engine;
    auto p = targets();
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    ts.push_back({"reinforce", "width", 500, 700, "Power", {}, {}, "F.Cu", "Patch"});
    const auto b = channel(700);
    SECTION("the global target must meet the local floor") {
        ts.back().minimum_um = 600;
        check_refusal(b, p, o, "rail");
    }
    SECTION("two different overlapping areas share a floor") {
        ts.front().area = "Ex*";
        ts.back().area = "End";
        ts.back().minimum_um = 600;
        check_refusal(b, p, o, "rail");
    }
    SECTION("separate areas on one straight run have independent floors") {
        ts.front().area = "Exit";
        ts.back().minimum_um = 600;
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE(r.ok);
        CHECK(verify_routes(b, r.result, o.base_options).empty());
        CHECK(copper_connected(b, r.result, 0));
        const auto& wires = r.result.nets[0].wires;
        for (const auto width : {500, 700})
            CHECK(std::any_of(wires.begin(), wires.end(), [width](const auto& w) { return w.width == width; }));
    }
    SECTION("a native layer minimum rejects a lower nominal width") {
        cfg.raw_dru_text = R"DRU((version 1) (rule "layer floor" (layer "F.Cu")
            (constraint track_width (min 0.55mm))))DRU";
        auto stricter = DruRuleEngine::compile(pcb, {}, cfg);
        REQUIRE(stricter.ok());
        o.base_options.dru_engine = &stricter;
        const auto refused = RoutingPlanRunner(o).run(b, p);
        REQUIRE_FALSE(refused.stages[0].ok);
        CHECK(refused.stages[0].error.find("rail") != std::string::npos);
    }
    SECTION("a missing native area cannot silently select the whole board") {
        ts.back().area = "Elsewhere";
        const auto refused = RoutingPlanRunner(o).run(b, p);
        REQUIRE_FALSE(refused.stages[0].ok);
        CHECK(refused.stages[0].error.find("reinforce") != std::string::npos);
    }
    SECTION("the patch has room for the higher width") {
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE(r.stages.size() == 1);
        INFO(r.stages[0].error);
        REQUIRE(r.ok);
        CHECK(verify_routes(b, r.result, o.base_options).empty());
        CHECK(copper_connected(b, r.result, 0));
        const auto& wires = r.result.nets[0].wires;
        REQUIRE(wires.size() == 3);
        CHECK(wires.front().width == 500);
        CHECK(wires[1].width == 700);
        CHECK(wires.back().width == 500);
        const auto& patch = wires[1].pts;
        CHECK(std::min(patch.front().x, patch.back().x) <= 5500);
        CHECK(std::max(patch.front().x, patch.back().x) >= 7500);
        for (auto pt : patch) {
            CHECK(pt.y >= 4000);
            CHECK(pt.y <= 6000);
        }
    }
}

TEST_CASE("two adjacent classes use a symmetric clearance and keep the edge floor", "[track_targets]") {
    BoardSpec spec;
    spec.layers = 1;
    spec.with_via = false;
    spec.width = 200;
    spec.clearance = 100;
    spec.comps = {{"SMD1","A1",3000,3000}, {"SMD1","A2",17000,3000},
                  {"SMD1","B1",3000,7000}, {"SMD1","B2",17000,7000}};
    spec.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    auto b = read_dsn(make_dsn(spec));
    b.nets[0].class_name = "Power";
    b.nets[1].class_name = "RF";
    auto p = targets();
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    ts[1] = {"pair", "pair", 150, 500, "RF", "Power", {}, {}, {}};
    ts.push_back({"outline", "edge", 500, 700, {}, {}, {}, {}, {}});
    auto o = options();
    SECTION("a reverse pair raises the floor of a wildcard pair") {
        ts = {{"broad", "pair", 150, 650, "Pow*", "R?", {}, {}, {}},
              {"exact", "pair", 700, 800, "RF", "Power", {}, {}, {}}};
        check_refusal(b, p, o, "broad");
    }
    SECTION("class selectors use the same aliases and composite names as keep-away rules") {
        b.nets[0].class_name = "DC, Power";
        b.nets[1].class_name = "Default";
        ts = {{"broad", "pair", 150, 650, "Pow*", "Default", {}, {}, {}},
              {"exact", "pair", 700, 800, "kicad_default", "DC", {}, {}, {}}};
        check_refusal(b, p, o, "broad");
    }
    SECTION("the part minimum also applies to a pair at that pad") {
        ts.push_back({"pins", "part", 501, 650, {}, {}, "B?", {}, {}});
        check_refusal(b, p, o, "pair");
    }
    SECTION("the pair minimum also applies to a part at that pad") {
        ts.push_back({"pins", "part", 100, 149, {}, {}, "A1", {}, {}});
        check_refusal(b, p, o, "pins");
    }
    SECTION("native pad overrides also apply to a pair") {
        b.pad_clearances.push_back({"pin", b.pads.back().net, 501, b.pads.back().copper, {}});
        check_refusal(b, p, o, "pair");
    }
    SECTION("both tracks meet the targets") {
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE(r.ok);
        CHECK(r.stages[0].shortfalls.empty());
        for (int n : {0, 1}) CHECK(copper_connected(b, r.result, n));
        o.base_options.edge_clearance_um = 700;
        o.base_options.keep_away_rules = {{"pair", {KeepAwaySelector::Kind::Class, "Power"},
                                          {KeepAwaySelector::Kind::Class, "RF"}, 500, 0, 0}};
        CHECK(verify_routes(b, r.result, o.base_options).empty());
    }
    SECTION("a constriction moves both tracks to keep the nominal gap") {
        Keepout wall;
        wall.shape = Shape::rect(9000, -100, 11000, 4500);
        b.keepouts.push_back(wall);
        ts[1].nominal_um = 2600;
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE(r.ok);
        CHECK(r.stages[0].shortfalls.empty());
        for (int n : {0, 1}) {
            CHECK(copper_connected(b, r.result, n));
            double top = 0;
            for (const auto& w : r.result.nets[n].wires)
                for (const auto& pt : w.pts) top = std::max(top, pt.y);
            CHECK(top > (n == 0 ? 4500 : 7500));
        }
        o.base_options.keep_away_rules = {{"pair", {KeepAwaySelector::Kind::Class, "Power"},
                                          {KeepAwaySelector::Kind::Class, "RF"}, 2600, 0, 0}};
        CHECK(verify_routes(b, r.result, o.base_options).empty());
    }
    SECTION("a native pair floor rejects the target in either direction") {
        const auto pcb = read_kicad_pcb(R"PCB((kicad_pcb (version 20241229) (generator "pcbnew")
            (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
            (net 0 "") (net 1 "A") (net 2 "B")))PCB");
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU((version 1) (rule "A to B"
            (condition "A.NetName == 'A' && B.NetName == 'B'") (constraint clearance (min 0.6mm))))DRU";
        auto engine = DruRuleEngine::compile(pcb, {}, cfg);
        REQUIRE(engine.ok());
        o.base_options.dru_engine = &engine;
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE_FALSE(r.stages[0].ok);
        CHECK(r.stages[0].error.find("pair") != std::string::npos);
    }
    SECTION("native clearance for one pad applies to both part and pair targets") {
        const auto pcb = read_kicad_pcb(R"PCB((kicad_pcb (version 20241229) (generator "pcbnew")
            (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
            (net 0 "") (net 1 "A") (net 2 "B")))PCB");
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU((version 1) (rule "at B1"
            (condition "A.NetName == 'A' && B.Type == 'Pad' && B.Reference == 'B1'")
            (constraint clearance (min 0.6mm))))DRU";
        auto engine = DruRuleEngine::compile(pcb, {}, cfg);
        REQUIRE(engine.ok());
        o.base_options.dru_engine = &engine;
        check_refusal(b, p, o, "pair");
        ts = {{"pins", "part", 100, 500, {}, {}, "B?", {}, {}}};
        check_refusal(b, p, o, "pins");
    }
    SECTION("a stronger keep-away rule rejects the target") {
        o.base_options.keep_away_rules = {{"RF", {KeepAwaySelector::Kind::Net, "B"},
                                          {KeepAwaySelector::Kind::Net, "A"}, 600, 0, 0}};
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE_FALSE(r.stages[0].ok);
        CHECK(r.stages[0].error.find("pair") != std::string::npos);
    }
    SECTION("the report locates both types of shortfall") {
        ts[1].nominal_um = 4050;
        ts[2].nominal_um = 3500;
        const auto r = RoutingPlanRunner(o).run(b, p);
        REQUIRE(r.ok);
        const auto& rows = r.stages[0].shortfalls;
        for (const auto& kind : {"edge", "pair"})
            CHECK(std::any_of(rows.begin(), rows.end(), [&](const auto& row) {
                return row.kind == kind && row.actual_um >= row.minimum_um && row.actual_um < row.nominal_um;
            }));
    }
    SECTION("both directions report the highest applicable pair, part and edge minima") {
        ts = {{"broad", "pair", 150, 4200, "Pow*", "R?", {}, {}, {}},
              {"exact", "pair", 300, 4050, "RF", "Power", {}, {}, {}},
              {"pins", "part", 400, 4050, {}, {}, "B?", {}, {}},
              {"edge1", "edge", 500, 3500, {}, {}, {}, {}, {}},
              {"edge2", "edge", 600, 3600, {}, {}, {}, {}, {}}};
        for (int i = 0; i < 2; ++i) {
            const auto r = RoutingPlanRunner(o).run(b, p);
            REQUIRE(r.ok);
            CHECK(verify_routes(b, r.result, o.base_options).empty());
            for (int n : {0, 1}) CHECK(copper_connected(b, r.result, n));
            const auto& rows = r.stages[0].shortfalls;
            for (const auto& t : ts)
                CHECK(std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row.rule == t.name; }));
            for (const auto& row : rows) {
                const double floor = row.kind == "edge" ? 600 : row.other.starts_with("B1-") ||
                                      row.other.starts_with("B2-") ? 400 : 300;
                CHECK(row.minimum_um == floor);
                CHECK(row.actual_um >= floor);
                CHECK(row.actual_um < row.nominal_um);
            }
            std::reverse(ts.begin(), ts.end());
        }
    }
}

TEST_CASE("width returns to nominal between two narrow channels", "[track_targets]") {
    auto b = channel(250);
    for (int i : {2, 3}) {
        auto& pad = b.pads[i];
        for (auto& point : pad.copper.front().shape.pts) point.x -= 3000;
        pad.pos.x -= 3000;
        auto right = pad;
        right.ref = "J2";
        right.pos.x += 6000;
        for (auto& point : right.copper.front().shape.pts) point.x += 6000;
        b.pads.push_back(right);
    }
    auto p = targets();
    auto& ts = std::get<RouteStageParams>(p.stages.front().params).track_targets;
    ts.back().part = "J?";
    const auto r = RoutingPlanRunner(options()).run(b, p);
    REQUIRE(r.ok);
    CHECK(verify_routes(b, r.result, options().base_options).empty());
    CHECK(copper_connected(b, r.result, 0));
    const auto& wires = r.result.nets[0].wires;
    REQUIRE(wires.size() == 5);
    for (std::size_t i = 0; i < wires.size(); ++i) CHECK(wires[i].width == (i % 2 ? 200 : 500));
    CHECK(format_plan_report_json(r, false).find("\"width_reductions\": 2") != std::string::npos);
}
