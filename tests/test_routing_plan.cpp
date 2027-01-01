// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <cstdlib>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#include "strict_json.hpp"
#endif
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "native_plan.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/place_route_loop.hpp"

#include "kr/bypass_reserve.hpp"
#include "kr/cli.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using namespace krtest;
using Catch::Matchers::ContainsSubstring;

namespace {

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "plan.ses", "plan.dsn");
    return os.str();
}

Board make_simple_2layer_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.comps = {
        {"SMD2", "U1", 6000, 5000},
        {"SMD2", "U2", 18000, 5000},
        {"SMD2", "U3", 6000, 11000},
        {"SMD2", "U4", 18000, 11000},
    };
    s.nets = {
        {"SIG_A", {"U1-1", "U2-1"}},
        {"SIG_B", {"U1-2", "U2-2"}},
        {"SIG_C", {"U3-1", "U4-1"}},
        {"SIG_D", {"U3-2", "U4-2"}},
    };
    return read_dsn(make_dsn(s));
}

Board make_4layer_plane_board() {
    BoardSpec s;
    s.w = 36000;
    s.h = 20000;
    s.layers = 4;
    s.comps = {
        {"TP1", "G1", 6000, 5000},
        {"TP1", "G2", 30000, 5000},
        {"SMD1", "P1", 8000, 14000},
        {"SMD1", "P2", 14000, 14000},
        {"SMD1", "Q1", 24000, 14000},
        {"SMD1", "Q2", 30000, 14000},
        {"SMD2", "S1", 10000, 9000},
        {"SMD2", "S2", 26000, 9000},
    };
    s.nets = {
        {"GND", {"G1-1", "G2-1"}},
        {"+3V3", {"P1-1", "P2-1"}},
        {"+5V", {"Q1-1", "Q2-1"}},
        {"DATA0", {"S1-1", "S2-1"}},
        {"DATA1", {"S1-2", "S2-2"}},
    };
    return read_dsn(make_dsn(s));
}

Board make_blocked_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 12000;
    s.layers = 2;
    s.comps = {
        {"SMD1", "A1", 5000, 6000},
        {"SMD1", "A2", 19000, 6000},
        {"SMD1", "B1", 5000, 3000},
        {"SMD1", "B2", 9000, 3000},
    };
    s.nets = {
        {"BLOCKED", {"A1-1", "A2-1"}},
        {"FREE", {"B1-1", "B2-1"}},
    };
    // Full-height keepout wall on both layers separating A1 and A2.
    s.extra_structure =
        "    (keepout \"wall\" (polygon pcb 0  11500 -100  12500 -100  12500 12100  11500 12100))\n";
    return read_dsn(make_dsn(s));
}

bool has_error_at(const std::vector<PlanValidationError>& errs, const std::string& path,
                  const std::string& msg_sub = "") {
    for (const auto& e : errs) {
        if (e.path == path && (msg_sub.empty() || e.message.find(msg_sub) != std::string::npos)) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("A verify-only plan checks clearance between static pads", "[routing_plan][item578]") {
    BoardSpec spec;
    spec.comps = {{"SMD1", "A", 5000, 5000}, {"SMD1", "B", 5100, 5000}};
    spec.nets = {{"A", {"A-1"}}, {"B", {"B-1"}}};
    Board board = read_dsn(make_dsn(spec));
    RoutingPlan plan;
    plan.stages = {{"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{}}};
    const auto report = RoutingPlanRunner().run(board, plan);
    REQUIRE_FALSE(report.ok);
    REQUIRE(report.violations.size() == 1);
    CHECK_THAT(report.violations.front().what, ContainsSubstring("pad clearance"));
    CHECK(report.final_metrics.drc_violations == 1);
    board.pads[1].copper[0].layer = 1;
    CHECK(RoutingPlanRunner().run(board, plan).ok);
    board.pads[0].copper = {{-1, Shape::circle({5000, 5000}, 100)}};
    board.pads[1].copper = {{1, Shape::circle({5350, 5000}, 100)}};
    board.nets[0].clearance = 150;
    board.nets[1].clearance = 150;
    CHECK(compute_stage_metrics(board, {}, {}).drc_violations == 0);
    board.nets[1].clearance = 151;
    CHECK(compute_stage_metrics(board, {}, {}).drc_violations == 1);
    board.pads[1].net = board.pads[0].net;
    CHECK(compute_stage_metrics(board, {}, {}).drc_violations == 0);
}

TEST_CASE("The plan joins only accessible copper on a common layer", "[routing_plan][item578]") {
    BoardSpec spec;
    spec.w = 12000;
    spec.h = 6000;
    spec.comps = {{"SMD1", "A", 2000, 3000}, {"SMD1", "B", 10000, 3000}};
    spec.nets = {{"GND", {"A-1", "B-1"}}};
    Board b = read_dsn(make_dsn(spec));
    RouteResult r;
    r.nets.resize(1);
    auto connected = [&] { return compute_stage_metrics(b, r, {}).connections_routed == 1; };
    const auto rect = [](double x, double y, double u, double v) { return Shape::rect(x, y, u, v).pts; };
    b.planes.push_back({0, 0, rect(1000, 1000, 11000, 5000), {}});
    REQUIRE(connected());

    SECTION("A narrow window cuts an edge or covers a sample point") {
        for (double x : {6000., 6100.}) {
            b.planes[0].windows = {rect(x - 1, 1000, x + 1, 5000)};
            CHECK_FALSE(connected());
        }
    }
    SECTION("A notch crosses a cell edge or the path from a small pad to its cell") {
        const bool in_board = GENERATE(false, true);
        const bool at_pad = GENERATE(false, true);
        const double x = at_pad ? 6060 : 6000;
        if (at_pad) {
            b.pads[0].pos = {6030, 3000};
            b.pads[0].copper = {{0, Shape::circle(b.pads[0].pos, 10)}};
            REQUIRE(connected());
        }
        if (in_board) {
            b.boundaries = {{{0, 0}, {12000, 0}, {12000, 6000}, {x + 1, 6000},
                             {x + 1, 100}, {x - 1, 100}, {x - 1, 6000}, {0, 6000}}};
        } else {
            b.planes[0].outline = {{1000, 1000}, {11000, 1000}, {11000, 5000}, {x + 1, 5000},
                                   {x + 1, 1001}, {x - 1, 1001}, {x - 1, 5000}, {1000, 5000}};
        }
        CHECK_FALSE(connected());
    }
    SECTION("A chain of existing and planned zones needs contact in the same filled island") {
        b.planes[0].outline = rect(1000, 1000, 4400, 5000);
        b.planes.push_back({0, 0, rect(4000, 1000, 6000, 5000), {}});
        auto& mid = r.power_planes.zones.emplace_back();
        mid.net = mid.layer = 0;
        mid.connect_pads_mode = "yes";
        mid.outline_dsn = rect(6000, 1200, 8000, 4800);
        auto end = mid;
        end.outline_dsn = rect(7700, 1000, 11000, 5000);
        r.power_planes.zones.push_back(end);
        REQUIRE(connected());
        r.power_planes.zones[0].layer = 1;
        CHECK_FALSE(connected());
        r.power_planes.zones[0].layers = {0, 1};
        REQUIRE(connected());
        b.planes[1].windows = {rect(4900, 1000, 4901, 5000)};
        CHECK_FALSE(connected());
        b.planes[1].windows.clear();
        // The middle and both ends of the common edge have no copper.
        // One open interval still joins the two zones.
        b.planes[1].windows = {rect(5700, 1000, 6100, 1400)};
        Keepout ko;
        ko.shape = Shape::rect(5900, 2700, 6100, 3300);
        b.keepouts.push_back(ko);
        ko.shape = Shape::rect(5900, 4500, 6100, 5100);
        b.keepouts.push_back(ko);
        REQUIRE(connected());
        ko.shape = Shape::rect(5900, 900, 6100, 5100);
        b.keepouts.push_back(ko);
        CHECK_FALSE(connected());
    }
    SECTION("Thermal pads need proof of a spoke") {
        auto& zone = r.power_planes.zones.emplace_back();
        zone.net = zone.layer = 0;
        zone.outline_dsn = b.planes[0].outline;
        b.planes.clear();
        CHECK_FALSE(connected());
        zone.connect_pads_mode = "thru_hole_only";
        CHECK(connected());
        b.pads[0].copper[0].layer = -1;
        CHECK_FALSE(connected());
        zone.connect_pads_mode = "yes";
        CHECK(connected());
    }
    SECTION("The index joins adjacent segments and excludes copper on another layer") {
        b.planes.clear();
        auto& wire = r.nets[0].wires.emplace_back();
        wire.width = 150;
        wire.layer = 0;
        for (int x = 2000; x <= 10000; x += 10) wire.pts.push_back({static_cast<double>(x), 3000});
        CHECK(connected());
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, {}).empty());
        wire.layer = 1;
        CHECK_FALSE(connected());
    }
}

TEST_CASE("Route stages preserve each accepted plane once", "[routing_plan][item578]") {
    Board b = make_4layer_plane_board();
    auto plan = make_power_plane_autoroute_plan({"GND:In1.Cu"}, 0, {"GND"}, true);
    auto& route = std::get<RouteStageParams>(plan.stages[1].params);
    route.net_patterns = {"DATA*"};
    RoutingPlanRunnerOptions opt;
    opt.threads_override = 1;
    SECTION("Two filtered routes leave the GND zone intact") {
        auto second = plan.stages[1];
        second.id = "again";
        plan.stages.insert(plan.stages.end() - 1, second);
        const auto report = RoutingPlanRunner(opt).run(b, plan);
        REQUIRE(report.stages_executed == 4);
        REQUIRE(report.result.power_planes.zones.size() == 1);
        CHECK(report.result.power_planes.zones.front().net_name == "GND");
        CHECK(copper_connected(b, report.result, b.net_index("DATA0")));
        CHECK(verify_routes(b, report.result, {}).empty());
    }
    SECTION("A later plane stage cannot move a protected plane or add one to a protected net") {
        route.protect_nets = {"GND", "+5V"};
        auto next = plan.stages[0];
        next.id = "next";
        std::get<AutoPlanesStageParams>(next.params).plane_specs = {"GND:In2.Cu", "+5V:In2.Cu", "+3V3:In2.Cu"};
        auto again = plan.stages[1];
        again.id = "again";
        plan.stages.insert(plan.stages.end() - 1, {next, again});
        const auto report = RoutingPlanRunner(opt).run(b, plan);
        REQUIRE(report.stages_executed == 5);
        REQUIRE(report.result.power_planes.zones.size() == 2);
        CHECK(report.result.power_planes.zones[0].net_name == "GND");
        CHECK(report.result.power_planes.zones[0].layer == 1);
        CHECK(report.result.power_planes.zones[1].net_name == "+3V3");
        CHECK(verify_routes(b, report.result, {}).empty());
    }
    SECTION("The first route cannot cross a protected plane on the only open layer") {
        BoardSpec spec;
        spec.w = 30000;
        spec.h = 18000;
        spec.layers = 4;
        spec.comps = {{"TP1", "G1", 5000, 4000}, {"TP1", "G2", 25000, 4000},
                      {"TP1", "A", 5000, 12000}, {"TP1", "B", 25000, 12000}};
        spec.nets = {{"GND", {"G1-1", "G2-1"}}, {"DATA", {"A-1", "B-1"}}};
        b = read_dsn(make_dsn(spec));
        for (int layer : {0, 2, 3}) {
            Keepout wall;
            wall.layer = layer;
            wall.shape = Shape::rect(14000, 0, 16000, 18000);
            b.keepouts.push_back(wall);
        }
        route.protect_nets = {"GND"};
        auto control = plan;
        control.stages.erase(control.stages.begin());
        const int data = b.net_index("DATA");
        const auto bare = RoutingPlanRunner(opt).run(b, control);
        REQUIRE(copper_connected(b, bare.result, data));
        CHECK(verify_routes(b, bare.result, {}).empty());
        const auto report = RoutingPlanRunner(opt).run(b, plan);
        REQUIRE(report.result.power_planes.zones.size() == 1);
        CHECK_FALSE(copper_connected(b, report.result, data));
        CHECK(verify_routes(b, report.result, {}).empty());
    }
}

TEST_CASE("Plugin import refuses unsupported requests at the original stage index", "[routing_plan][item578]") {
    const std::string stages = R"([
        {"id":"matching_audit","enabled":true,"options":{"impedance_audit":true,"si_audit":true,
         "hygiene_audit":true,"max_drill_mm":1,"html_audit_report":"a.html","html_selective_color":false}},
        {"id":"rules","enabled":true,"options":{"clearance_margin_um":100,"neckdown_um":800,
         "layer_cost_multipliers":{"F.Cu":2},"obstacle_zones":["A"],"keep_away":["A:B"]}},
        {"id":"route","enabled":true,"options":{"only_parts":["U1"],"skip_nets":["GND"],"reroute_nets":["N"],
         "incremental_scope":"selected_parts","time_limit_s":1,"watchdog_s":2,"live":true,"live_port":12,
         "checkpoint":"a","initial_session":"b"}},
        {"id":"planes","enabled":true,"options":{"net_currents":["GND=2.5"],"temp_rise_c":15,
         "stitch_spacing_mm":2,"starved_thermal_recovery":true}},
        {"id":"fanout","enabled":true,"options":{"bga_escape_mode":"dogbone","qfn_escape_mode":"fan45",
         "via_span":"custom","via_span_layers":"F.Cu:In1.Cu"}},
        {"id":"differential","enabled":true,"options":{"target_impedance_ohm":100,
         "impedance_tolerance_pct":5,"return_via_check":true}}])";
    const std::string prefix = R"({"schema_version":1,"kind":"hyperroute_routing_plan","gates":{},"stages":)";
    const auto result = parse_routing_plan_json(prefix + stages + "}");
    REQUIRE_FALSE(result.ok);
    const std::vector<std::vector<std::string>> keys{
        {"impedance_audit", "si_audit", "hygiene_audit", "max_drill_mm", "html_audit_report", "html_selective_color"},
        {"clearance_margin_um", "neckdown_um", "layer_cost_multipliers", "obstacle_zones", "keep_away"},
        {"only_parts", "skip_nets", "reroute_nets", "incremental_scope", "time_limit_s", "watchdog_s", "live",
         "live_port", "checkpoint", "initial_session"},
        {"net_currents", "temp_rise_c", "stitch_spacing_mm", "starved_thermal_recovery"},
        {"bga_escape_mode", "qfn_escape_mode", "via_span", "via_span_layers"},
        {"target_impedance_ohm", "impedance_tolerance_pct", "return_via_check"}};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        for (const auto& key : keys[i]) {
            CAPTURE(i, key);
            CHECK(has_error_at(result.errors, "stages[" + std::to_string(i) + "].options." + key, "cannot enforce"));
        }
    }
    auto disabled = stages;
    const std::string enabled = "enabled\":true";
    for (auto i = disabled.find(enabled); i != std::string::npos; i = disabled.find(enabled))
        disabled.replace(i, enabled.size(), "enabled\":false");
    CHECK(parse_routing_plan_json(prefix + disabled + "}").ok);
    const auto orphan = parse_routing_plan_json(prefix +
        R"([{"id":"rules","enabled":true,"options":{"protect_nets":["GND"]}}]})");
    CHECK(has_error_at(orphan.errors, "stages[0].options.protect_nets", "enabled route"));
}

TEST_CASE("routing_plan: enum conversions and validation error formatting", "[routing_plan]") {
    for (PlanStageKind k : {PlanStageKind::AutoPlanes, PlanStageKind::Escape, PlanStageKind::DiffPairs,
                            PlanStageKind::Route, PlanStageKind::LengthMatch, PlanStageKind::CleanupHygiene,
                            PlanStageKind::Verify}) {
        const std::string name = plan_stage_kind_name(k);
        REQUIRE(parse_plan_stage_kind(name) == k);
        const PlanStageParams def = default_stage_params(k);
        CHECK(static_cast<int>(def.index()) == static_cast<int>(k));
    }
    CHECK_FALSE(parse_plan_stage_kind("unknown").has_value());

    CHECK(parse_diff_pair_stage_mode(diff_pair_stage_mode_name(DiffPairStageMode::Joint)) == DiffPairStageMode::Joint);
    CHECK(parse_diff_pair_stage_mode(diff_pair_stage_mode_name(DiffPairStageMode::LeadAndFollow)) ==
          DiffPairStageMode::LeadAndFollow);
    CHECK_FALSE(parse_diff_pair_stage_mode("bogus").has_value());

    for (IncrementalMode m : {IncrementalMode::Auto, IncrementalMode::Off, IncrementalMode::On}) {
        CHECK(parse_incremental_mode(incremental_mode_name(m)) == m);
    }
    CHECK_FALSE(parse_incremental_mode("always").has_value());

    CHECK(std::string(plan_verdict_name(PlanVerdict::CompleteClean)) == "complete-clean");
    CHECK(std::string(plan_verdict_name(PlanVerdict::CompleteEscalated)) == "complete-escalated");
    CHECK(std::string(plan_verdict_name(PlanVerdict::Incomplete)) == "incomplete");
    CHECK(std::string(plan_verdict_name(PlanVerdict::DrcFailed)) == "drc-failed");

    PlanValidationError e1{"stages[1].unknown_opt", "unknown stage key", 12, 5};
    CHECK(e1.format() == "stages[1].unknown_opt: unknown stage key (line 12, col 5)");
    PlanValidationError e2{"", "plain message", 0, 0};
    CHECK(e2.format() == "plain message");
}

TEST_CASE("routing_plan: full 7-stage schema JSON round-trip is byte-identical", "[routing_plan]") {
    const std::string input_json = R"({
  "schema_version": 1,
  "name": "full-pipeline-\"quoted\"\\path",
  "description": "Line1\nLine2\tTab\rCR\bBS\fFF\u001bEsc \u00e9 \uD83D\uDE00",
  "fail_fast": true,
  "stages": [
    {
      "id": "planes_1",
      "stage": "auto_planes",
      "enabled": true,
      "rollback_on_regression": true,
      "strict_objective": false,
      "params": {
        "plane_specs": ["GND:In1.Cu", "+3V3:In2.Cu"],
        "plane_share_um": 1250.5,
        "solid_nets": ["GND"],
        "allow_split_planes": true,
        "auto_detect": false
      }
    },
    {
      "id": "escape_bga",
      "stage": "escape",
      "enabled": true,
      "rollback_on_regression": true,
      "params": {
        "escape_planner": true,
        "escape_lanes": true,
        "target_refs": ["U1", "U2"],
        "target_classes": ["BGA_04"]
      }
    },
    {
      "id": "dp_usb",
      "stage": "diff_pairs",
      "params": {
        "mode": "lead_and_follow",
        "pair_rules": [
          {
            "name": "USB_D",
            "width_um": 150.0,
            "gap_um": 125.0,
            "skew_budget_mm": 0.25,
            "skew_budget_ps": 1.5
          },
          {
            "name": "ETH_TX",
            "width_um": 120.0,
            "gap_um": 100.0,
            "skew_budget_mm": null,
            "skew_budget_ps": 2.0
          }
        ],
        "skew_budget_mm": 0.5,
        "skew_budget_ps": 3.0
      }
    },
    {
      "stage": "route",
      "params": {
        "wide_batch": true,
        "parallel_astar": true,
        "global_route": true,
        "portfolio": 4,
        "threads": 8,
        "max_iterations": 25,
        "net_patterns": ["SIG_*", "CLK"],
        "protect_nets": ["GND"],
        "incremental": "on"
      }
    },
    {
      "id": "match_ddr",
      "stage": "length_match",
      "params": {
        "time_matching": true,
        "tolerance_mm": 0.1,
        "tolerance_ps": 0.75,
        "groups": [
          {
            "name": "DDR_BYTE0",
            "net_patterns": ["DQ0", "DQ1"],
            "target_mm": 35.5,
            "target_ps": 210.0,
            "tolerance_mm": 0.05,
            "tolerance_ps": 0.3
          },
          {
            "name": "DDR_ADDR",
            "net_patterns": ["A*"],
            "target_mm": null,
            "target_ps": null
          }
        ]
      }
    },
    {
      "stage": "cleanup_hygiene",
      "strict_objective": true,
      "params": {
        "cleanup": true,
        "via_reduce": true,
        "teardrops": true,
        "drop_dangling": true
      }
    },
    {
      "stage": "verify",
      "rollback_on_regression": false,
      "params": {
        "require_zero_drc": true,
        "min_routed_ratio": 0.995,
        "refill_zones": true
      }
    }
  ]
})";

    const PlanParseResult p1 = parse_routing_plan_json(input_json);
    REQUIRE(p1.ok);
    REQUIRE(p1.errors.empty());
    REQUIRE(p1.plan.stages.size() == 7);
    // Omitted ids default deterministically to stage kind name.
    CHECK(p1.plan.stages[3].id == "route");
    CHECK(p1.plan.stages[5].id == "cleanup_hygiene");
    CHECK(p1.plan.stages[6].id == "verify");

    const std::string s1 = serialize_routing_plan_json(p1.plan);
    const PlanParseResult p2 = parse_routing_plan_json(s1);
    REQUIRE(p2.ok);
    REQUIRE(p2.errors.empty());
    CHECK(p2.plan == p1.plan);

    const std::string s2 = serialize_routing_plan_json(p2.plan);
    CHECK(s1 == s2);

    // Default-only stages (omitting params) also round-trip identically.
    const std::string minimal = R"({"schema_version": 1, "stages": [{"stage": "route"}, {"stage": "verify"}]})";
    const PlanParseResult pm = parse_routing_plan_json(minimal);
    REQUIRE(pm.ok);
    const std::string sm1 = serialize_routing_plan_json(pm.plan);
    const PlanParseResult pm2 = parse_routing_plan_json(sm1);
    REQUIRE(pm2.ok);
    CHECK(pm2.plan == pm.plan);
    CHECK(serialize_routing_plan_json(pm2.plan) == sm1);
}

TEST_CASE("route stages retain the optional clearance scale", "[routing_plan][clearance_scale]") {
    const auto parsed = parse_routing_plan_json(R"({
        "schema_version": 1, "stages": [
            {"stage": "route", "id": "wide", "params": {"clearance_scale": 1.5}},
            {"stage": "route", "id": "finish"}
        ]})");
    REQUIRE(parsed.ok);
    const std::string json = serialize_routing_plan_json(parsed.plan);
    const auto key = json.find("\"clearance_scale\": 1.5");
    REQUIRE(key != std::string::npos);
    CHECK(json.find("\"clearance_scale\"", key + 1) == std::string::npos);
    const auto replay = parse_routing_plan_json(json);
    REQUIRE(replay.ok);
    CHECK(replay.plan == parsed.plan);
}

TEST_CASE("route stages reject an invalid clearance scale", "[routing_plan][clearance_scale]") {
    for (const std::string value : {"0.999", "0", "-1", "true", "null", "\"1.5\"", "1e400"}) {
        CAPTURE(value);
        const auto parsed = parse_routing_plan_json(
            R"({"schema_version":1,"stages":[{"stage":"route","params":{"clearance_scale":)" + value + "}}]}");
        CHECK_FALSE(parsed.ok);
    }
    RoutingPlan plan = make_default_autoroute_plan();
    auto& route = std::get<RouteStageParams>(plan.stages[0].params);
    for (double value : {0.9, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        route.clearance_scale = value;
        CHECK(has_error_at(validate_routing_plan(plan), "stages[0].params.clearance_scale", "finite"));
    }
}

TEST_CASE("version 1 plans cannot discard local copper edits", "[routing_plan][reroute_box][preroute]") {
    const auto plan = make_default_autoroute_plan();
    RoutingPlanRunnerOptions options;
    const auto plugin = serialize_plugin_routing_plan_json(plan, options.base_options);
    REQUIRE(plugin == serialize_plugin_routing_plan_json(plan));
    for (const std::string key : {"preroute", "reroute_box"}) {
        auto bad = plugin;
        bad.insert(bad.find("\"reroute_nets\""), "\"" + key + "\": \"edit\", ");
        const auto parsed = parse_routing_plan_json(bad);
        REQUIRE_FALSE(parsed.ok);
        CHECK(std::any_of(parsed.errors.begin(), parsed.errors.end(),
                          [&](const auto& e) { return e.path.ends_with(".options." + key); }));
    }
    options.base_options.reroute_box = Box{1000, 1000, 9000, 8000};
    REQUIRE_THROWS_AS(serialize_plugin_routing_plan_json(plan, options.base_options), std::invalid_argument);
    const auto report = RoutingPlanRunner(options).run(make_simple_2layer_board(), plan);
    CHECK(has_error_at(report.validation_errors, "reroute_box"));
    CHECK(report.stages_executed == 0);
}

TEST_CASE("plugin export preserves repeated stages in order", "[routing_plan][item591]") {
    auto plan = make_default_autoroute_plan();
    SECTION("two enabled routes have different options and gates") {
        auto pass = plan.stages.front();
        pass.id = "second_pass";
        pass.rollback_on_regression = false;
        std::get<RouteStageParams>(pass.params).net_patterns = {"SIG_D"};
        plan.stages.insert(plan.stages.begin() + 1, pass);
    }
    SECTION("a disabled verification still has its own identity") {
        auto verify = plan.stages.back();
        verify.id = "optional_verify";
        verify.enabled = false;
        plan.stages.push_back(verify);
    }
    const auto json = serialize_plugin_routing_plan_json(plan, RouterOptions{});
    const auto parsed = parse_routing_plan_json(json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    CHECK(serialize_plugin_routing_plan_json(parsed.plan) == json);
}

TEST_CASE("the plugin plan retains a route scale", "[routing_plan][clearance_scale]") {
    auto plan = make_default_autoroute_plan();
    CHECK(serialize_plugin_routing_plan_json(plan).find("clearance_scale") == std::string::npos);
    std::get<RouteStageParams>(plan.stages[0].params).clearance_scale = 1.234567890123;
    const auto parsed = parse_routing_plan_json(serialize_plugin_routing_plan_json(plan));
    REQUIRE(parsed.ok);
    bool found = false;
    for (const auto& stage : parsed.plan.stages) {
        if (stage.kind != PlanStageKind::Route) continue;
        found = true;
        CHECK(std::get<RouteStageParams>(stage.params).clearance_scale == 1.234567890123);
    }
    REQUIRE(found);
}

TEST_CASE("the default route keeps the same session without a scale", "[routing_plan][clearance_scale]") {
    const Board board = make_simple_2layer_board();
    RoutingPlan plan = make_default_autoroute_plan();
    plan.stages.resize(1);
    CHECK(serialize_routing_plan_json(plan).find("clearance_scale") == std::string::npos);
    RoutingPlanRunnerOptions options;
    options.threads_override = 1;
    const auto original = RoutingPlanRunner(options).run(board, plan);
    std::get<RouteStageParams>(plan.stages[0].params).clearance_scale = 1;
    const auto unit = RoutingPlanRunner(options).run(board, plan);
    REQUIRE(original.ok);
    REQUIRE(unit.ok);
    CHECK(render_ses(board, original.result) == render_ses(board, unit.result));
    CHECK(original.result.expansions == unit.result.expansions);
    CHECK(verify_routes(board, original.result, options.base_options).empty());
    for (int n = 0; n < static_cast<int>(board.nets.size()); ++n)
        CHECK(copper_connected(board, original.result, n));
}

TEST_CASE("a wide route stage keeps rule floors and releases the extra space for the next stage",
          "[routing_plan][clearance_scale]") {
    BoardSpec spec;
    spec.layers = 1;
    spec.with_via = false;
    spec.width = 200;
    spec.clearance = 100;
    spec.comps = {{"SMD1", "U1", 3000, 5000}, {"SMD1", "U2", 17000, 5000}};
    spec.nets = {{"A", {"U1-1", "U2-1"}}};
    Board board = read_dsn(make_dsn(spec));
    auto gap = [&](double half) {
        board.keepouts.resize(2);
        board.keepouts[0].shape = Shape::rect(9000, -100, 11000, 5000 - half);
        board.keepouts[1].shape = Shape::rect(9000, 5000 + half, 11000, 10100);
    };
    RoutingPlanRunnerOptions options;
    options.threads_override = 1;
    options.base_options.grid_um = 50;
    options.base_options.min_clearance_um = 200;
    RoutingPlan plan = make_default_autoroute_plan();
    plan.stages.resize(1);
    auto& route = std::get<RouteStageParams>(plan.stages[0].params);
    route.clearance_scale = 1.5;
    gap(360);
    const auto wide = RoutingPlanRunner(options).run(board, plan);
    REQUIRE(wide.stages_executed == 1);
    CHECK(wide.final_metrics.connections_routed == 0);
    CHECK_FALSE(copper_connected(board, wide.result, 0));
    CHECK(board.nets[0].clearance == 100);
    SECTION("the final route uses the original board floor") {
        plan.stages.push_back({"finish", PlanStageKind::Route, true, true, false, RouteStageParams{}});
        const auto finish = RoutingPlanRunner(options).run(board, plan);
        REQUIRE(finish.stages_executed == 2);
        CHECK(finish.final_metrics.connections_routed == 1);
        CHECK(verify_routes(board, finish.result, options.base_options).empty());
        CHECK(copper_connected(board, finish.result, 0));
    }
    SECTION("the cap limits the increase and never reduces a wider net rule") {
        gap(700);
        route.clearance_scale = std::numeric_limits<double>::max();
        const auto capped = RoutingPlanRunner(options).run(board, plan);
        CHECK(copper_connected(board, capped.result, 0));
        CHECK(verify_routes(board, capped.result, options.base_options).empty());
        board.nets[0].clearance = 700;
        const auto strict = RoutingPlanRunner(options).run(board, plan);
        CHECK(strict.final_metrics.connections_routed == 0);
        CHECK_FALSE(copper_connected(board, strict.result, 0));
    }
}

TEST_CASE("the clearance scale key applies only to a route stage", "[routing_plan][clearance_scale]") {
    const auto parsed = parse_routing_plan_json(R"({
        "schema_version": 1, "stages": [
            {"stage": "route", "params": {"clearance_scal": 1.5}},
            {"stage": "verify", "params": {"clearance_scale": 1.5}}
        ]})");
    REQUIRE_FALSE(parsed.ok);
    CHECK(has_error_at(parsed.errors, "stages[0].params.clearance_scal", "unknown"));
    CHECK(has_error_at(parsed.errors, "stages[1].params.clearance_scale", "unknown"));
}

TEST_CASE("routing_plan: suggest only keys from the current object", "[routing_plan][name_hint]") {
    const auto parsed = parse_routing_plan_json(R"({
        "schema_version":1, "fail_fas":true, "stages":[
            {"stage":"auto_planes","enabld":true,"params":{"auto_detec":true}},
            {"stage":"escape","params":{"target_ref":[]}},
            {"stage":"diff_pairs","params":{"mod":"joint","pair_rules":[{"widht_um":1}]}},
            {"stage":"route","params":{"threds":1,"max_log_line":1,"abc\nxyz":1}},
            {"stage":"length_match","params":{"time_matchin":true,"groups":[{"targe_mm":1}]}},
            {"stage":"cleanup_hygiene","params":{"teardrop":true}},
            {"stage":"verify","params":{"refil_zones":true}}
        ]
    })");
    REQUIRE_FALSE(parsed.ok);
    const auto& errors = parsed.errors;
    CHECK(has_error_at(errors, "fail_fas", "Did you mean 'fail_fast'?"));
    CHECK(has_error_at(errors, "stages[0].enabld", "Did you mean 'enabled'?"));
    CHECK(has_error_at(errors, "stages[0].params.auto_detec", "Did you mean 'auto_detect'?"));
    CHECK(has_error_at(errors, "stages[1].params.target_ref", "Did you mean 'target_refs'?"));
    CHECK(has_error_at(errors, "stages[2].params.mod", "Did you mean 'mode'?"));
    CHECK(has_error_at(errors, "stages[2].params.pair_rules[0].widht_um", "Did you mean 'width_um'?"));
    CHECK(has_error_at(errors, "stages[3].params.threds", "Did you mean 'threads'?"));
    CHECK(has_error_at(errors, "stages[3].params.max_log_line", "'max_log_line'. See --help."));
    CHECK(has_error_at(errors, "stages[3].params.abc\nxyz", "'abc\\nxyz'. See --help."));
    CHECK(has_error_at(errors, "stages[4].params.time_matchin", "Did you mean 'time_matching'?"));
    CHECK(has_error_at(errors, "stages[4].params.groups[0].targe_mm", "Did you mean 'target_mm'?"));
    CHECK(has_error_at(errors, "stages[5].params.teardrop", "Did you mean 'teardrops'?"));
    CHECK(has_error_at(errors, "stages[6].params.refil_zones", "Did you mean 'refill_zones'?"));
    for (const auto& e : errors) {
        CHECK(e.unknown_key);
        CHECK(e.format().find_first_of("\r\n") == std::string::npos);
        CHECK(e.line > 0);
        CHECK(e.column > 0);
    }
}

TEST_CASE("routing_plan: constraint and zone hints stay in their objects", "[routing_plan][name_hint]") {
    const auto parsed = parse_routing_plan_json(R"({
        "schema_version":1, "pin_constraint":[],
        "pin_constraints":[{"topolog":"star","delays":[{"min_p":1}]}],
        "zone_families":[{"emit_multilaye":true,"members":[{"pad_margin_u":1,
            "parallel_transfer":{"via_pith_um":1,"min_vias":1,"pad_margin_u":1}}]}],
        "stages":[{"stage":"auto_planes","params":{"power_stage_pour":true}}]
    })");
    REQUIRE_FALSE(parsed.ok);
    const auto& errors = parsed.errors;
    CHECK(has_error_at(errors, "pin_constraint", "Did you mean 'pin_constraints'?"));
    CHECK(has_error_at(errors, "pin_constraints[0].topolog", "Did you mean 'topology'?"));
    CHECK(has_error_at(errors, "pin_constraints[0].delays[0].min_p", "Did you mean 'min_ps'?"));
    CHECK(has_error_at(errors, "zone_families[0].emit_multilaye", "Did you mean 'emit_multilayer'?"));
    const std::string member = "zone_families[0].members[0].";
    CHECK(has_error_at(errors, member + "pad_margin_u", "Did you mean 'pad_margin_um'?"));
    CHECK(has_error_at(errors, member + "parallel_transfer.via_pith_um", "Did you mean 'via_pitch_um'?"));
    CHECK(has_error_at(errors, member + "parallel_transfer.pad_margin_u", "'pad_margin_u'. See --help."));
    CHECK(has_error_at(errors, "stages[0].params.power_stage_pour", "Did you mean 'power_stage_pours'?"));
}

TEST_CASE("routing_plan: plugin keys use the plugin schema", "[routing_plan][name_hint]") {
    const auto parsed = parse_routing_plan_json(R"({
        "kind":"hyperroute_routing_plan", "schema_version":1, "prese":"standard",
        "gates":{"zero_new_dr":true}, "execution":{"max_log_line":1},
        "stages":[
            {"id":"rules","enabled":true,"option":{},"options":{"strict_size":true}},
            {"id":"planes","enabled":true,"options":{"auto_plane":true}},
            {"id":"fanout","enabled":true,"options":{"bga_ref":[]}},
            {"id":"differential","enabled":true,"options":{"routing_mod":"joint"}},
            {"id":"route","enabled":true,"options":{"live_por":1234}},
            {"id":"matching_audit","enabled":true,"options":{"si_audi":true}}
        ]
    })");
    REQUIRE_FALSE(parsed.ok);
    const auto& errors = parsed.errors;
    CHECK(has_error_at(errors, "prese", "Did you mean 'preset'?"));
    CHECK(has_error_at(errors, "gates.zero_new_dr", "Did you mean 'zero_new_drc'?"));
    CHECK(has_error_at(errors, "execution.max_log_line", "Did you mean 'max_log_lines'?"));
    CHECK(has_error_at(errors, "stages[0].option", "Did you mean 'options'?"));
    CHECK(has_error_at(errors, "stages[0].options.strict_size", "Did you mean 'strict_sizes'?"));
    CHECK(has_error_at(errors, "stages[1].options.auto_plane", "Did you mean 'auto_planes'?"));
    CHECK(has_error_at(errors, "stages[2].options.bga_ref", "Did you mean 'bga_refs'?"));
    CHECK(has_error_at(errors, "stages[3].options.routing_mod", "Did you mean 'routing_mode'?"));
    CHECK(has_error_at(errors, "stages[4].options.live_por", "Did you mean 'live_port'?"));
    CHECK(has_error_at(errors, "stages[5].options.si_audi", "Did you mean 'si_audit'?"));
}

TEST_CASE("routing_plan: strict unknown-key and schema validation rejection", "[routing_plan]") {
    SECTION("unknown top-level and stage keys report exact JSON path") {
        const std::string bad = R"({
          "schema_version": 1,
          "extra_root_key": 123,
          "stages": [
            {"stage": "route"},
            {"stage": "verify", "unknown_opt": true}
          ]
        })";
        const PlanParseResult r = parse_routing_plan_json(bad);
        REQUIRE_FALSE(r.ok);
        CHECK(has_error_at(r.errors, "extra_root_key", "unknown top-level key"));
        CHECK(has_error_at(r.errors, "stages[1].unknown_opt", "unknown stage key"));
    }

    SECTION("unknown stage parameter keys in every stage kind") {
        const std::string bad = R"({
          "schema_version": 1,
          "stages": [
            {"id": "s0", "stage": "auto_planes", "params": {"bogus_ap": 1}},
            {"id": "s1", "stage": "escape", "params": {"bogus_esc": true}},
            {"id": "s2", "stage": "diff_pairs", "params": {"bogus_dp": 2, "pair_rules": [{"name": "P1", "bogus_pr": 3}]}},
            {"id": "s3", "stage": "route", "params": {"bogus_rt": false}},
            {"id": "s4", "stage": "length_match", "params": {"bogus_lm": 0, "groups": [{"name": "G1", "net_patterns": ["A"], "bogus_grp": 1}]}},
            {"id": "s5", "stage": "cleanup_hygiene", "params": {"bogus_cl": true}},
            {"id": "s6", "stage": "verify", "params": {"bogus_vf": false}}
          ]
        })";
        const PlanParseResult r = parse_routing_plan_json(bad);
        REQUIRE_FALSE(r.ok);
        CHECK(has_error_at(r.errors, "stages[0].params.bogus_ap"));
        CHECK(has_error_at(r.errors, "stages[1].params.bogus_esc"));
        CHECK(has_error_at(r.errors, "stages[2].params.bogus_dp"));
        CHECK(has_error_at(r.errors, "stages[2].params.pair_rules[0].bogus_pr"));
        CHECK(has_error_at(r.errors, "stages[3].params.bogus_rt"));
        CHECK(has_error_at(r.errors, "stages[4].params.bogus_lm"));
        CHECK(has_error_at(r.errors, "stages[4].params.groups[0].bogus_grp"));
        CHECK(has_error_at(r.errors, "stages[5].params.bogus_cl"));
        CHECK(has_error_at(r.errors, "stages[6].params.bogus_vf"));
    }

    SECTION("invalid schema_version, missing fields, duplicate/empty stage names and ids") {
        CHECK(has_error_at(parse_routing_plan_json(R"({})").errors, "schema_version"));
        CHECK(has_error_at(parse_routing_plan_json(R"({})").errors, "stages"));
        CHECK(has_error_at(parse_routing_plan_json(R"({"schema_version": 2, "stages": [{"stage": "route"}]})").errors,
                           "schema_version", "unsupported"));
        CHECK(has_error_at(parse_routing_plan_json(R"({"schema_version": 1.5, "stages": [{"stage": "route"}]})").errors,
                           "schema_version", "expected integer"));
        CHECK(has_error_at(parse_routing_plan_json(R"({"schema_version": "1", "stages": [{"stage": "route"}]})").errors,
                           "schema_version", "expected integer"));
        CHECK(has_error_at(parse_routing_plan_json(R"({"schema_version": 1, "stages": "bad"})").errors,
                           "stages", "expected array"));
        CHECK(has_error_at(parse_routing_plan_json(R"({"schema_version": 1, "stages": []})").errors,
                           "stages", "at least one"));

        const std::string bad_stages = R"({
          "schema_version": 1,
          "stages": [
            123,
            {},
            {"stage": ""},
            {"stage": "nonexistent"},
            {"id": "", "stage": "route"},
            {"id": "dup", "stage": "route", "enabled": "yes", "params": 42},
            {"id": "dup", "stage": "verify"}
          ]
        })";
        const PlanParseResult rs = parse_routing_plan_json(bad_stages);
        REQUIRE_FALSE(rs.ok);
        CHECK(has_error_at(rs.errors, "stages[0]", "expected stage object"));
        CHECK(has_error_at(rs.errors, "stages[1].stage", "missing required"));
        CHECK(has_error_at(rs.errors, "stages[2].stage", "must not be empty"));
        CHECK(has_error_at(rs.errors, "stages[3].stage", "unknown stage"));
        CHECK(has_error_at(rs.errors, "stages[5].enabled", "expected boolean"));
        CHECK(has_error_at(rs.errors, "stages[5].params", "expected params object"));

        const PlanParseResult dup = parse_routing_plan_json(R"({
          "schema_version": 1,
          "stages": [
            {"id": "same", "stage": "route"},
            {"id": "same", "stage": "verify"}
          ]
        })");
        REQUIRE_FALSE(dup.ok);
        CHECK(has_error_at(dup.errors, "stages[1].id", "duplicate stage id"));

        const PlanParseResult empty_id = parse_routing_plan_json(R"({
          "schema_version": 1,
          "stages": [{"id": "", "stage": "route"}]
        })");
        REQUIRE_FALSE(empty_id.ok);
        CHECK(has_error_at(empty_id.errors, "stages[0].id", "non-empty"));
    }

    SECTION("wrong value types and out-of-range numeric parameters") {
        const std::string bad_types = R"({
          "schema_version": 1,
          "name": 5,
          "fail_fast": "no",
          "stages": [
            {"id": "a", "stage": "auto_planes", "params": {"plane_specs": "GND:In1.Cu", "solid_nets": [123], "plane_share_um": "10"}},
            {"id": "d", "stage": "diff_pairs", "params": {"mode": "invalid", "pair_rules": "nope", "skew_budget_mm": true}},
            {"id": "d2", "stage": "diff_pairs", "params": {"pair_rules": [42]}},
            {"id": "r", "stage": "route", "params": {"incremental": "invalid", "portfolio": 2.5}},
            {"id": "l", "stage": "length_match", "params": {"groups": "nope"}},
            {"id": "l2", "stage": "length_match", "params": {"groups": [99]}}
          ]
        })";
        const PlanParseResult rt = parse_routing_plan_json(bad_types);
        REQUIRE_FALSE(rt.ok);
        CHECK(has_error_at(rt.errors, "name", "expected string"));
        CHECK(has_error_at(rt.errors, "fail_fast", "expected boolean"));
        CHECK(has_error_at(rt.errors, "stages[0].params.plane_specs", "expected array"));
        CHECK(has_error_at(rt.errors, "stages[0].params.solid_nets[0]", "expected string"));
        CHECK(has_error_at(rt.errors, "stages[0].params.plane_share_um", "expected finite number"));
        CHECK(has_error_at(rt.errors, "stages[1].params.mode", "unknown diff_pairs mode"));
        CHECK(has_error_at(rt.errors, "stages[1].params.pair_rules", "expected array"));
        CHECK(has_error_at(rt.errors, "stages[1].params.skew_budget_mm", "expected finite number"));
        CHECK(has_error_at(rt.errors, "stages[2].params.pair_rules[0]", "expected pair rule object"));
        CHECK(has_error_at(rt.errors, "stages[3].params.incremental", "unknown incremental mode"));
        CHECK(has_error_at(rt.errors, "stages[3].params.portfolio", "expected integer"));
        CHECK(has_error_at(rt.errors, "stages[4].params.groups", "expected array"));
        CHECK(has_error_at(rt.errors, "stages[5].params.groups[0]", "expected length-match group object"));

        const std::string bad_ranges = R"({
          "schema_version": 1,
          "stages": [
            {"id": "ap", "stage": "auto_planes", "params": {"plane_specs": ["MALFORMED"], "plane_share_um": -5, "solid_nets": [""]}},
            {"id": "es", "stage": "escape", "params": {"target_refs": [""], "target_classes": [""]}},
            {"id": "dp", "stage": "diff_pairs", "params": {
              "skew_budget_mm": -1.0,
              "skew_budget_ps": -2.0,
              "pair_rules": [
                {"name": "", "width_um": -10, "gap_um": -5, "skew_budget_mm": -0.1, "skew_budget_ps": -0.2},
                {"name": "P1", "width_um": 100, "gap_um": 100},
                {"name": "P1", "width_um": 100, "gap_um": 100}
              ]
            }},
            {"id": "rt", "stage": "route", "params": {"portfolio": 0, "threads": -1, "max_iterations": 0, "net_patterns": [""], "protect_nets": [""]}},
            {"id": "rt2", "stage": "route", "params": {"portfolio": 17, "threads": 300, "max_iterations": 20000}},
            {"id": "lm", "stage": "length_match", "params": {
              "tolerance_mm": -0.1,
              "tolerance_ps": -0.1,
              "groups": [
                {"name": "", "net_patterns": [], "target_mm": 0.0, "target_ps": -1.0, "tolerance_mm": -1.0, "tolerance_ps": -1.0},
                {"name": "G", "net_patterns": [""]},
                {"name": "G", "net_patterns": ["A"]}
              ]
            }},
            {"id": "vf", "stage": "verify", "params": {"min_routed_ratio": 1.5}}
          ]
        })";
        const PlanParseResult rr = parse_routing_plan_json(bad_ranges);
        REQUIRE_FALSE(rr.ok);
        CHECK(has_error_at(rr.errors, "stages[0].params.plane_specs[0]"));
        CHECK(has_error_at(rr.errors, "stages[0].params.plane_share_um"));
        CHECK(has_error_at(rr.errors, "stages[0].params.solid_nets[0]"));
        CHECK(has_error_at(rr.errors, "stages[1].params.target_refs[0]"));
        CHECK(has_error_at(rr.errors, "stages[1].params.target_classes[0]"));
        CHECK(has_error_at(rr.errors, "stages[2].params.skew_budget_mm"));
        CHECK(has_error_at(rr.errors, "stages[2].params.skew_budget_ps"));
        CHECK(has_error_at(rr.errors, "stages[2].params.pair_rules[0].name"));
        CHECK(has_error_at(rr.errors, "stages[2].params.pair_rules[0].width_um"));
        CHECK(has_error_at(rr.errors, "stages[2].params.pair_rules[0].gap_um"));
        CHECK(has_error_at(rr.errors, "stages[2].params.pair_rules[2].name", "duplicate"));
        CHECK(has_error_at(rr.errors, "stages[3].params.portfolio"));
        CHECK(has_error_at(rr.errors, "stages[3].params.threads"));
        CHECK(has_error_at(rr.errors, "stages[3].params.max_iterations"));
        CHECK(has_error_at(rr.errors, "stages[3].params.net_patterns[0]"));
        CHECK(has_error_at(rr.errors, "stages[3].params.protect_nets[0]"));
        CHECK(has_error_at(rr.errors, "stages[4].params.portfolio"));
        CHECK(has_error_at(rr.errors, "stages[4].params.threads"));
        CHECK(has_error_at(rr.errors, "stages[4].params.max_iterations"));
        CHECK(has_error_at(rr.errors, "stages[5].params.tolerance_mm"));
        CHECK(has_error_at(rr.errors, "stages[5].params.groups[0].name"));
        CHECK(has_error_at(rr.errors, "stages[5].params.groups[0].net_patterns"));
        CHECK(has_error_at(rr.errors, "stages[5].params.groups[0].target_mm"));
        CHECK(has_error_at(rr.errors, "stages[5].params.groups[0].target_ps"));
        CHECK(has_error_at(rr.errors, "stages[5].params.groups[1].net_patterns[0]"));
        CHECK(has_error_at(rr.errors, "stages[5].params.groups[2].name", "duplicate"));
        CHECK(has_error_at(rr.errors, "stages[6].params.min_routed_ratio"));
    }

    SECTION("programmatic variant mismatch caught by validate_routing_plan") {
        RoutingPlan p;
        PlanStage st;
        st.id = "bad_variant";
        st.kind = PlanStageKind::Verify;
        st.params = RouteStageParams{};  // wrong variant alternative
        p.stages.push_back(st);
        const auto errs = validate_routing_plan(p);
        CHECK(has_error_at(errs, "stages[0].params", "does not match"));
    }
}

TEST_CASE("routing_plan: malformed JSON syntax errors", "[routing_plan]") {
    const std::vector<std::string> bad_inputs = {
        "",
        "   ",
        "[]",
        "{} trailing",
        R"({"schema_version": 1, "schema_version": 1})",
        R"({unquoted: 1})",
        R"({"a" 1})",
        R"({"a": 1 "b": 2})",
        R"({"a": 1)",
        R"({"a": [1, 2)",
        R"({"a": [1 2]})",
        R"({"a": "unterminated)",
        "{\"a\": \"ctrl\x01char\"}",
        R"({"a": "bad\escape"})",
        R"({"a": "bad\")",
        R"({"a": "\u12"})",
        R"({"a": "\u123Z"})",
        R"({"a": "\uD83D"})",
        R"({"a": "\uD83D\u0041"})",
        R"({"a": "\uDC00"})",
        R"({"a": -})",
        R"({"a": 01})",
        R"({"a": 1.})",
        R"({"a": 1e+})",
        R"({"a": 1e400})",
        R"({"a": @})",
        R"({"a": )",
    };
    for (const auto& s : bad_inputs) {
        const PlanParseResult r = parse_routing_plan_json(s);
        INFO("input: " << s);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.errors.empty());
    }

    // Excessive nesting depth (> 64) rejected cleanly without stack overflow.
    std::string deep;
    for (int i = 0; i < 70; ++i) deep += "[";
    for (int i = 0; i < 70; ++i) deep += "]";
    const PlanParseResult rdeep = parse_routing_plan_json(deep);
    CHECK_FALSE(rdeep.ok);
    CHECK_THAT(rdeep.errors[0].message, ContainsSubstring("depth"));
}

TEST_CASE("routing_plan: live execution, presets, and 1t vs 4t byte-identical replay", "[routing_plan]") {
    SECTION("default autoroute preset on 2-layer board: complete-clean and 1t == 4t") {
        const Board board = make_simple_2layer_board();
        const RoutingPlan preset = make_default_autoroute_plan();
        REQUIRE(validate_routing_plan(preset).empty());

        const std::string plan_json = serialize_routing_plan_json(preset);
        const PlanParseResult reparsed = parse_routing_plan_json(plan_json);
        REQUIRE(reparsed.ok);
        CHECK(reparsed.plan == preset);

        RoutingPlanRunnerOptions opt1;
        opt1.threads_override = 1;
        RoutingPlanRunner runner1(opt1);
        const PlanExecutionReport rep1 = runner1.run_json(board, plan_json);

        RoutingPlanRunnerOptions opt4;
        opt4.threads_override = 4;
        RoutingPlanRunner runner4(opt4);
        const PlanExecutionReport rep4 = runner4.run_json(board, plan_json);

        REQUIRE(rep1.ok);
        CHECK(rep1.verdict == PlanVerdict::CompleteClean);
        CHECK(rep1.final_metrics.drc_violations == 0);
        CHECK(rep1.final_metrics.connections == 4);
        CHECK(rep1.final_metrics.connections_routed == 4);
        CHECK(rep1.final_metrics.unrouted_connections == 0);
        CHECK(rep1.stages_executed == 3);
        CHECK(rep1.stages_rolled_back == 0);
        CHECK(verify_routes(board, rep1.result, opt1.base_options).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
            CHECK(copper_connected(board, rep1.result, ni));
        }

        // Byte-identical .ses and canonical deterministic JSON report across 1t vs 4t!
        CHECK(render_ses(board, rep1.result) == render_ses(board, rep4.result));
        const std::string det_json1 = format_plan_report_json(rep1, false);
        const std::string det_json4 = format_plan_report_json(rep4, false);
        CHECK(det_json1 == det_json4);
        CHECK_THAT(det_json1, ContainsSubstring("\"verdict\": \"complete-clean\""));
        CHECK(det_json1.find("\"total_seconds\"") == std::string::npos);

        const std::string timed_json1 = format_plan_report_json(rep1, true);
        CHECK_THAT(timed_json1, ContainsSubstring("\"total_seconds\""));
        CHECK_THAT(timed_json1, ContainsSubstring("\"seconds\""));
    }

    SECTION("power-plane autoroute preset on 4-layer board: planes -> route -> verify") {
        const Board board = make_4layer_plane_board();
        const RoutingPlan preset = make_power_plane_autoroute_plan(
            {"GND:In1.Cu", "+3V3:In2.Cu", "+5V:In2.Cu"}, 1500.0, {"GND"}, true);
        REQUIRE(validate_routing_plan(preset).empty());
        const std::string plan_json = serialize_routing_plan_json(preset);

        RoutingPlanRunnerOptions opt1;
        opt1.threads_override = 1;
        const PlanExecutionReport rep1 = RoutingPlanRunner(opt1).run_json(board, plan_json);

        RoutingPlanRunnerOptions opt4;
        opt4.threads_override = 4;
        const PlanExecutionReport rep4 = RoutingPlanRunner(opt4).run_json(board, plan_json);

        REQUIRE(rep1.ok);
        CHECK(rep1.verdict == PlanVerdict::CompleteClean);
        CHECK(rep1.final_metrics.drc_violations == 0);
        CHECK(rep1.final_metrics.unrouted_connections == 0);
        CHECK_FALSE(rep1.result.power_planes.zones.empty());
        CHECK(render_ses(board, rep1.result) == render_ses(board, rep4.result));
        CHECK(format_plan_report_json(rep1, false) == format_plan_report_json(rep4, false));
    }

    SECTION("all 7 stage kinds with custom handlers for native-only stages, disabled stage skip, and in-place cleanup") {
        const Board board = make_4layer_plane_board();
        RoutingPlan plan;
        plan.name = "all-adapters";

        // This job has no refill adapter to check thermal spokes on the GND pads.
        PlanStage ap{"auto_planes", PlanStageKind::AutoPlanes, true, true, false,
                     AutoPlanesStageParams{{}, 0.0, {"GND"}, true, true}};
        PlanStage esc{"escape", PlanStageKind::Escape, true, true, false,
                      EscapeStageParams{true, false, {}, {}}};
        PlanStage dp{"diff_pairs", PlanStageKind::DiffPairs, true, true, false, DiffPairsStageParams{}};
        PlanStage disabled{"disabled_stage", PlanStageKind::LengthMatch, false, true, false, LengthMatchStageParams{}};

        RouteStageParams rp;
        rp.net_patterns = {"DATA*", "GND", "+3V3", "+5V", "NONEXISTENT_NET"};
        rp.protect_nets = {};
        rp.incremental = IncrementalMode::Off;
        PlanStage rt{"route", PlanStageKind::Route, true, true, false, rp};

        PlanStage lm{"length_match", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}};
        PlanStage cl{"cleanup_hygiene", PlanStageKind::CleanupHygiene, true, true, false,
                     CleanupHygieneStageParams{true, false, false, false}};
        PlanStage vf{"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}};

        plan.stages = {ap, esc, dp, disabled, rt, lm, cl, vf};
        REQUIRE(validate_routing_plan(plan).empty());

        RoutingPlanRunnerOptions ropt;
        ropt.base_options.cleanup = false;
        ropt.threads_override = 1;
        RoutingPlanRunner runner(ropt);
        runner.set_stage_handler(PlanStageKind::DiffPairs, [](const PlanStage&, PlanStageContext&) {
            PlanStageOutcome out;
            out.note = "custom diff_pairs handler";
            return out;
        });
        runner.set_stage_handler(PlanStageKind::LengthMatch, [](const PlanStage&, PlanStageContext&) {
            PlanStageOutcome out;
            out.note = "custom length_match handler";
            return out;
        });
        const PlanExecutionReport rep = runner.run(board, plan);

        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK(rep.stages_skipped == 1);
        CHECK(rep.stages_executed == 7);
        CHECK(rep.stages[3].skipped);
        CHECK(rep.stages[3].note == "disabled");
        CHECK_THAT(rep.stages[6].note, ContainsSubstring("cleanup=on"));
        CHECK(rep.final_metrics.drc_violations == 0);
    }
}

TEST_CASE("a rollback restores copper and retains the early stop", "[routing_plan][item591]") {
    const auto board = make_simple_2layer_board();
    const auto plan = make_default_autoroute_plan();
    RoutingPlanRunnerOptions options;
    options.threads_override = 1;
    RoutingPlanRunner runner(options);
    const bool stop_in_result = GENERATE(false, true);
    runner.set_stage_id_handler("cleanup_hygiene", [stop_in_result](const PlanStage&, PlanStageContext& ctx) {
        ctx.result.nets.at(0).wires.clear();
        PlanStageOutcome out;
        if (stop_in_result) {
            ctx.result.stopped_early = true;
            ctx.result.time_limit_phase = "cleanup";
        } else {
            out.stopped_early = true;
            out.time_limit_phase = "cleanup";
        }
        return out;
    });
    const auto report = runner.run(board, plan);
    REQUIRE(report.stages.size() == 3);
    REQUIRE(report.stages[1].rolled_back);
    CHECK(report.stages[1].stopped_early);
    CHECK(report.stages[2].executed);
    CHECK_FALSE(report.stages[2].stopped_early);
    CHECK(report.stopped_early);
    CHECK(report.result.stopped_early);
    CHECK(report.time_limit_phase == "cleanup");
    CHECK(report.result.time_limit_phase == "cleanup");
    CHECK(report.verdict == PlanVerdict::Incomplete);
    CHECK_FALSE(report.ok);
    CHECK(verify_routes(board, report.result, options.base_options).empty());
    for (int n = 0; n < static_cast<int>(board.nets.size()); ++n)
        CHECK(copper_connected(board, report.result, n));
}

TEST_CASE("a clearance measurement is not part of the violation identity", "[routing_plan][item591]") {
    for (const std::string kind : {"clearance", "arc clearance", "arc-to-arc clearance"}) {
        CAPTURE(kind);
        const Violation before{kind + " 0.0001 um < 150 um between A and B", 0, 1, {12, 34}};
        const Violation after{kind + " 9.99e-05 um < 150 um between A and B", 0, 1, {12, 34}};
        CHECK(detail::new_violations({before}, {after}).empty());
        const auto extra = detail::new_violations({before}, {after, after});
        REQUIRE(extra.size() == 1);
        CHECK(extra.front().what == after.what);
        const Violation stricter{kind + " 0.0001 um < 200 um between A and B", 0, 1, {12, 34}};
        CHECK(detail::count_new_violations({before}, {stricter}) == 1);
    }
    const Violation wire{"clearance 10 um < 150 um between A and B", 0, 1, {12, 34}};
    const Violation arc{"arc clearance 10 um < 150 um between A and B", 0, 1, {12, 34}};
    CHECK(detail::count_new_violations({wire}, {arc}) == 1);
}

TEST_CASE("routing_plan: step-level improvement gate and automatic rollback", "[routing_plan]") {
    const Board board = make_simple_2layer_board();

    // Baseline single-stage route for exact copper comparison.
    RoutingPlanRunnerOptions base_opt;
    base_opt.threads_override = 1;
    const PlanExecutionReport baseline = RoutingPlanRunner(base_opt).run(board, make_default_autoroute_plan());
    REQUIRE(baseline.ok);
    const std::string baseline_ses = render_ses(board, baseline.result);

    SECTION("rollback when post-route stage introduces a real DRC violation") {
        RoutingPlan plan = make_default_autoroute_plan();
        PlanStage bad{"bad_drc", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}};
        plan.stages.insert(plan.stages.begin() + 2, bad);

        RoutingPlanRunner runner(base_opt);
        runner.set_stage_id_handler("bad_drc", [](const PlanStage&, PlanStageContext& ctx) {
            // Add an illegal wire on net 0 directly across net 1's pad (U1-2 at 7000, 5000).
            RoutedWire illegal;
            illegal.layer = 0;
            illegal.width = 250.0;
            illegal.pts = {{5000.0, 5000.0}, {19000.0, 5000.0}};
            ctx.result.nets[0].wires.push_back(illegal);
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteEscalated);
        CHECK(rep.stages_rolled_back == 1);
        REQUIRE(rep.stages[2].rolled_back);
        CHECK_THAT(rep.stages[2].rollback_reason, ContainsSubstring("DRC violations increased"));
        CHECK(rep.stages[2].after.drc_violations > 0);
        CHECK(rep.stages[2].kept.drc_violations == 0);
        CHECK(rep.final_metrics.drc_violations == 0);
        // Exact pre-stage copper restored byte-for-byte!
        CHECK(render_ses(board, rep.result) == baseline_ses);
    }

    SECTION("rollback when post-route stage drops a routed connection") {
        RoutingPlan plan = make_default_autoroute_plan();
        PlanStage drop{"drop_conn", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{}};
        plan.stages[1] = drop;

        RoutingPlanRunner runner(base_opt);
        runner.set_stage_handler(PlanStageKind::CleanupHygiene, [](const PlanStage&, PlanStageContext& ctx) {
            ctx.result.nets[0].wires.clear();
            ctx.result.nets[0].vias.clear();
            ctx.result.nets[0].connections_routed = 0;
            ctx.result.connections_routed -= 1;
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteEscalated);
        CHECK(rep.stages_rolled_back == 1);
        REQUIRE(rep.stages[1].rolled_back);
        CHECK_THAT(rep.stages[1].rollback_reason, ContainsSubstring("unrouted connections increased"));
        CHECK(render_ses(board, rep.result) == baseline_ses);
    }

    SECTION("strict_objective rolls back via increase and track length increase; non-strict accepts") {
        // 1) Strict via increase -> rolled back
        {
            RoutingPlan plan = make_default_autoroute_plan();
            PlanStage extra_via{"extra_via", PlanStageKind::LengthMatch, true, true, true, LengthMatchStageParams{}};
            plan.stages.insert(plan.stages.begin() + 2, extra_via);

            RoutingPlanRunner runner(base_opt);
            runner.set_stage_id_handler("extra_via", [](const PlanStage&, PlanStageContext& ctx) {
                // Place an extra legal via on net 0 far from other nets to isolate the strict via gate.
                RoutedVia v;
                v.padstack = 0;
                v.pos = {2000.0, 2000.0};
                ctx.result.nets[0].vias.push_back(v);
                return PlanStageOutcome{};
            });

            const PlanExecutionReport rep = runner.run(board, plan);
            REQUIRE(rep.ok);
            CHECK(rep.stages[2].rolled_back);
            CHECK_THAT(rep.stages[2].rollback_reason, ContainsSubstring("vias increased"));
            CHECK(render_ses(board, rep.result) == baseline_ses);
        }

        // 2) Strict track-length increase -> rolled back; non-strict -> accepted
        for (bool strict : {true, false}) {
            RoutingPlan plan = make_default_autoroute_plan();
            PlanStage detour{"detour", PlanStageKind::LengthMatch, true, true, strict, LengthMatchStageParams{}};
            plan.stages.insert(plan.stages.begin() + 2, detour);

            RoutingPlanRunner runner(base_opt);
            runner.set_stage_id_handler("detour", [](const PlanStage&, PlanStageContext& ctx) {
                RoutedWire extra;
                extra.layer = 0;
                extra.width = 250.0;
                extra.pts = {{2000.0, 2000.0}, {4000.0, 2000.0}};
                ctx.result.nets[0].wires.push_back(extra);
                return PlanStageOutcome{};
            });

            const PlanExecutionReport rep = runner.run(board, plan);
            REQUIRE(rep.ok);
            if (strict) {
                CHECK(rep.stages[2].rolled_back);
                CHECK_THAT(rep.stages[2].rollback_reason, ContainsSubstring("track length increased"));
                CHECK(render_ses(board, rep.result) == baseline_ses);
            } else {
                CHECK_FALSE(rep.stages[2].rolled_back);
                CHECK(rep.stages[2].delta_track_um == 2000);
                CHECK(rep.verdict == PlanVerdict::CompleteClean);
            }
        }
    }

    SECTION("stage failure rollback and fail_fast halts remaining stages") {
        RoutingPlan plan = make_default_autoroute_plan();
        plan.fail_fast = true;

        RoutingPlanRunner runner(base_opt);
        // Replace handler twice to cover overwrite path as well.
        runner.set_stage_id_handler("cleanup_hygiene", [](const PlanStage&, PlanStageContext&) {
            return PlanStageOutcome{};
        });
        runner.set_stage_id_handler("cleanup_hygiene", [](const PlanStage&, PlanStageContext&) {
            PlanStageOutcome out;
            out.ok = false;
            out.error = "simulated cleanup crash";
            return out;
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        CHECK_FALSE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        CHECK(rep.stages[1].rolled_back);
        CHECK_THAT(rep.stages[1].rollback_reason, ContainsSubstring("simulated cleanup crash"));
        CHECK(rep.stages[2].skipped);
        CHECK(rep.stages[2].note == "skipped due to fail_fast");
        CHECK(rep.stages_skipped == 1);
    }
}

TEST_CASE("routing_plan: incomplete, drc-failed, and invalid-plan verdicts", "[routing_plan]") {
    RoutingPlanRunnerOptions opt;
    opt.threads_override = 1;

    SECTION("incomplete verdict on blocked board with 0 DRC") {
        const Board blocked = make_blocked_board();
        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(blocked, make_default_autoroute_plan());
        CHECK_FALSE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        CHECK(rep.final_metrics.drc_violations == 0);
        CHECK(rep.final_metrics.unrouted_connections == 1);
        CHECK_FALSE(rep.stages.back().ok);
        CHECK_THAT(rep.stages.back().error, ContainsSubstring("routed ratio"));
    }

    SECTION("drc-failed verdict when non-rollback stage leaves DRC violations") {
        const Board board = make_simple_2layer_board();
        RoutingPlan plan = make_default_autoroute_plan();
        PlanStage bad{"unprotected_drc", PlanStageKind::LengthMatch, true, false, false, LengthMatchStageParams{}};
        plan.stages.insert(plan.stages.begin() + 2, bad);

        RoutingPlanRunner runner(opt);
        runner.set_stage_handler(PlanStageKind::LengthMatch, [](const PlanStage&, PlanStageContext&) {
            return PlanStageOutcome{};
        });
        runner.set_stage_handler(PlanStageKind::LengthMatch, [](const PlanStage&, PlanStageContext& ctx) {
            RoutedWire illegal;
            illegal.layer = 0;
            illegal.width = 250.0;
            illegal.pts = {{5000.0, 5000.0}, {19000.0, 5000.0}};
            ctx.result.nets[0].wires.push_back(illegal);
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        CHECK_FALSE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::DrcFailed);
        CHECK(rep.final_metrics.drc_violations > 0);
        CHECK_FALSE(rep.violations.empty());
        CHECK_FALSE(rep.stages.back().ok);
        CHECK_THAT(rep.stages.back().error, ContainsSubstring("DRC violations"));
    }

    SECTION("invalid plan to run() and run_json() populates validation_errors") {
        const Board board = make_simple_2layer_board();
        RoutingPlanRunner runner(opt);

        RoutingPlan invalid;
        invalid.schema_version = 99;
        const PlanExecutionReport r1 = runner.run(board, invalid);
        CHECK_FALSE(r1.ok);
        CHECK_FALSE(r1.validation_errors.empty());
        const std::string j1 = format_plan_report_json(r1, false);
        CHECK_THAT(j1, ContainsSubstring("\"validation_errors\""));
        CHECK_THAT(j1, ContainsSubstring("schema_version"));

        const PlanExecutionReport r2 = runner.run_json(board, R"({"schema_version": 1, "bad": true})");
        CHECK_FALSE(r2.ok);
        CHECK(has_error_at(r2.validation_errors, "bad"));
    }
}

// ---------------------------------------------------------------------------
// Regression tests for PR #220 Copilot review findings (all 12 threads)
// ---------------------------------------------------------------------------

TEST_CASE("routing_plan: review regressions for lossless doubles and strict UTF-8", "[routing_plan]") {
    SECTION("Finding 10: lossless double round-trip with max_digits10 precision") {
        RoutingPlan plan = make_default_autoroute_plan();
        auto& vp = std::get<VerifyStageParams>(plan.stages[2].params);
        vp.min_routed_ratio = 0.12345678901234567;

        PlanStage lm;
        lm.id = "lm_prec";
        lm.kind = PlanStageKind::LengthMatch;
        LengthMatchStageParams lp;
        lp.tolerance_mm = 1.0 / 3.0;
        lp.tolerance_ps = 1e-12;
        PlanLengthMatchGroupSpec grp;
        grp.name = "G0";
        grp.net_patterns = {"SIG_*"};
        grp.target_mm = 1250.1234567890123;
        lp.groups.push_back(grp);
        lm.params = lp;
        plan.stages.insert(plan.stages.begin() + 1, lm);

        const std::string s1 = serialize_routing_plan_json(plan);
        const PlanParseResult p1 = parse_routing_plan_json(s1);
        REQUIRE(p1.ok);
        CHECK(p1.plan == plan);
        CHECK(std::get<VerifyStageParams>(p1.plan.stages[3].params).min_routed_ratio == 0.12345678901234567);
        CHECK(std::get<LengthMatchStageParams>(p1.plan.stages[1].params).tolerance_mm == (1.0 / 3.0));
        CHECK(serialize_routing_plan_json(p1.plan) == s1);
    }

    SECTION("Finding 11: strict RFC 8259 UTF-8 validation in JSON strings") {
        // Valid 2-, 3-, and 4-byte UTF-8 sequences round-trip cleanly.
        const std::string valid_utf8 =
            std::string("{\"schema_version\": 1, \"name\": \"caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80\", "
                        "\"stages\": [{\"stage\": \"route\"}]}");
        const PlanParseResult ok_res = parse_routing_plan_json(valid_utf8);
        REQUIRE(ok_res.ok);
        CHECK(parse_routing_plan_json(serialize_routing_plan_json(ok_res.plan)).plan == ok_res.plan);

        // Malformed UTF-8 byte sequences must be rejected with structured errors at path "name".
        const std::vector<std::string> bad_utf8_names = {
            std::string("\xFF"),              // invalid lead byte
            std::string("\x80"),              // stray continuation byte
            std::string("\xC0\xAF"),          // overlong 2-byte '/'
            std::string("\xE0\x80\xAF"),      // overlong 3-byte
            std::string("\xED\xA0\x80"),      // UTF-8 encoded high surrogate U+D800
            std::string("\xF0\x80\x80\x80"),  // overlong 4-byte
            std::string("\xF4\x90\x80\x80"),  // codepoint > U+10FFFF
            std::string("\xC3"),              // truncated 2-byte
            std::string("\xE6\x97"),          // truncated 3-byte
            std::string("\xF0\x9F\x98"),      // truncated 4-byte
        };
        for (const std::string& bad_name : bad_utf8_names) {
            const std::string doc =
                std::string("{\"schema_version\": 1, \"name\": \"") + bad_name +
                std::string("\", \"stages\": [{\"stage\": \"route\"}]}");
            const PlanParseResult r = parse_routing_plan_json(doc);
            CHECK_FALSE(r.ok);
            CHECK(has_error_at(r.errors, "name", "UTF-8"));
        }
    }
}

TEST_CASE("routing_plan: review regressions for planes, capability checks, and verdicts", "[routing_plan]") {
    const Board board4 = make_4layer_plane_board();
    const Board board2 = make_simple_2layer_board();
    RoutingPlanRunnerOptions opt;
    opt.threads_override = 1;

    SECTION("The live router assigns one rail per layer when the plan prohibits split planes") {
        const auto plan = make_power_plane_autoroute_plan({}, 0.0, {}, false);
        const auto parsed = parse_routing_plan_json(serialize_routing_plan_json(plan));
        REQUIRE(parsed.ok);
        const auto result = RoutingPlanRunner(opt).run(board4, parsed.plan);
        REQUIRE(result.validation_errors.empty());
        REQUIRE(result.stages_executed == 3);
        REQUIRE(result.result.power_planes.zones.size() == 2);
        CHECK(result.result.power_planes.zones[0].layer != result.result.power_planes.zones[1].layer);
        CHECK(verify_routes(board4, result.result, opt.base_options).empty());
        CHECK(copper_connected(board4, result.result, board4.net_index("DATA0")));
        CHECK(copper_connected(board4, result.result, board4.net_index("DATA1")));
        const auto conflict = make_power_plane_autoroute_plan({"+5V:In2.Cu", "+3V3:In2.Cu"}, 0.0, {}, false);
        CHECK_FALSE(parse_routing_plan_json(serialize_routing_plan_json(conflict)).ok);
    }

    SECTION("Finding 1: unresolved explicit plane_specs fail stage and surface diagnostics") {
        RoutingPlan plan = make_power_plane_autoroute_plan({"GND:MissingLayer", "NoSuchNet:In1.Cu"}, 0.0, {}, true);
        plan.stages[0].rollback_on_regression = false;
        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board4, plan);
        CHECK_FALSE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        CHECK_FALSE(rep.stages[0].ok);
        CHECK_THAT(rep.stages[0].error, ContainsSubstring("MissingLayer"));
        CHECK_THAT(rep.stages[0].error, ContainsSubstring("NoSuchNet"));
        CHECK_THAT(rep.stages[0].note, ContainsSubstring("diagnostics"));
    }

    SECTION("Findings 2 & 8: unsupported built-in stages and options rejected unless disabled or handled") {
        // Every unsupported stage/option fails pre-execution capability validation with exact path.
        RoutingPlan unsupported;
        unsupported.stages = {
            {"ap", PlanStageKind::AutoPlanes, true, true, false, AutoPlanesStageParams{{}, 0.0, {}, false, true}},
            {"esc", PlanStageKind::Escape, true, true, false, EscapeStageParams{true, true, {"U1"}, {"BGA"}}},
            {"dp", PlanStageKind::DiffPairs, true, true, false, DiffPairsStageParams{}},
            {"lm", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}},
            {"cl", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{true, true, true, false}},
            {"vf", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, true}},
        };
        const PlanExecutionReport bad = RoutingPlanRunner(opt).run(board4, unsupported);
        CHECK_FALSE(bad.ok);
        CHECK(bad.stages_executed == 0);
        CHECK_FALSE(has_error_at(bad.validation_errors, "stages[0].params.allow_split_planes"));
        CHECK(has_error_at(bad.validation_errors, "stages[1].params.escape_lanes"));
        CHECK(has_error_at(bad.validation_errors, "stages[1].params.target_refs"));
        CHECK(has_error_at(bad.validation_errors, "stages[1].params.target_classes"));
        CHECK(has_error_at(bad.validation_errors, "stages[2]"));
        CHECK(has_error_at(bad.validation_errors, "stages[3]"));
        CHECK(has_error_at(bad.validation_errors, "stages[4].params.teardrops"));
        CHECK(has_error_at(bad.validation_errors, "stages[4].params.via_reduce"));
        CHECK(has_error_at(bad.validation_errors, "stages[5].params.refill_zones"));

        // Registering handlers for those stages allows execution cleanly.
        RoutingPlanRunner handled(opt);
        for (PlanStageKind k : {PlanStageKind::AutoPlanes, PlanStageKind::Escape, PlanStageKind::DiffPairs,
                                PlanStageKind::LengthMatch, PlanStageKind::CleanupHygiene, PlanStageKind::Verify}) {
            handled.set_stage_handler(k, [](const PlanStage&, PlanStageContext&) { return PlanStageOutcome{}; });
        }
        const PlanExecutionReport ok_rep = handled.run(board4, unsupported);
        CHECK(ok_rep.validation_errors.empty());
        CHECK(ok_rep.stages_executed == 6);
    }

    SECTION("Finding 9: final verdict rejects non-Verify failure without rollback and rolled-back Verify failure") {
        // (a) Failed non-Verify stage with rollback_on_regression = false -> Incomplete (not complete-clean).
        {
            RoutingPlan plan = make_default_autoroute_plan();
            plan.stages[1].rollback_on_regression = false;
            RoutingPlanRunner runner(opt);
            runner.set_stage_id_handler("cleanup_hygiene", [](const PlanStage&, PlanStageContext&) {
                PlanStageOutcome out;
                out.ok = false;
                out.error = "hygiene error without rollback";
                return out;
            });
            const PlanExecutionReport rep = runner.run(board2, plan);
            CHECK_FALSE(rep.ok);
            CHECK(rep.verdict == PlanVerdict::Incomplete);
            CHECK_FALSE(rep.stages[1].rolled_back);
        }

        // (b) Failed Verify stage with rollback_on_regression = true -> Incomplete (not complete-escalated).
        {
            RoutingPlan plan = make_default_autoroute_plan();
            plan.stages[2].rollback_on_regression = true;
            RoutingPlanRunner runner(opt);
            runner.set_stage_id_handler("verify", [](const PlanStage&, PlanStageContext&) {
                PlanStageOutcome out;
                out.ok = false;
                out.error = "external signoff check failed";
                return out;
            });
            const PlanExecutionReport rep = runner.run(board2, plan);
            CHECK_FALSE(rep.ok);
            CHECK(rep.verdict == PlanVerdict::Incomplete);
            CHECK(rep.stages[2].rolled_back);
        }
    }
}

TEST_CASE("routing_plan: review regressions for protect_nets, sequential routes, cleanup, DRC, and connectivity",
          "[routing_plan]") {
    RoutingPlanRunnerOptions opt;
    opt.threads_override = 1;

    SECTION("Finding 3: protect_nets prevents dangling pruning, rerouting, and plane fan-out") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "P1", 5000, 12000},
            {"SMD1", "P2", 19000, 12000},
            {"SMD1", "S1", 5000, 5000},
            {"SMD1", "S2", 19000, 5000},
        };
        s.nets = {
            {"PROTECTED", {"P1-1", "P2-1"}},
            {"SIG_A", {"S1-1", "S2-1"}},
        };
        // Pre-existing copper on PROTECTED: connecting track plus a dangling stub, plus a B.Cu pour.
        s.extra_structure =
            "    (plane PROTECTED (polygon B.Cu 0  2000 10000  22000 10000  22000 14000  2000 14000))\n";
        s.wiring =
            "    (wire (path F.Cu 250  5000 12000  19000 12000) (net PROTECTED) (type protect))\n"
            "    (wire (path F.Cu 250  12000 12000  12000 14000) (net PROTECTED) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        RoutingPlan plan = make_default_autoroute_plan();
        auto& rp = std::get<RouteStageParams>(plan.stages[0].params);
        rp.protect_nets = {"PROTECTED"};
        auto& cp = std::get<CleanupHygieneStageParams>(plan.stages[1].params);
        cp.drop_dangling = true;

        RoutingPlanRunnerOptions ropt = opt;
        ropt.base_options.drop_dangling = true;
        ropt.base_options.reroute_nets = {"PROTECTED"};
        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(board, plan);

        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        const int prot_idx = board.net_index("PROTECTED");
        const int sig_idx = board.net_index("SIG_A");
        REQUIRE(prot_idx >= 0);
        REQUIRE(sig_idx >= 0);
        // PROTECTED existing copper must be 100% untouched: no removals, no added wires or vias!
        CHECK(rep.result.fixed_wire_removed.empty());
        CHECK(rep.result.removed_copper.empty());
        CHECK(rep.result.nets[static_cast<std::size_t>(prot_idx)].wires.empty());
        CHECK(rep.result.nets[static_cast<std::size_t>(prot_idx)].vias.empty());
        CHECK(copper_connected(board, rep.result, prot_idx, /*existing=*/true));
        CHECK(copper_connected(board, rep.result, sig_idx, /*existing=*/true));

        // Protecting all nets hits empty-selection guard cleanly without invoking full-board route.
        RoutingPlan all_prot;
        RouteStageParams ap;
        ap.protect_nets = {"*"};
        all_prot.stages = {{"route", PlanStageKind::Route, true, true, false, ap}};
        const PlanExecutionReport ap_rep = RoutingPlanRunner(opt).run(board, all_prot);
        CHECK_THAT(ap_rep.stages[0].note, ContainsSubstring("0 nets selected"));
        CHECK(ap_rep.result.nets[static_cast<std::size_t>(sig_idx)].wires.empty());
    }

    SECTION("Finding 4: sequential route stages accumulate copper across stages") {
        const Board board = make_simple_2layer_board();
        RoutingPlan plan;
        plan.name = "two-phase-route";

        RouteStageParams r1;
        r1.net_patterns = {"SIG_A", "SIG_B"};
        RouteStageParams r2;
        r2.net_patterns = {"SIG_C", "SIG_D"};
        plan.stages = {
            {"route_ab", PlanStageKind::Route, true, true, false, r1},
            {"route_cd", PlanStageKind::Route, true, true, false, r2},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };

        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK(rep.stages[0].kept.connections == 4);
        CHECK(rep.stages[0].kept.connections_routed == 2);
        CHECK(rep.stages[1].kept.connections_routed == 4);
        CHECK(rep.final_metrics.drc_violations == 0);
        CHECK(rep.final_metrics.unrouted_connections == 0);
        CHECK(verify_routes(board, rep.result, opt.base_options).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
            CHECK(copper_connected(board, rep.result, ni));
        }

        // Also verify a filtered single-stage route cannot hide unselected nets (Finding 7).
        RoutingPlan partial;
        partial.stages = {
            {"route_a", PlanStageKind::Route, true, true, false, RouteStageParams{false, false, false, 1, 0, 40, {"SIG_A"}, {}, IncrementalMode::Auto}},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };
        const PlanExecutionReport prep = RoutingPlanRunner(opt).run(board, partial);
        CHECK_FALSE(prep.ok);
        CHECK(prep.verdict == PlanVerdict::Incomplete);
        CHECK(prep.final_metrics.connections == 4);
        CHECK(prep.final_metrics.connections_routed == 1);
        CHECK(prep.final_metrics.unrouted_connections == 3);
    }

    SECTION("Finding 5: cleanup_hygiene cleans current accepted copper without discarding intervening stage edits") {
        const Board board = make_simple_2layer_board();
        RoutingPlan plan;
        plan.stages = {
            {"route", PlanStageKind::Route, true, true, false, RouteStageParams{}},
            {"custom_tweak", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}},
            {"cleanup_hygiene", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{true, false, false, false}},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };

        RoutingPlanRunnerOptions ropt = opt;
        ropt.base_options.cleanup = false;
        RoutingPlanRunner runner(ropt);
        // Intervening stage adds a legal, disconnected-from-other-nets copper marker stub on net 0
        // (well clear of all other nets/edges) so we can verify cleanup_hygiene does NOT re-route
        // the original board and wipe it out.
        runner.set_stage_id_handler("custom_tweak", [](const PlanStage&, PlanStageContext& ctx) {
            RoutedWire legal_marker;
            legal_marker.layer = 1;
            legal_marker.width = 250.0;
            legal_marker.pts = {{2000.0, 2000.0}, {3500.0, 2000.0}};
            ctx.result.nets[0].wires.push_back(legal_marker);
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        // Cleanup did not re-run A* (0 expansions) and preserved the marker wire from custom_tweak!
        CHECK(rep.stages[2].expansions == 0);
        bool marker_present = false;
        for (const RoutedWire& w : rep.result.nets[0].wires) {
            if (w.layer == 1 && w.pts.size() == 2 && std::abs(w.pts[0].x - 2000.0) < 1.0 &&
                std::abs(w.pts[1].x - 3500.0) < 1.0) {
                marker_present = true;
            }
        }
        CHECK(marker_present);
    }

    SECTION("Finding 6: retained existing-copper shorts prevent complete-clean and yield drc-failed") {
        BoardSpec s;
        s.w = 24000;
        s.h = 12000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "A1", 5000, 6000},
            {"SMD1", "A2", 19000, 6000},
            {"SMD1", "B1", 12000, 6000},
            {"SMD1", "B2", 12000, 9000},
        };
        s.nets = {
            {"NET_A", {"A1-1", "A2-1"}},
            {"NET_B", {"B1-1", "B2-1"}},
        };
        // Pre-existing wire on NET_A directly shorts across NET_B's pad B1 at (12000, 6000)!
        s.wiring = "    (wire (path F.Cu 250  5000 6000  19000 6000) (net NET_A) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, make_default_autoroute_plan());
        CHECK_FALSE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::DrcFailed);
        CHECK(rep.stages[0].before.drc_violations > 0);
        CHECK(rep.final_metrics.drc_violations > 0);
        CHECK_FALSE(rep.violations.empty());
        CHECK_FALSE(rep.stages.back().ok);
    }

    SECTION("Finding 7b: handler deleting a wire without updating cached counters still triggers rollback") {
        const Board board = make_simple_2layer_board();
        RoutingPlan plan = make_default_autoroute_plan();
        PlanStage silent_break{"silent_break", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}};
        plan.stages.insert(plan.stages.begin() + 2, silent_break);

        RoutingPlanRunner runner(opt);
        runner.set_stage_id_handler("silent_break", [](const PlanStage&, PlanStageContext& ctx) {
            // Deliberately delete net 0's wires WITHOUT decrementing ctx.result.connections_routed!
            ctx.result.nets[0].wires.clear();
            ctx.result.nets[0].vias.clear();
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteEscalated);
        REQUIRE(rep.stages[2].rolled_back);
        CHECK(rep.stages[2].after.unrouted_connections == 1);
        CHECK(rep.stages[2].kept.unrouted_connections == 0);
        CHECK_THAT(rep.stages[2].rollback_reason, ContainsSubstring("unrouted connections increased"));
        CHECK(copper_connected(board, rep.result, 0));
    }

    SECTION("Finding 12: cleanup_hygiene executes drop_dangling even when prior route already had cleanup=true") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "S1", 5000, 6000},
            {"SMD1", "S2", 19000, 6000},
        };
        s.nets = {{"SIG_A", {"S1-1", "S2-1"}}};
        // Connecting existing track plus a dangling stub hanging off the middle (12000, 6000 -> 12000, 12000).
        s.wiring =
            "    (wire (path F.Cu 250  5000 6000  19000 6000) (net SIG_A) (type protect))\n"
            "    (wire (path F.Cu 250  12000 6000  12000 12000) (net SIG_A) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        RoutingPlan plan = make_default_autoroute_plan();
        auto& cp = std::get<CleanupHygieneStageParams>(plan.stages[1].params);
        cp.cleanup = true;
        cp.via_reduce = false;
        cp.drop_dangling = true;

        // Default base_options has cleanup = true, drop_dangling = false.
        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK_FALSE(rep.result.fixed_wire_removed.empty());
        CHECK(rep.result.fixed_wire_removed[1] == 1);
        CHECK_FALSE(rep.result.removed_copper.empty());
        CHECK_THAT(rep.stages[1].note, ContainsSubstring("removed=1"));
        CHECK(copper_connected(board, rep.result, 0, /*existing=*/true));
    }

    SECTION("existing vias, partly-removed wires across stages, plane windows, and string escapes") {
        // String escapes: 3-byte \u2603, \/, truncated UTF-8 at EOF, unterminated \ at EOF.
        const PlanParseResult esc_ok = parse_routing_plan_json(
            R"({"schema_version": 1, "name": "a\/b \u2603", "stages": [{"stage": "route"}]})");
        REQUIRE(esc_ok.ok);
        CHECK(esc_ok.plan.name == "a/b \xE2\x98\x83");
        CHECK_FALSE(parse_routing_plan_json("{\"a\": \"\xC3").ok);
        CHECK_FALSE(parse_routing_plan_json("{\"a\": \"\\").ok);
        CHECK_FALSE(parse_routing_plan_json("{\"a\": \"\\u12").ok);

        // Board with existing via, multi-segment existing wire with dangling tail (produces
        // fixed_wire_kept_parts!), dangling existing via, and a DSN plane with a window cutout.
        BoardSpec s;
        s.w = 28000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "S1", 5000, 6000},
            {"SMD1", "S2", 19000, 6000},
            {"SMD1", "T1", 5000, 12000},
            {"SMD1", "T2", 19000, 12000},
        };
        s.nets = {
            {"SIG_A", {"S1-1", "S2-1"}},
            {"SIG_B", {"T1-1", "T2-1"}},
        };
        s.extra_structure =
            "    (plane SIG_B (polygon B.Cu 0  3000 10000  25000 10000  25000 16000  3000 16000)\n"
            "      (window (polygon B.Cu 0  10000 11000  14000 11000  14000 15000  10000 15000)))\n";
        // Multi-segment wire on SIG_A: connects S1 to S2, then continues as a dangling tail to (24000, 6000),
        // plus an isolated dangling via at (25000, 3000), plus a legal via on SIG_B at (5000, 12000).
        s.wiring =
            "    (wire (path F.Cu 250  5000 6000  19000 6000  24000 6000) (net SIG_A) (type protect))\n"
            "    (via \"Via[0-1]_600:300_um\" 25000 3000 (net SIG_A) (type protect))\n"
            "    (via \"Via[0-1]_600:300_um\" 19000 12000 (net SIG_B) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        // Stage 0 routes SIG_B (incremental on); Stage 1 prunes dangling (splits SIG_A wire into kept part + removes dangling via);
        // Stage 2 runs a sequential route on SIG_B with incremental=off (exercises working board kept_parts + fixed_vias + fresh route),
        // Stage 3 runs cleanup_hygiene with drop_dangling=true again (exercises kept_parts preservation & merged removal tally).
        RoutingPlan plan;
        RouteStageParams r0;
        r0.net_patterns = {"SIG_B"};
        RouteStageParams r2;
        r2.net_patterns = {"SIG_B"};
        r2.incremental = IncrementalMode::Off;
        plan.stages = {
            {"route_b1", PlanStageKind::Route, true, true, false, r0},
            {"prune_1", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{true, false, false, true}},
            {"route_b2", PlanStageKind::Route, true, true, false, r2},
            {"prune_2", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{true, false, false, true}},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };
        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK_FALSE(rep.result.fixed_wire_removed.empty());
        CHECK(rep.result.fixed_wire_removed[0] == 1);
        CHECK_FALSE(rep.result.fixed_wire_kept_parts.empty());
        CHECK_FALSE(rep.result.fixed_via_removed.empty());
        CHECK(rep.result.fixed_via_removed[0] == 1);
        CHECK(rep.result.fixed_via_removed[1] == 0);
        CHECK(copper_connected(board, rep.result, 0, /*existing=*/true));

        // Existing via shorting a foreign pad is detected by check_retained_existing_violations.
        BoardSpec sv;
        sv.w = 20000;
        sv.h = 12000;
        sv.layers = 2;
        sv.comps = {{"SMD1", "A1", 5000, 6000}, {"SMD1", "A2", 15000, 6000}, {"SMD1", "B1", 10000, 6000}};
        sv.nets = {{"NA", {"A1-1", "A2-1"}}, {"NB", {"B1-1"}}};
        sv.wiring = "    (via \"Via[0-1]_600:300_um\" 10000 6000 (net NA) (type protect))\n";
        const Board bv = read_dsn(make_dsn(sv));
        const PlanExecutionReport vrep = RoutingPlanRunner(opt).run(bv, make_default_autoroute_plan());
        CHECK(vrep.verdict == PlanVerdict::DrcFailed);
        CHECK(vrep.final_metrics.drc_violations > 0);
    }
}

// ---------------------------------------------------------------------------
// Regression tests for PR #220 follow-up review threads (8 threads)
// ---------------------------------------------------------------------------

TEST_CASE("routing_plan: follow-up regressions for via spans, split planned zones, protection, and cost metrics",
          "[routing_plan]") {
    RoutingPlanRunnerOptions opt;
    opt.threads_override = 1;

    SECTION("Threads 1 & 2: routed via effective_via_span (backdrill) and fixed via span overrides") {
        // 4-layer board: F.Cu (0), In1.Cu (1), In2.Cu (2), B.Cu (3).
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "P_TOP", 6000, 8000, "front", 0},
            {"SMD1", "P_BOT", 14000, 8000, "back", 0},
        };
        s.nets = {{"SIG", {"P_TOP-1", "P_BOT-1"}}};
        Board b = read_dsn(make_dsn(s));

        // Add a backdrilled through-via padstack whose raw span is 0..3 but backdrilled from 3..2,
        // leaving effective_via_span = {0, 1} (does NOT reach B.Cu layer 3!).
        ViaPadstack bd = b.vias[0];
        bd.name = "Via[0-3]_backdrill";
        bd.layer_from = 0;
        bd.layer_to = 3;
        bd.top = 0;
        bd.bot = 3;
        bd.backdrill_from = 3;
        bd.backdrill_to = 2;
        const int bd_idx = static_cast<int>(b.vias.size());
        b.vias.push_back(bd);

        // Thread 1: Routed via using backdrilled padstack + F.Cu and B.Cu tracks must NOT join F.Cu to B.Cu.
        {
            RouteResult r;
            r.nets.resize(b.nets.size());
            r.nets[0].wires.push_back({0, 250.0, {{6000.0, 8000.0}, {10000.0, 8000.0}}});
            r.nets[0].wires.push_back({3, 250.0, {{10000.0, 8000.0}, {14000.0, 8000.0}}});
            r.nets[0].vias.push_back({bd_idx, {10000.0, 8000.0}});
            const StageMetrics m = compute_stage_metrics(b, r, opt.base_options);
            CHECK(m.connections == 1);
            CHECK(m.connections_routed == 0);
            CHECK(m.unrouted_connections == 1);

            // Moving the second wire to In1.Cu (layer 1) plus a through via at P_BOT connects cleanly.
            r.nets[0].wires[1].layer = 1;
            r.nets[0].vias.push_back({0, {14000.0, 8000.0}});
            const StageMetrics m_ok = compute_stage_metrics(b, r, opt.base_options);
            CHECK(m_ok.connections_routed == 1);
            CHECK(m_ok.unrouted_connections == 0);
        }

        // Thread 2: FixedVia referencing through padstack 0..3 but overriding layer_from=0, layer_to=1 (Blind)
        // must NOT falsely join F.Cu to B.Cu!
        {
            Board bf = b;
            bf.fixed_wires.push_back({0, 0, 250.0, {{6000.0, 8000.0}, {10000.0, 8000.0}}});
            bf.fixed_wires.push_back({0, 3, 250.0, {{10000.0, 8000.0}, {14000.0, 8000.0}}});
            FixedVia fv;
            fv.net = 0;
            fv.padstack = 0;  // through padstack 0..3
            fv.pos = {10000.0, 8000.0};
            fv.kind = ViaKind::Blind;
            fv.layer_from = 0;
            fv.layer_to = 1;
            bf.fixed_vias.push_back(fv);

            RouteResult empty_res;
            const StageMetrics m = compute_stage_metrics(bf, empty_res, opt.base_options);
            CHECK(m.connections == 1);
            CHECK(m.connections_routed == 0);
            CHECK(m.unrouted_connections == 1);
        }
    }

    SECTION("Thread 3: planned unrefilled zone split by full-height copper keepout does not report complete-clean") {
        BoardSpec s;
        s.w = 36000;
        s.h = 20000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 6000, 10000},
            {"TP1", "G2", 30000, 10000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        // Full-height copper keepout across ALL 4 copper layers splitting the planned GND plane
        // into unstitchable left & right islands.
        s.extra_structure =
            "    (keepout \"plane_split_f\" (polygon F.Cu 0  17500 -100  18500 -100  18500 20100  17500 20100))\n"
            "    (keepout \"plane_split_i1\" (polygon In1.Cu 0  17500 -100  18500 -100  18500 20100  17500 20100))\n"
            "    (keepout \"plane_split_i2\" (polygon In2.Cu 0  17500 -100  18500 -100  18500 20100  17500 20100))\n"
            "    (keepout \"plane_split_b\" (polygon B.Cu 0  17500 -100  18500 -100  18500 20100  17500 20100))\n";
        const Board board = read_dsn(make_dsn(s));

        const RoutingPlan plan = make_power_plane_autoroute_plan({"GND:In1.Cu"}, 0.0, {}, true);
        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, plan);
        CHECK_FALSE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        CHECK(rep.final_metrics.unrouted_connections == 1);

        // The bridge on F.Cu joins the two islands. It cannot prove thermal contact at the pads.
        BoardSpec s_bridge = s;
        s_bridge.extra_structure =
            "    (keepout \"plane_split\" (polygon In1.Cu 0  17500 -100  18500 -100  18500 20100  17500 20100))\n";
        const Board board_bridge = read_dsn(make_dsn(s_bridge));
        const auto thermal = RoutingPlanRunner(opt).run(board_bridge, plan);
        CHECK(thermal.verdict == PlanVerdict::Incomplete);
        CHECK(thermal.final_metrics.unrouted_connections == 1);
        const auto solid = make_power_plane_autoroute_plan({"GND:In1.Cu"}, 0.0, {"GND"}, true);
        const PlanExecutionReport rep_bridge = RoutingPlanRunner(opt).run(board_bridge, solid);
        CHECK(rep_bridge.ok);
        CHECK(rep_bridge.verdict == PlanVerdict::CompleteClean);
        CHECK(rep_bridge.final_metrics.unrouted_connections == 0);
    }

    SECTION("Thread 4: span-aware verification allows legal blind fixed via above foreign B.Cu pad") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "A1", 6000, 8000, "front", 0},
            {"SMD1", "A2", 14000, 8000, "front", 0},
            {"SMD1", "B1", 10000, 8000, "back", 0},
            {"SMD1", "B2", 18000, 8000, "back", 0},
        };
        s.nets = {
            {"NET_A", {"A1-1", "A2-1"}},
            {"NET_B", {"B1-1", "B2-1"}},
        };
        Board b = read_dsn(make_dsn(s));

        // Legal F.Cu..In1.Cu blind FixedVia on NET_A directly over NET_B's B.Cu pad at (10000, 8000).
        FixedVia blind_ok;
        blind_ok.net = 0;
        blind_ok.padstack = 0;
        blind_ok.pos = {10000.0, 8000.0};
        blind_ok.kind = ViaKind::Blind;
        blind_ok.layer_from = 0;
        blind_ok.layer_to = 1;
        b.fixed_vias.push_back(blind_ok);

        RouteResult empty_res;
        const StageMetrics m_ok = compute_stage_metrics(b, empty_res, opt.base_options);
        CHECK(m_ok.drc_violations == 0);

        // Moving that blind via over a foreign F.Cu pad on NET_B MUST report a DRC violation!
        Board b_bad = b;
        b_bad.pads[2].copper[0].layer = 0;  // move B1 pad onto F.Cu (layer 0)
        const StageMetrics m_bad = compute_stage_metrics(b_bad, empty_res, opt.base_options);
        CHECK(m_bad.drc_violations > 0);
    }

    SECTION("Thread 5: base_options.only_parts does not pull protected net back into routing or pruning") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"SMD2", "U1", 6000, 8000},
            {"SMD2", "U2", 18000, 8000},
        };
        // U1 has pin 1 on PROTECTED and pin 2 on SIG_A.
        s.nets = {
            {"PROTECTED", {"U1-1", "U2-1"}},
            {"SIG_A", {"U1-2", "U2-2"}},
        };
        // Existing wire + dangling stub on PROTECTED.
        s.wiring =
            "    (wire (path F.Cu 250  5000 8000  5000 12000  17000 12000  17000 8000) (net PROTECTED) (type protect))\n"
            "    (wire (path F.Cu 250  11000 12000  11000 14000) (net PROTECTED) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        RoutingPlan plan = make_default_autoroute_plan();
        std::get<RouteStageParams>(plan.stages[0].params).protect_nets = {"PROTECTED"};

        RoutingPlanRunnerOptions ropt = opt;
        ropt.base_options.only_parts = {"U1"};
        ropt.base_options.drop_dangling = true;
        ropt.base_options.reroute_nets = {"PROTECTED"};

        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        const int prot_idx = board.net_index("PROTECTED");
        const int sig_idx = board.net_index("SIG_A");
        REQUIRE(prot_idx >= 0);
        REQUIRE(sig_idx >= 0);
        // PROTECTED must stay completely untouched despite U1 being in base_options.only_parts!
        CHECK(rep.result.fixed_wire_removed.empty());
        CHECK(rep.result.removed_copper.empty());
        CHECK(rep.result.nets[static_cast<std::size_t>(prot_idx)].wires.empty());
        CHECK(copper_connected(board, rep.result, prot_idx, /*existing=*/true));
        CHECK(copper_connected(board, rep.result, sig_idx, /*existing=*/true));
    }

    SECTION("Thread 6: pull_tight during cleanup_hygiene does not reshape protected nets") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "A1", 5000, 11000},
            {"SMD1", "A2", 19000, 11000},
            {"SMD1", "B1", 5000, 5000},
            {"SMD1", "B2", 19000, 5000},
        };
        s.nets = {
            {"SIG_A", {"A1-1", "A2-1"}},
            {"SIG_B", {"B1-1", "B2-1"}},
        };
        const Board board = read_dsn(make_dsn(s));

        // Stage 0 (custom) places a legal dogleg wire on SIG_A that pull_tight would normally straighten;
        // Stage 1 routes SIG_B while protecting SIG_A;
        // Stage 2 runs built-in cleanup_hygiene (pull_tight) -> SIG_A's dogleg must remain untouched!
        const std::vector<Vec2> dogleg = {{5000.0, 11000.0}, {12000.0, 13000.0}, {19000.0, 11000.0}};
        RoutingPlan plan;
        RouteStageParams r_b;
        r_b.net_patterns = {"SIG_B"};
        r_b.protect_nets = {"SIG_A"};
        plan.stages = {
            {"seed_a", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}},
            {"route_b", PlanStageKind::Route, true, true, false, r_b},
            {"cleanup_hygiene", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{true, false, false, false}},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };

        RoutingPlanRunner runner(opt);
        runner.set_stage_id_handler("seed_a", [&](const PlanStage&, PlanStageContext& ctx) {
            ctx.result.nets.resize(ctx.board.nets.size());
            ctx.result.nets[0].wires.push_back({0, 250.0, dogleg});
            ctx.has_routed = true;
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        REQUIRE(rep.result.nets[0].wires.size() == 1);
        REQUIRE(rep.result.nets[0].wires[0].pts.size() == dogleg.size());
        for (std::size_t k = 0; k < dogleg.size(); ++k) {
            CHECK(rep.result.nets[0].wires[0].pts[k].x == dogleg[k].x);
            CHECK(rep.result.nets[0].wires[0].pts[k].y == dogleg[k].y);
        }
    }

    SECTION("Thread 7: cost metrics include retained existing copper so shorter replacement passes strict gate") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "S1", 6000, 6000},
            {"SMD1", "S2", 16000, 6000},
        };
        s.nets = {{"SIG_A", {"S1-1", "S2-1"}}};
        // Long 26 mm existing detour (10 mm straight pads, detours up to y=14000: 8 + 10 + 8 = 26 mm).
        s.wiring = "    (wire (path F.Cu 250  6000 6000  6000 14000  16000 14000  16000 6000) (net SIG_A) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        RoutingPlan plan = make_default_autoroute_plan();
        plan.stages[0].strict_objective = true;

        RoutingPlanRunnerOptions ropt = opt;
        ropt.base_options.reroute_nets = {"SIG_A"};
        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK_FALSE(rep.stages[0].rolled_back);
        CHECK(rep.stages[0].before.track_um_quantized == 26000);
        CHECK(rep.stages[0].kept.track_um_quantized < 15000);
        CHECK(rep.stages[0].delta_track_um < 0);
    }

    SECTION("Thread 8: cleanup_hygiene via_reduce=true rejected without handler and default preset uses via_reduce=false") {
        const Board board = make_simple_2layer_board();
        const RoutingPlan preset = make_default_autoroute_plan();
        CHECK_FALSE(std::get<CleanupHygieneStageParams>(preset.stages[1].params).via_reduce);

        RoutingPlan need_vr = preset;
        std::get<CleanupHygieneStageParams>(need_vr.stages[1].params).via_reduce = true;
        const PlanExecutionReport rej = RoutingPlanRunner(opt).run(board, need_vr);
        CHECK_FALSE(rej.ok);
        CHECK(has_error_at(rej.validation_errors, "stages[1].params.via_reduce", "via_reduce=true"));

        RoutingPlanRunner custom(opt);
        custom.set_stage_handler(PlanStageKind::CleanupHygiene, [](const PlanStage&, PlanStageContext&) {
            return PlanStageOutcome{};
        });
        const PlanExecutionReport ok_rep = custom.run(board, need_vr);
        CHECK(ok_rep.ok);
        CHECK(ok_rep.verdict == PlanVerdict::CompleteClean);
    }
}

TEST_CASE("routing_plan: Round-3 review regressions (all 18 threads)", "[routing_plan]") {
    RoutingPlanRunnerOptions opt;
    opt.base_options.max_iterations = 20;
    opt.base_options.threads = 1;

    SECTION("Thread 1: KiCad IPC plugin schema_version=1 interop and strict validation") {
        // Exact JSON structure emitted by kicad_plugin/hyperroute_ipc/plugin_tabs.py.
        const std::string plugin_json = R"({
  "schema_version": 1,
  "kind": "hyperroute_routing_plan",
  "preset": "power_plane",
  "gates": {
    "single_verdict": true,
    "improvement_gate": true,
    "rollback_on_regression": true,
    "zero_new_drc": true
  },
  "stages": [
    {
      "id": "rules",
      "enabled": true,
      "options": {
        "strict_sizes": false,
        "no_neckdown_classes": ["Power"],
        "keep_away": [],
        "layer_cost_multipliers": {},
        "protect_nets": ["GND"],
        "obstacle_zones": [],
        "fab_tier": "standard",
        "fab_escalation": "disclosed_stepdown",
        "neckdown_um": 1000,
        "clearance_margin_um": 10
      }
    },
    {
      "id": "planes",
      "enabled": true,
      "options": {
        "auto_planes": false,
        "planes": ["GND:In1.Cu"],
        "plane_share_um": 1500,
        "plane_solid_nets": ["GND"],
        "net_currents": [],
        "temp_rise_c": 10,
        "stitch_spacing_mm": 0,
        "verify_refill": true,
        "starved_thermal_recovery": false
      }
    },
    {
      "id": "fanout",
      "enabled": true,
      "options": {
        "escape_planner": true,
        "escape_lanes": false,
        "bga_escape_mode": "auto",
        "qfn_escape_mode": "auto",
        "bga_refs": [],
        "qfn_refs": [],
        "via_span": "through",
        "via_span_layers": ""
      }
    },
    {
      "id": "differential",
      "enabled": false,
      "options": {
        "enabled": false,
        "routing_mode": "joint",
        "target_impedance_ohm": 90,
        "impedance_tolerance_pct": 10,
        "max_skew_ps": 5,
        "max_skew_mm": 0.5,
        "return_via_check": true,
        "pairs": ["USB_D"]
      }
    },
    {
      "id": "route",
      "enabled": true,
      "options": {
        "wide_batch": false,
        "parallel_astar": false,
        "global_route": false,
        "portfolio": 1,
        "threads": 1,
        "max_iterations": 25,
        "time_limit_s": 0,
        "live": false,
        "live_port": 0,
        "checkpoint": "",
        "watchdog_s": 0,
        "initial_session": "",
        "incremental_scope": "all",
        "incremental": true,
        "drop_dangling": true,
        "only_nets": [],
        "only_parts": [],
        "reroute_nets": [],
        "skip_nets": []
      }
    },
    {
      "id": "matching_audit",
      "enabled": false,
      "options": {
        "match_lengths": false,
        "time_matching": false,
        "length_groups": ["DDR_DQ*"],
        "impedance_audit": false,
        "si_audit": false,
        "hygiene_audit": false,
        "add_teardrops": false,
        "max_drill_mm": 0,
        "html_audit_report": "",
        "html_selective_color": true
      }
    }
  ],
  "execution": {
    "plan_path": "",
    "save_plan_path": "",
    "report_path": "",
    "verbose": false,
    "max_log_lines": 500
  }
})";
        const PlanParseResult parsed = parse_routing_plan_json(plugin_json);
        REQUIRE(parsed.ok);
        CHECK(parsed.plan.name == "power_plane");
        CHECK(parsed.plan.fab_tier == FabTier::Standard);
        CHECK(parsed.plan.no_neckdown_classes == std::vector<std::string>{"Power"});
        for (const auto& saved : {serialize_routing_plan_json(parsed.plan),
                                  serialize_plugin_routing_plan_json(parsed.plan)}) {
            const auto restored = parse_routing_plan_json(saved);
            REQUIRE(restored.ok);
            CHECK(restored.plan.fab_tier == parsed.plan.fab_tier);
            CHECK(restored.plan.no_neckdown_classes == parsed.plan.no_neckdown_classes);
            CHECK(std::get<VerifyStageParams>(restored.plan.stages.back().params).refill_zones);
        }
        bool saw_planes = false;
        bool saw_route = false;
        bool saw_cleanup = false;
        bool saw_verify = false;
        for (const PlanStage& st : parsed.plan.stages) {
            if (st.kind == PlanStageKind::AutoPlanes) {
                saw_planes = true;
                CHECK(st.enabled);
                CHECK(std::get<AutoPlanesStageParams>(st.params).plane_specs == std::vector<std::string>{"GND:In1.Cu"});
            } else if (st.kind == PlanStageKind::Route) {
                saw_route = true;
                CHECK(st.enabled);
                CHECK(std::get<RouteStageParams>(st.params).protect_nets == std::vector<std::string>{"GND"});
                CHECK(std::get<RouteStageParams>(st.params).max_iterations == 25);
            } else if (st.kind == PlanStageKind::CleanupHygiene) {
                saw_cleanup = true;
                CHECK(std::get<CleanupHygieneStageParams>(st.params).drop_dangling);
            } else if (st.kind == PlanStageKind::Verify) {
                saw_verify = true;
                CHECK(std::get<VerifyStageParams>(st.params).require_zero_drc);
            }
        }
        CHECK(saw_planes);
        CHECK(saw_route);
        CHECK(saw_cleanup);
        CHECK(saw_verify);

        // Canonical pipeline serializer emits explicit kind discriminator and round-trips byte-identically.
        const RoutingPlan def = make_default_autoroute_plan();
        const std::string pipe_json = serialize_routing_plan_json(def);
        CHECK_THAT(pipe_json, ContainsSubstring("\"kind\": \"hyperroute_pipeline_plan\""));
        const PlanParseResult pipe_rt = parse_routing_plan_json(pipe_json);
        REQUIRE(pipe_rt.ok);
        CHECK(serialize_routing_plan_json(pipe_rt.plan) == pipe_json);

        // Plugin serializer emits valid hyperroute_routing_plan accepted by parse_routing_plan_json().
        for (const RoutingPlan& p : {make_default_autoroute_plan(),
                                     make_power_plane_autoroute_plan({"GND:In1.Cu"}, 1000.0, {"GND"}, true)}) {
            const std::string pjson = serialize_plugin_routing_plan_json(p);
            CHECK_THAT(pjson, ContainsSubstring("\"kind\": \"hyperroute_routing_plan\""));
            const PlanParseResult prt = parse_routing_plan_json(pjson);
            REQUIRE(prt.ok);
        }

        // Strict unknown-key, invalid kind, and invariant rejections on plugin schema.
        {
            const PlanParseResult bad_kind = parse_routing_plan_json(R"({"schema_version":1,"kind":"bogus","stages":[]})");
            CHECK_FALSE(bad_kind.ok);
            CHECK(has_error_at(bad_kind.errors, "kind", "unknown routing plan kind"));

            const PlanParseResult bad_kind_type = parse_routing_plan_json(R"({"schema_version":1,"kind":123,"stages":[]})");
            CHECK_FALSE(bad_kind_type.ok);
            CHECK(has_error_at(bad_kind_type.errors, "kind", "expected string"));

            const std::string bad_plugin = R"({
                "schema_version": 1,
                "kind": "hyperroute_routing_plan",
                "preset": "bogus_preset",
                "extra_top": 1,
                "gates": {"zero_new_drc": false, "bad_gate": true},
                "execution": {"max_log_lines": 5, "bad_exec": 1},
                "stages": [
                    {"id": "rules", "enabled": true, "bad_stage_key": 1,
                     "options": {"strict_sizes": true, "fab_escalation": "disclosed_stepdown",
                                 "keep_away": ["NO_COLON"], "layer_cost_multipliers": {"F.Cu": -1.0},
                                 "neckdown_um": -5.0, "unknown_rule": true}},
                    {"id": "rules", "enabled": false, "options": {}},
                    {"id": "planes", "enabled": true, "options": {"temp_rise_c": 0, "stitch_spacing_mm": -1, "bad_p": 1}},
                    {"id": "fanout", "enabled": true, "options": {"via_span": "custom", "via_span_layers": "", "bad_f": 1}},
                    {"id": "differential", "enabled": true, "options": {"target_impedance_ohm": 0, "impedance_tolerance_pct": 99, "bad_d": 1}},
                    {"id": "route", "enabled": true, "options": {"time_limit_s": -1, "live_port": 70000, "bad_r": 1}},
                    {"id": "matching_audit", "enabled": true, "options": {"max_drill_mm": -1, "bad_m": 1}}
                ]
            })";
            const PlanParseResult bp = parse_routing_plan_json(bad_plugin);
            CHECK_FALSE(bp.ok);
            CHECK(has_error_at(bp.errors, "preset", "invalid value"));
            CHECK(has_error_at(bp.errors, "extra_top", "unknown top-level key"));
            CHECK(has_error_at(bp.errors, "gates.zero_new_drc", "must be true"));
            CHECK(has_error_at(bp.errors, "gates.bad_gate", "unknown gates key"));
            CHECK(has_error_at(bp.errors, "execution.max_log_lines", "[10, 50000]"));
            CHECK(has_error_at(bp.errors, "execution.bad_exec", "unknown execution key"));
            CHECK(has_error_at(bp.errors, "stages[0].bad_stage_key", "unknown plugin stage key"));
            CHECK(has_error_at(bp.errors, "stages[0].options.unknown_rule", "unknown rules option"));
            CHECK(has_error_at(bp.errors, "stages[0].options.fab_escalation", "strict_sizes=false"));
            CHECK(has_error_at(bp.errors, "stages[1].id", "duplicate stage id"));
            CHECK(has_error_at(bp.errors, "stages[2].options.bad_p", "unknown planes option"));
            CHECK(has_error_at(bp.errors, "stages[3].options.via_span_layers", "required"));
            CHECK(has_error_at(bp.errors, "stages[4].options.bad_d", "unknown differential option"));
            CHECK(has_error_at(bp.errors, "stages[5].options.bad_r", "unknown route option"));
            CHECK(has_error_at(bp.errors, "stages[6].options.bad_m", "unknown matching_audit option"));
        }
    }

    SECTION("Thread 2: thin off-grid keepout inside a coarse zone cell does not bridge pads") {
        // Large 120x120 mm board forces zone grid step = 2000 um; place two GND pads 800 um apart
        // inside one coarse cell with a 100 um thin keepout bar strictly between them!
        BoardSpec s;
        s.w = 120000;
        s.h = 120000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "G1", 20400, 60000},
            {"SMD1", "G2", 21400, 60000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Put both pads on In1.Cu (layer 1).
        b.pads[0].copper[0].layer = 1;
        b.pads[1].copper[0].layer = 1;
        // Thin 100 um keepout at x in [20850, 20950] spanning the full board height on In1.Cu.
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = 1;
        ko.shape = Shape::rect(20850.0, 0.0, 20950.0, 120000.0);
        b.keepouts.push_back(ko);

        RouteResult res;
        res.nets.resize(b.nets.size());
        res.power_planes.enabled = true;
        PlannedPlaneZone pz;
        pz.net = 0;
        pz.net_name = "GND";
        pz.layer = 1;
        pz.layer_name = "In1.Cu";
        pz.clearance_um = 150.0;
        pz.connect_pads_mode = "yes";
        pz.outline_dsn = {{1000.0, 1000.0}, {119000.0, 1000.0}, {119000.0, 119000.0}, {1000.0, 119000.0}};
        res.power_planes.zones.push_back(pz);

        const StageMetrics m = compute_stage_metrics(b, res, opt.base_options);
        CHECK(m.connections == 1);
        CHECK(m.connections_routed == 0);
    }

    SECTION("Thread 3: 1-point fixed wire is ignored in DRC, zone obstacles, and connectivity") {
        BoardSpec s;
        s.w = 20000;
        s.h = 14000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "A1", 4000, 7000},
            {"SMD1", "A2", 16000, 7000},
            {"SMD1", "B1", 10000, 7000},
            {"SMD1", "B2", 10000, 11000},
        };
        s.nets = {
            {"NET_A", {"A1-1", "A2-1"}},
            {"NET_B", {"B1-1", "B2-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        // Add a degenerate 1-point fixed wire for NET_A directly on top of B1's pad (would short if not skipped!).
        FixedWire one_pt;
        one_pt.net = 0;
        one_pt.layer = 0;
        one_pt.width = 250.0;
        one_pt.pts = {{10000.0, 7000.0}};
        b.fixed_wires.push_back(one_pt);

        RouteResult empty_res;
        const StageMetrics m = compute_stage_metrics(b, empty_res, opt.base_options);
        CHECK(m.drc_violations == 0);
        CHECK(m.connections_routed == 0);
    }

    SECTION("Thread 4: existing DSN board.planes split by keepout or window does not bridge islands") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "G1", 5000, 8000},
            {"SMD1", "G2", 19000, 8000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.pads[0].copper[0].layer = 1;
        b.pads[1].copper[0].layer = 1;

        Plane pl;
        pl.net = 0;
        pl.layer = 1;
        pl.outline = {{1000.0, 1000.0}, {23000.0, 1000.0}, {23000.0, 15000.0}, {1000.0, 15000.0}};
        b.planes.push_back(pl);

        // Unobstructed DSN plane connects G1 and G2.
        RouteResult empty_res;
        const StageMetrics m_open = compute_stage_metrics(b, empty_res, opt.base_options);
        CHECK(m_open.connections == 1);
        CHECK(m_open.connections_routed == 1);

        // Splitting the DSN plane with a window cutout disconnects G1 and G2!
        Board b_win = b;
        b_win.planes[0].windows.push_back({{11000.0, 0.0}, {13000.0, 0.0}, {13000.0, 16000.0}, {11000.0, 16000.0}});
        const StageMetrics m_win = compute_stage_metrics(b_win, empty_res, opt.base_options);
        CHECK(m_win.connections == 1);
        CHECK(m_win.connections_routed == 0);

        // Splitting the DSN plane with a keepout also disconnects G1 and G2!
        Board b_ko = b;
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = 1;
        ko.shape = Shape::rect(11000.0, 0.0, 13000.0, 16000.0);
        b_ko.keepouts.push_back(ko);
        const StageMetrics m_ko = compute_stage_metrics(b_ko, empty_res, opt.base_options);
        CHECK(m_ko.connections == 1);
        CHECK(m_ko.connections_routed == 0);
    }

    SECTION("Thread 5: sub-micron 0.3 um gap between wires is NOT counted as connected") {
        BoardSpec s;
        s.w = 20000;
        s.h = 14000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "A1", 4000, 7000},
            {"SMD1", "A2", 16000, 7000},
        };
        s.nets = {{"SIG_A", {"A1-1", "A2-1"}}};
        const Board b = read_dsn(make_dsn(s));

        RouteResult res;
        res.nets.resize(1);
        // Two wires of width 250 um (radius 125 um): endpoint centres at x=9874.85 and x=10125.15
        // leave a 0.3 um air gap (250.3 um centre-to-centre > 250.0 um sum of half-widths)!
        res.nets[0].wires.push_back({0, 250.0, {{4000.0, 7000.0}, {9874.85, 7000.0}}});
        res.nets[0].wires.push_back({0, 250.0, {{10125.15, 7000.0}, {16000.0, 7000.0}}});
        const StageMetrics m_gap = compute_stage_metrics(b, res, opt.base_options);
        CHECK(m_gap.connections == 1);
        CHECK(m_gap.connections_routed == 0);

        // Touching exactly (250.0 um centre-to-centre) IS connected.
        res.nets[0].wires[0].pts[1].x = 9875.0;
        res.nets[0].wires[1].pts[0].x = 10125.0;
        const StageMetrics m_touch = compute_stage_metrics(b, res, opt.base_options);
        CHECK(m_touch.connections_routed == 1);
    }

    SECTION("Thread 6: base_options.reroute_nets is preserved in selected_names and merge mask") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "P1", 5000, 12000},
            {"SMD1", "P2", 19000, 12000},
            {"SMD1", "R1", 5000, 5000},
            {"SMD1", "R2", 19000, 5000},
        };
        s.nets = {
            {"PROT", {"P1-1", "P2-1"}},
            {"REROUTE_ME", {"R1-1", "R2-1"}},
        };
        s.wiring = "    (wire (path F.Cu 250  5000 12000  19000 12000) (net PROT) (type protect))\n";
        const Board b = read_dsn(make_dsn(s));

        RoutingPlan plan = make_default_autoroute_plan();
        std::get<RouteStageParams>(plan.stages[0].params).protect_nets = {"PROT"};

        RoutingPlanRunnerOptions ropt = opt;
        // only_nets contains only PROT (which gets filtered out by protect_nets), while
        // reroute_nets names REROUTE_ME — runner must NOT early-exit with 0 nets!
        ropt.base_options.only_nets = {"PROT"};
        ropt.base_options.reroute_nets = {"REROUTE_ME"};

        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(b, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK(copper_connected(b, rep.result, b.net_index("PROT"), /*existing=*/true));
        CHECK(copper_connected(b, rep.result, b.net_index("REROUTE_ME"), /*existing=*/true));
    }

    SECTION("Thread 7: drc_violations_override=0 cannot mask real measured DRC violations") {
        const Board board = make_simple_2layer_board();
        RoutingPlan plan = make_default_autoroute_plan();
        PlanStage bad{"bad_override", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}};
        plan.stages.insert(plan.stages.begin() + 1, bad);

        RoutingPlanRunner runner(opt);
        runner.set_stage_id_handler("bad_override", [](const PlanStage&, PlanStageContext& ctx) {
            // Create a real short on net 0 across net 1's pad at (4000, 4000), while trying to override DRC to 0.
            ctx.result.nets[0].wires.push_back({0, 250.0, {{4000.0, 4000.0}, {16000.0, 4000.0}}});
            PlanStageOutcome out;
            out.drc_violations_override = 0;
            return out;
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteEscalated);
        REQUIRE(rep.stages[1].rolled_back);
        CHECK(rep.stages[1].after.drc_violations > 0);
        CHECK(rep.final_metrics.drc_violations == 0);
    }

    SECTION("Thread 8: violation-identity comparison rolls back when 1 old short is swapped for 1 new short") {
        BoardSpec s;
        s.w = 24000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "A1", 4000, 14000},
            {"SMD1", "A2", 20000, 14000},
            {"SMD1", "B1", 12000, 14000},
            {"SMD1", "B2", 12000, 10000},
            {"SMD1", "C1", 12000, 4000},
            {"SMD1", "C2", 12000, 1500},
        };
        s.nets = {
            {"NET_A", {"A1-1", "A2-1"}},
            {"NET_B", {"B1-1", "B2-1"}},
            {"NET_C", {"C1-1", "C2-1"}},
        };
        const Board board = read_dsn(make_dsn(s));

        // Stage 0 (no rollback) seeds 1 DRC violation (NET_A crossing B1 at (12000, 14000)).
        // Stage 1 (with rollback) removes that violation but creates 1 NEW DRC violation (NET_A crossing C1 at (4000, 4000)).
        // Count stays 1 -> 1, yet rollback gate MUST roll back because a new violation identity was introduced!
        RoutingPlan plan;
        plan.stages = {
            {"seed_v1", PlanStageKind::LengthMatch, true, false, false, LengthMatchStageParams{}},
            {"swap_v2", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}},
        };

        RoutingPlanRunner runner(opt);
        runner.set_stage_id_handler("seed_v1", [](const PlanStage&, PlanStageContext& ctx) {
            ctx.result.nets.resize(ctx.board.nets.size());
            ctx.result.nets[0].wires.push_back({0, 250.0, {{4000.0, 14000.0}, {20000.0, 14000.0}}});
            ctx.has_routed = true;
            return PlanStageOutcome{};
        });
        runner.set_stage_id_handler("swap_v2", [](const PlanStage&, PlanStageContext& ctx) {
            ctx.result.nets[0].wires.clear();
            // Legal path for NET_A around B1 via y=4000, crossing ONLY C1's pad at (12000, 4000) in one segment.
            ctx.result.nets[0].wires.push_back(
                {0, 250.0, {{4000.0, 14000.0}, {4000.0, 4000.0}, {20000.0, 4000.0}, {20000.0, 14000.0}}});
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        CHECK(rep.verdict == PlanVerdict::DrcFailed);
        REQUIRE(rep.stages[1].before.drc_violations == 1);
        REQUIRE(rep.stages[1].after.drc_violations == 1);
        REQUIRE(rep.stages[1].rolled_back);
        CHECK_THAT(rep.stages[1].rollback_reason, ContainsSubstring("new DRC violation"));
    }

    SECTION("Thread 9: invalid non-ASCII byte in JSON token produces hex diagnostic without raw invalid bytes") {
        std::string bad_tok = "{\"schema_version\": ";
        bad_tok.push_back(static_cast<char>(0xFF));
        bad_tok += "}";
        const PlanParseResult r = parse_routing_plan_json(bad_tok);
        CHECK_FALSE(r.ok);
        REQUIRE_FALSE(r.errors.empty());
        CHECK_THAT(r.errors[0].message, ContainsSubstring("byte 0xFF"));
        for (unsigned char c : r.errors[0].message) {
            CHECK(c < 0x80);
        }
    }

    SECTION("Thread 10: FixedVia instance span override clears inherited padstack backdrill metadata") {
        BoardSpec s;
        s.w = 20000;
        s.h = 14000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "A1", 4000, 7000},
            {"SMD1", "B1", 10000, 7000},
        };
        s.nets = {
            {"NET_A", {"A1-1"}},
            {"NET_B", {"B1-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        // Padstack 0 has backdrill removing layers 2..3.
        b.vias[0].layer_from = 0;
        b.vias[0].layer_to = 3;
        b.vias[0].backdrill_from = 2;
        b.vias[0].backdrill_to = 3;
        // Put NET_B pad on B.Cu (layer 3) directly under (10000, 7000).
        b.pads[1].copper[0].layer = 3;
        // FixedVia for NET_A at (10000, 7000) with explicit instance override 0..3 (supersedes backdrill!).
        FixedVia fv;
        fv.net = 0;
        fv.padstack = 0;
        fv.pos = {10000.0, 7000.0};
        fv.kind = ViaKind::Through;
        fv.layer_from = 0;
        fv.layer_to = 3;
        b.fixed_vias.push_back(fv);

        RouteResult empty_res;
        const StageMetrics m = compute_stage_metrics(b, empty_res, opt.base_options);
        CHECK(m.drc_violations > 0);
    }

    SECTION("Thread 11: retained backdrilled FixedVia verifies copper on effective span and drill on removed layers") {
        BoardSpec s;
        s.w = 20000;
        s.h = 14000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "A1", 4000, 7000},
            {"SMD1", "B1", 10000, 7000},
        };
        s.nets = {
            {"NET_A", {"A1-1"}},
            {"NET_B", {"B1-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        // Padstack 0: diameter=800 um, drill=400 um, backdrilled on layers 2..3 (effective copper span 0..1).
        b.via_span_rules.backdrill_allowed = true;
        b.vias[0].diameter = 800.0;
        b.vias[0].drill = 400.0;
        b.vias[0].layer_from = 0;
        b.vias[0].layer_to = 3;
        b.vias[0].backdrill_from = 2;
        b.vias[0].backdrill_to = 3;
        b.vias[0].backdrill_diameter = 450;
        // Put NET_B pad on B.Cu (layer 3) centered at x=10900 with half-width 400 (x in [10500, 11300]):
        //   - distance to 800 um copper (r=400) at x=10000 is 100 um < 200 um clr (would violate if NOT backdrilled!)
        //   - distance to 400 um drill (r=200) at x=10000 is 300 um >= 250 um hole_clearance_um (CLEAN when backdrilled!)
        b.pads[1].copper[0].layer = 3;
        b.pads[1].pos = {10900.0, 7000.0};
        b.pads[1].copper[0].shape = Shape::rect(10500.0, 6600.0, 11300.0, 7400.0);

        // FixedVia without instance override: inherits padstack backdrill!
        FixedVia fv;
        fv.net = 0;
        fv.padstack = 0;
        fv.pos = {10000.0, 7000.0};
        b.fixed_vias.push_back(fv);

        RouteResult empty_res;
        const StageMetrics m_clean = compute_stage_metrics(b, empty_res, opt.base_options);
        CHECK(m_clean.drc_violations == 0);

        // Now move NET_B pad to x=10700 (x in [10300, 11100]: distance to drill edge = 100 um < 250 um) -> MUST report drill violation!
        Board b_drill = b;
        b_drill.pads[1].pos = {10700.0, 7000.0};
        b_drill.pads[1].copper[0].shape = Shape::rect(10300.0, 6600.0, 11100.0, 7400.0);
        const StageMetrics m_drill = compute_stage_metrics(b_drill, empty_res, opt.base_options);
        CHECK(m_drill.drc_violations > 0);
    }

    SECTION("Thread 12: spatially indexed zone connectivity handles dense obstacle array cleanly") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "G1", 4000, 8000},
            {"SMD1", "G2", 20000, 8000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.pads[0].copper[0].layer = 1;
        b.pads[1].copper[0].layer = 1;
        // Add 20 small keepouts along the top edge (not blocking y=8000) to exercise SpatialIndex.
        for (int i = 0; i < 20; ++i) {
            Keepout ko;
            ko.kind = Keepout::Kind::All;
            ko.layer = 1;
            ko.shape = Shape::rect(2000.0 + i * 900.0, 13000.0, 2400.0 + i * 900.0, 14000.0);
            b.keepouts.push_back(ko);
        }
        Plane pl;
        pl.net = 0;
        pl.layer = 1;
        pl.outline = {{1000.0, 1000.0}, {23000.0, 1000.0}, {23000.0, 15000.0}, {1000.0, 15000.0}};
        b.planes.push_back(pl);

        RouteResult empty_res;
        const StageMetrics m = compute_stage_metrics(b, empty_res, opt.base_options);
        CHECK(m.connections == 1);
        CHECK(m.connections_routed == 1);
    }

    SECTION("Thread 13: built-in Escape stage with escape_planner=true requires a later enabled Route stage") {
        const Board board = make_simple_2layer_board();
        RoutingPlan orphan_escape;
        orphan_escape.stages = {
            {"escape_only", PlanStageKind::Escape, true, true, false, EscapeStageParams{true, false, {}, {}}},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };
        const PlanExecutionReport rej = RoutingPlanRunner(opt).run(board, orphan_escape);
        CHECK_FALSE(rej.ok);
        CHECK(has_error_at(rej.validation_errors, "stages[0]", "later enabled route stage"));

        // Adding an enabled Route stage after Escape makes it valid and executable.
        RoutingPlan with_route;
        with_route.stages = {
            {"escape_first", PlanStageKind::Escape, true, true, false, EscapeStageParams{true, false, {}, {}}},
            {"route", PlanStageKind::Route, true, true, false, RouteStageParams{}},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };
        const PlanExecutionReport ok_rep = RoutingPlanRunner(opt).run(board, with_route);
        REQUIRE(ok_rep.ok);
        CHECK(ok_rep.verdict == PlanVerdict::CompleteClean);
    }

    SECTION("Thread 14: protect_nets guards against inherited auto_planes and stitch_spacing_mm") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "G1", 5000, 12000},
            {"SMD1", "G2", 19000, 12000},
            {"SMD1", "S1", 5000, 5000},
            {"SMD1", "S2", 19000, 5000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"SIG", {"S1-1", "S2-1"}},
        };
        s.wiring = "    (wire (path F.Cu 250  5000 12000  19000 12000) (net GND) (type protect))\n";
        Board board = read_dsn(make_dsn(s));
        // Give GND planes on In1.Cu and In2.Cu so stitch_spacing_mm would place stitching vias on GND if unprotected!
        Plane p1{0, 1, {{1000.0, 1000.0}, {23000.0, 1000.0}, {23000.0, 15000.0}, {1000.0, 15000.0}}, {}};
        Plane p2{0, 2, {{1000.0, 1000.0}, {23000.0, 1000.0}, {23000.0, 15000.0}, {1000.0, 15000.0}}, {}};
        board.planes.push_back(p1);
        board.planes.push_back(p2);

        RoutingPlan plan = make_default_autoroute_plan();
        std::get<RouteStageParams>(plan.stages[0].params).protect_nets = {"GND"};

        RoutingPlanRunnerOptions ropt = opt;
        ropt.base_options.auto_planes = true;
        ropt.base_options.stitch_spacing_mm = 3.0;
        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        const int gnd_idx = board.net_index("GND");
        REQUIRE(gnd_idx >= 0);
        // GND must receive zero new fan-out/stitching vias and zero new planned plane zones!
        CHECK(rep.result.nets[static_cast<std::size_t>(gnd_idx)].vias.empty());
        CHECK(rep.result.nets[static_cast<std::size_t>(gnd_idx)].wires.empty());
        for (const PlannedPlaneZone& z : rep.result.power_planes.zones) {
            CHECK(z.net_name != "GND");
        }

        // If ANOTHER non-protected net (VCC) also has 2+ plane layers alongside protected GND with stitch_spacing_mm > 0,
        // the route stage must fail cleanly rather than mutating protected GND or silently dropping VCC stitching!
        BoardSpec s2 = s;
        s2.comps.push_back({"SMD1", "V1", 5000, 9000});
        s2.comps.push_back({"SMD1", "V2", 19000, 9000});
        s2.nets.push_back({"VCC", {"V1-1", "V2-1"}});
        Board b2 = read_dsn(make_dsn(s2));
        b2.planes.push_back({b2.net_index("GND"), 1, p1.outline, {}});
        b2.planes.push_back({b2.net_index("GND"), 2, p2.outline, {}});
        b2.planes.push_back({b2.net_index("VCC"), 1, p1.outline, {}});
        b2.planes.push_back({b2.net_index("VCC"), 2, p2.outline, {}});
        RoutingPlan plan2 = plan;
        plan2.stages[0].rollback_on_regression = false;
        const PlanExecutionReport rep2 = RoutingPlanRunner(ropt).run(b2, plan2);
        CHECK_FALSE(rep2.ok);
        CHECK_FALSE(rep2.stages[0].ok);
        CHECK_THAT(rep2.stages[0].error, ContainsSubstring("stitch_spacing_mm"));
    }

    SECTION("Thread 15: pre-route dangling copper removal is preserved by the first built-in route stage") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "A1", 5000, 10000},
            {"SMD1", "A2", 19000, 10000},
            {"SMD1", "B1", 5000, 5000},
            {"SMD1", "B2", 19000, 5000},
        };
        s.nets = {
            {"NET_A", {"A1-1", "A2-1"}},
            {"NET_B", {"B1-1", "B2-1"}},
        };
        // Connected wire on NET_A plus a dangling stub; NET_B is unrouted.
        s.wiring =
            "    (wire (path F.Cu 250  5000 10000  19000 10000) (net NET_A) (type protect))\n"
            "    (wire (path F.Cu 250  12000 10000  12000 13000) (net NET_A) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        RoutingPlan plan;
        plan.stages = {
            {"pre_prune", PlanStageKind::CleanupHygiene, true, true, false,
             CleanupHygieneStageParams{false, false, false, true}},
            {"route", PlanStageKind::Route, true, true, false, RouteStageParams{}},
            {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}},
        };

        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        // The pre-route dangling stub removal must STILL be recorded after the route stage!
        CHECK_FALSE(rep.result.removed_copper.empty());
        REQUIRE(rep.result.fixed_wire_removed.size() == board.fixed_wires.size());
        CHECK(rep.result.fixed_wire_removed[0] == 0);
        CHECK(rep.result.fixed_wire_removed[1] == 1);
    }

    SECTION("Thread 16: stopped_early propagates to report and prevents CompleteClean verdict") {
        const Board board = make_simple_2layer_board();
        RoutingPlan plan = make_default_autoroute_plan();

        RoutingPlanRunner runner(opt);
        runner.set_stage_id_handler("cleanup_hygiene", [](const PlanStage&, PlanStageContext&) {
            PlanStageOutcome out;
            out.stopped_early = true;
            out.note = "simulated watchdog interrupt";
            return out;
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        CHECK_FALSE(rep.ok);
        CHECK(rep.stopped_early);
        CHECK(rep.result.stopped_early);
        CHECK(rep.stages[1].stopped_early);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        const std::string rjson = format_plan_report_json(rep, /*include_timing=*/false);
        CHECK_THAT(rjson, ContainsSubstring("\"stopped_early\": true"));
    }

    SECTION("Thread 17: prior auto_planes zones for protected nets are preserved across route stage") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "G1", 5000, 12000},
            {"SMD1", "G2", 19000, 12000},
            {"SMD1", "S1", 5000, 5000},
            {"SMD1", "S2", 19000, 5000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"SIG", {"S1-1", "S2-1"}},
        };
        s.wiring = "    (wire (path F.Cu 250  5000 12000  19000 12000) (net GND) (type protect))\n";
        const Board board = read_dsn(make_dsn(s));

        RoutingPlan plan = make_power_plane_autoroute_plan({"GND:In1.Cu"}, 0.0, {}, true);
        std::get<RouteStageParams>(plan.stages[1].params).protect_nets = {"GND"};

        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, plan);
        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        bool kept_gnd_zone = false;
        for (const PlannedPlaneZone& z : rep.result.power_planes.zones) {
            if (z.net_name == "GND" && z.layer_name == "In1.Cu") kept_gnd_zone = true;
        }
        CHECK(kept_gnd_zone);
    }

    SECTION("Thread 18: report.result connectivity counts always match report.final_metrics") {
        const Board board = make_simple_2layer_board();
        RoutingPlan plan;
        plan.stages = {
            {"custom_wire", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}},
        };

        RoutingPlanRunner runner(opt);
        runner.set_stage_id_handler("custom_wire", [](const PlanStage&, PlanStageContext& ctx) {
            ctx.result.nets.resize(ctx.board.nets.size());
            // Connect net 0's two pads cleanly below y=5000 (avoiding U1-2), intentionally leaving
            // ctx.result.connections_routed untouched (= 0)!
            const Vec2 p0 = ctx.board.pads[static_cast<std::size_t>(ctx.board.nets[0].pads[0])].pos;
            const Vec2 p1 = ctx.board.pads[static_cast<std::size_t>(ctx.board.nets[0].pads[1])].pos;
            ctx.result.nets[0].wires.push_back({0, 250.0, {p0, {p0.x, 3000.0}, {p1.x, 3000.0}, p1}});
            return PlanStageOutcome{};
        });

        const PlanExecutionReport rep = runner.run(board, plan);
        CHECK(rep.final_metrics.connections == 4);
        CHECK(rep.final_metrics.connections_routed == 1);
        CHECK(rep.result.connections == rep.final_metrics.connections);
        CHECK(rep.result.connections_routed == rep.final_metrics.connections_routed);
    }
}

TEST_CASE("Saved escape lanes reach the next route and refill needs a backend", "[plan_contract]") {
    RoutingPlan plan;
    EscapeStageParams escape;
    escape.escape_lanes = true;
    plan.stages = {
        {"escape", PlanStageKind::Escape, true, true, false, escape},
        {"route", PlanStageKind::Route, true, true, false, RouteStageParams{}},
        {"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{}},
    };
    RoutingPlanRunner runner;
    bool received = false;
    runner.set_stage_handler(PlanStageKind::Route, [&](const PlanStage&, PlanStageContext& ctx) {
        received = ctx.options.escape_lanes;
        return PlanStageOutcome{};
    });
    const auto accepted = runner.run_json(Board{}, serialize_routing_plan_json(plan));
    REQUIRE(accepted.validation_errors.empty());
    CHECK(received);
    CHECK_THAT(accepted.stages.at(0).note, ContainsSubstring("escape_lanes=on"));

    std::get<VerifyStageParams>(plan.stages.back().params).refill_zones = true;
    received = false;
    const auto refused = runner.run_json(Board{}, serialize_routing_plan_json(plan));
    CHECK(has_error_at(refused.validation_errors, "stages[2].params.refill_zones", "backend"));
    CHECK_FALSE(received);
    CHECK(refused.stages_executed == 0);
}

namespace {
const char* bare_native_board = R"pcb((kicad_pcb (version 20260101) (generator "test")
    (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
    (net 1 "DATA") (net 2 "CLK")))pcb";

Board bare_plan_board() {
    Board board;
    board.layers = {{"F.Cu"}, {"B.Cu"}};
    board.nets.resize(2);
    board.nets[0].name = "DATA";
    board.nets[1].name = "CLK";
    return board;
}

LengthMatchStageParams match_data() {
    LengthMatchStageParams p;
    PlanLengthMatchGroupSpec group;
    group.name = "bus";
    group.net_patterns = {"DATA", "CLK"};
    group.target_mm = 10;
    group.tolerance_mm = 0.01;
    p.groups.push_back(group);
    return p;
}
}  // namespace

TEST_CASE("A native plan refuses unsupported DSN copper before the first handler", "[plan_contract]") {
    BoardSpec spec;
    spec.wiring = "(arc (layer F.Cu))";
    const auto board = read_dsn(make_dsn(spec));
    REQUIRE(board.fixed_wires.empty());
    REQUIRE(board.fixed_vias.empty());
    const auto pcb = read_kicad_pcb(bare_native_board);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    RoutingPlanRunner runner(options);
    bool started = false;
    runner.set_stage_id_handler("start", [&](const PlanStage&, PlanStageContext&) {
        started = true;
        return PlanStageOutcome{};
    });
    RoutingPlan plan;
    plan.stages = {
        {"start", PlanStageKind::Verify, true, false, false, VerifyStageParams{}},
        {"match", PlanStageKind::LengthMatch, true, false, false, match_data()},
    };
    CHECK_THROWS_WITH(runner.run_json(board, serialize_routing_plan_json(plan)),
                      ContainsSubstring("input.geometry: arc: Unsupported wiring record"));
    CHECK_FALSE(started);
}

TEST_CASE("Native plans validate stage order, units and input identity before execution", "[plan_contract]") {
    const auto pcb = read_kicad_pcb(bare_native_board);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    const RoutingPlanRunner runner(options);
    auto board = bare_plan_board();
    RoutingPlan plan;
    plan.stages = {
        {"match", PlanStageKind::LengthMatch, true, true, false, match_data()},
        {"finish", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{false, false, true}},
        {"route", PlanStageKind::Route, true, true, false, RouteStageParams{}},
        {"pairs", PlanStageKind::DiffPairs, true, true, false, DiffPairsStageParams{}},
        {"planes", PlanStageKind::AutoPlanes, true, true, false, AutoPlanesStageParams{}},
    };
    auto& p = std::get<LengthMatchStageParams>(plan.stages[0].params);
    p.time_matching = true;
    p.tolerance_mm = 0.5;
    auto bad = runner.run_json(board, serialize_routing_plan_json(plan));
    CHECK(bad.stages_executed == 0);
    CHECK(has_error_at(bad.validation_errors, "stages[0].params", "tolerance"));
    CHECK(has_error_at(bad.validation_errors, "stages[0].params.groups[0]", "target"));
    CHECK(has_error_at(bad.validation_errors, "stages[2]", "teardrops"));
    CHECK(has_error_at(bad.validation_errors, "stages[2]", "before length"));
    CHECK(has_error_at(bad.validation_errors, "stages[3]", "pair stage"));
    CHECK(has_error_at(bad.validation_errors, "stages[4]", "planes"));

    plan.stages.resize(1);
    plan.stages[0].params = match_data();
    board.layers.pop_back();
    CHECK(has_error_at(runner.run(board, plan).validation_errors, "stages", "layer counts"));
    board = bare_plan_board();
    board.fixed_wires.push_back({0, 0, 250, {{1000, -2000}, {11000, -2000}}});
    CHECK(has_error_at(runner.run(board, plan).validation_errors, "stages", "Only the DSN has a track of net"));
    board = bare_plan_board();
    board.pads.emplace_back();
    board.pads.back().net = 0;
    CHECK(has_error_at(runner.run(board, plan).validation_errors, "stages", "PCB pad"));
    plan.stages[0].enabled = false;
    CHECK_FALSE(needs_native_board(plan));
}

TEST_CASE("Native matching receives the accepted tracks and protects them from cleanup", "[plan_contract]") {
    const auto pcb = read_kicad_pcb(R"pcb((kicad_pcb (version 20260101) (generator "test")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 1 "DATA") (net 2 "CLK")
        (footprint "T:P" (layer "F.Cu") (at 1 2) (property "Reference" "U1" (at 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "DATA")))
        (footprint "T:P" (layer "F.Cu") (at 11 2) (property "Reference" "U2" (at 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "DATA")))
        (footprint "T:P" (layer "B.Cu") (at 1 4) (property "Reference" "U3" (at 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "B.Cu") (net 2 "CLK")))
        (footprint "T:P" (layer "B.Cu") (at 11 4) (property "Reference" "U4" (at 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "B.Cu") (net 2 "CLK")))))pcb");
    NativePlanInputs inputs{pcb, {}, {}, {}};
    auto board = bare_plan_board();
    auto add_pad = [&](int net, int layer, double x, double y, const char* ref) {
        Pad p;
        p.net = net;
        p.ref = ref;
        p.pin = "1";
        p.pos = {x, y};
        p.copper = {{layer, Shape::rect(x - 250.0, y - 250.0, x + 250.0, y + 250.0)}};
        board.nets[static_cast<std::size_t>(net)].pads.push_back(static_cast<int>(board.pads.size()));
        board.pads.push_back(std::move(p));
    };
    add_pad(0, 0, 1000.0, -2000.0, "U1");
    add_pad(0, 0, 11000.0, -2000.0, "U2");
    add_pad(1, 1, 1000.0, -4000.0, "U3");
    add_pad(1, 1, 11000.0, -4000.0, "U4");
    RouterOptions options;
    RouteResult copper;
    copper.nets.resize(2);
    copper.nets[0].wires.push_back({0, 250, {{1000, -2000}, {11000, -2000}}});
    copper.nets[1].wires.push_back({1, 250, {{1000, -4000}, {11000, -4000}}});
    PlanStageContext ctx{board, options, copper, true, 0};
    std::string text = pcb.raw_text;
    std::set<std::string> keep;
    PlanStageOutcome out;
    apply_native_stage({"route", PlanStageKind::Route, true, true, false, RouteStageParams{}},
                       ctx, inputs, keep, text, out);
    auto accepted = read_kicad_pcb(text);
    REQUIRE(accepted.segments.size() == 2);
    CHECK(accepted.segments[0].start_um.y == 2000);
    CHECK(accepted.segments[1].layer == "B.Cu");
    auto group = match_data();
    apply_native_stage({"match", PlanStageKind::LengthMatch, true, true, false, group},
                       ctx, inputs, keep, text, out);
    CHECK_THAT(out.note, ContainsSubstring("bus meanders=0"));
    CHECK(keep == std::set<std::string>{"CLK", "DATA"});
    const auto matched = text;
    apply_native_stage({"finish", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{}},
                       ctx, inputs, keep, text, out);
    CHECK(text == matched);

    group.groups[0].target_mm.reset();
    group.groups[0].tolerance_mm.reset();
    group.time_matching = true;
    group.tolerance_ps = 2;
    apply_native_stage({"delay", PlanStageKind::LengthMatch, true, true, false, group},
                       ctx, inputs, keep, text, out);
    CHECK(text == matched);
}

TEST_CASE("Native refusal rolls back a middle stage even with the optional gate off", "[plan_contract]") {
    const auto pcb = read_kicad_pcb(bare_native_board);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    const auto board = bare_plan_board();
    RoutingPlan plan;
    auto group = match_data();
    group.groups[0].net_patterns = {"MISSING"};
    plan.stages = {
        {"before", PlanStageKind::Verify, true, false, false, VerifyStageParams{}},
        {"bad", PlanStageKind::LengthMatch, true, false, false, group},
        {"finish", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{false, false, true}},
    };
    auto execute = [&] { return RoutingPlanRunner(options).run_json(board, serialize_routing_plan_json(plan)); };
    const auto report = execute();
    REQUIRE(report.validation_errors.empty());
    REQUIRE(report.stages.size() == 3);
    CHECK_FALSE(report.ok);
    CHECK(report.stages[1].rolled_back);
    CHECK(report.stages[1].kept == report.stages[1].before);
    CHECK_THAT(report.stages[1].error, ContainsSubstring("bus"));
    CHECK_THAT(report.stages[2].note, ContainsSubstring("teardrops=0"));
    CHECK(read_kicad_pcb(report.native_pcb_text).segments.empty());
    CHECK_THAT(format_plan_report_json(report, false), ContainsSubstring("No members"));
    plan.fail_fast = true;
    auto stopped = execute();
    CHECK(stopped.stages[2].skipped);
    CHECK(stopped.native_pcb_text == pcb.raw_text);

    DiffPairsStageParams pairs;
    pairs.pair_rules.emplace_back();
    pairs.pair_rules.back().name = "MISSING";
    plan.stages[1] = {"pairs", PlanStageKind::DiffPairs, true, false, false, pairs};
    const auto refused = execute();
    CHECK_THAT(refused.stages.at(1).error, ContainsSubstring("Unknown differential pair MISSING"));
    CHECK(refused.native_pcb_text == pcb.raw_text);
    pairs.pair_rules.clear();
    plan.stages[1].params = pairs;
    CHECK_THAT(execute().stages.at(1).error, ContainsSubstring("no differential pairs"));
}

TEST_CASE("Saved pair requests keep the tighter board limits and both units", "[plan_contract]") {
    auto pcb = read_kicad_pcb(R"pcb((kicad_pcb (version 20260101) (generator "test")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 1 "USB_P") (net 2 "USB_N")))pcb");
    auto board = bare_plan_board();
    board.nets[0].name = "USB_P";
    board.nets[1].name = "USB_N";
    DiffPairsStageParams p;
    p.skew_budget_mm = 0.125;
    p.skew_budget_ps = 5;
    auto pairs = native_pair_requests(p, board, pcb, {});
    REQUIRE(pairs.size() == 1);
    CHECK(pairs.front().budgets.skew_limit_um == 125);
    CHECK(pairs.front().budgets.skew_limit_ps == 5);
    pairs.front().budgets.skew_limit_um = 75;
    KiCadEditSet edit;
    edit.upsert_properties.push_back(encode_pair_intent_property(pairs.front()));
    pcb = read_kicad_pcb(pcb.write_with_edits(edit));
    p.pair_rules = {{"USB", 170, 190, 0.1, 0.0}};
    pairs = native_pair_requests(p, board, pcb, {});
    REQUIRE(pairs.size() == 1);
    CHECK(pairs.front().preferred_width_um == 170);
    CHECK(pairs.front().preferred_gap_um == 190);
    CHECK(pairs.front().budgets.skew_limit_um == 75);
    CHECK(pairs.front().budgets.skew_limit_ps == 0);
    CHECK_THROWS_WITH(native_pair_requests(p, board, pcb, {"USB_N"}), ContainsSubstring("USB_N"));
    p.pair_rules[0].skew_budget_mm = 1e300;
    CHECK_THROWS_WITH(native_pair_requests(p, board, pcb, {}), ContainsSubstring("board limit"));
}

TEST_CASE("The native gate restores PCB bytes and options after it rejects candidate copper", "[plan_contract]") {
    const auto pcb = read_kicad_pcb(bare_native_board);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    RoutingPlanRunner runner(options);
    RoutingPlan plan;
    plan.stages = {
        {"accepted", PlanStageKind::Verify, true, false, false, VerifyStageParams{}},
        {"longer", PlanStageKind::Route, true, false, true, RouteStageParams{}},
        {"finish", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{false, false, true}},
    };
    runner.set_stage_id_handler("longer", [](const PlanStage&, PlanStageContext& ctx) {
        ctx.result.nets.resize(2);
        ctx.result.nets[0].wires.push_back({0, 250, {{1000, -2000}, {11000, -2000}}});
        ctx.options.cleanup = false;
        ctx.has_routed = true;
        return PlanStageOutcome{};
    });
    plan.fail_fast = true;
    const auto rejected = runner.run_json(bare_plan_board(), serialize_routing_plan_json(plan));
    REQUIRE(rejected.validation_errors.empty());
    const auto& stage = rejected.stages.at(1);
    CHECK(stage.after.track_um_quantized == 10000);
    CHECK(stage.kept.track_um_quantized == 0);
    CHECK(stage.rolled_back);
    CHECK(rejected.native_pcb_text == pcb.raw_text);
    CHECK(rejected.result.nets.at(0).wires.empty());
    CHECK(rejected.stages.at(2).skipped);
    CHECK_FALSE(rejected.ok);
}

TEST_CASE("Via reduction and native output reject incompatible requests before routing", "[plan_contract]") {
    const auto pcb = read_kicad_pcb(bare_native_board);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    options.use_route_via_reduction = true;
    options.base_options.cleanup = false;
    options.base_options.only_nets = {"CLK"};
    RouteStageParams route;
    route.protect_nets = {"DATA"};
    RoutingPlan plan;
    plan.stages = {
        {"route", PlanStageKind::Route, true, true, false, route},
        {"finish", PlanStageKind::CleanupHygiene, true, true, false, CleanupHygieneStageParams{true, true, true}},
    };
    const auto report = RoutingPlanRunner(options).run(bare_plan_board(), plan);
    CHECK(report.stages_executed == 0);
    CHECK(has_error_at(report.validation_errors, "stages", "net selection"));
    CHECK(has_error_at(report.validation_errors, "stages[1]", "protected"));
    CHECK(has_error_at(report.validation_errors, "stages[1].params.via_reduce", "cleanup"));
    options.base_options.cleanup = true;
    const auto with_pass = RoutingPlanRunner(options).run(bare_plan_board(), plan);
    CHECK_FALSE(has_error_at(with_pass.validation_errors, "stages[1].params.via_reduce"));
    CHECK(with_pass.stages_executed == 0);
}

namespace {
struct StagePairBoard {
    std::string pcb;
    Board board;
    std::map<std::string, double> gap_um;
};

struct StagePairSpec {
    std::string name;
    double y_mm;
    bool closed = false;  // a keepout with a hole around the source pads
    double gap_um = 400;
    double clearance_um = 200;  // of the DSN
};

// Pairs from x = 5 mm to x = 25 mm. Each leg is 200 um wide.
StagePairBoard stage_pair_board(const std::vector<StagePairSpec>& specs) {
    StagePairBoard out;
    out.board.layers = {{"F.Cu"}, {"B.Cu"}};
    out.board.vias.push_back({"Via[0-1]_600:300_um", 600, 300, 0, 1});
    std::ostringstream nets, body;
    for (const auto& spec : specs) {
        const double pitch = (spec.gap_um + 200) / 1000;
        out.gap_um[spec.name] = spec.gap_um;
        for (const auto& [suffix, dy] : {std::pair{"_P", 0.0}, std::pair{"_N", pitch}}) {
            Net net;
            net.name = spec.name + suffix;
            net.width = 200;
            net.clearance = spec.clearance_um;
            net.via = 0;
            const int id = static_cast<int>(out.board.nets.size());
            nets << "(net " << id + 1 << " \"" << net.name << "\")";
            for (const auto& [ref, x] : {std::pair{"U", 5.0}, std::pair{"J", 25.0}}) {
                const Vec2 at{x * 1000, -(spec.y_mm + dy) * 1000};
                const std::vector<Vec2> box = {{at.x - 250, at.y - 40}, {at.x + 250, at.y - 40},
                                               {at.x + 250, at.y + 40}, {at.x - 250, at.y + 40}};
                net.pads.push_back(static_cast<int>(out.board.pads.size()));
                out.board.pads.push_back({ref + spec.name, suffix + 1, id, at, {{0, Shape::polygon(box)}}});
                body << "(footprint \"T\" (layer \"F.Cu\") (at " << x << " " << spec.y_mm + dy
                     << ") (property \"Reference\" \"" << ref + spec.name << "\" (at 0 0) (layer \"F.SilkS\")) (pad \""
                     << suffix + 1 << "\" smd rect (at 0 0) (size 0.5 0.08) (layers \"F.Cu\") (net " << id + 1 << " \""
                     << net.name << "\")))\n";
            }
            out.board.nets.push_back(std::move(net));
        }
        if (spec.closed) {
            const auto ring = [&](double r) {
                std::ostringstream o;
                const double y0 = spec.y_mm - r, y1 = spec.y_mm + pitch + r;
                o << "(polygon (pts (xy " << 5 - r << " " << y0 << ") (xy " << 5 + r << " " << y0 << ") (xy " << 5 + r
                  << " " << y1 << ") (xy " << 5 - r << " " << y1 << ")))";
                return o.str();
            };
            body << "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (keepout (tracks not_allowed) (vias not_allowed)) "
                 << ring(1.4) << ring(0.6) << ")\n";
        }
    }
    out.pcb = "(kicad_pcb (version 20260101) (generator \"test\") (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n" +
              nets.str() + "\n" + body.str() + "(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\")))\n";
    return out;
}

PlanExecutionReport run_pair_stage(const StagePairBoard& b, const std::vector<std::string>& order, int threads = 1,
                                   double skew_mm = -1) {
    const auto pcb = read_kicad_pcb(b.pcb);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    options.threads_override = threads;
    DiffPairsStageParams params;
    for (const auto& name : order) {
        params.pair_rules.emplace_back();
        params.pair_rules.back().name = name;
        params.pair_rules.back().width_um = 200;
        params.pair_rules.back().gap_um = b.gap_um.at(name);
    }
    if (skew_mm >= 0) params.pair_rules.back().skew_budget_mm = skew_mm;
    RoutingPlan plan;
    plan.stages = {{"pairs", PlanStageKind::DiffPairs, true, true, false, params},
                   {"verify", PlanStageKind::Verify, true, true, false, VerifyStageParams{}}};
    return RoutingPlanRunner(options).run(b.board, plan);
}
}  // namespace

namespace {
Board area_board(const std::string& extra, bool exported = true) {
    BoardSpec spec;
    spec.width = 150;
    spec.clearance = 150;
    spec.comps = {{"SMD1", "U1", 3000, 5000}, {"SMD1", "U2", 17000, 5000}};
    spec.nets = {{"A", {"U1-1", "U2-1"}}};
    spec.extra_structure = extra;
    auto text = make_dsn(spec);
    if (exported) text.replace(text.find("\"test\""), 6, "\"KiCad's Pcbnew\"");
    return read_dsn(text);
}

std::string rule_area(const std::string& flags, const std::string& window = "") {
    return "(zone (layer \"F.Cu\") (keepout " + flags + ") "
           "(polygon (pts (xy 8 -1) (xy 12 -1) (xy 12 -4) (xy 8 -4)))" + window + ")";
}

KiCadPcb area_pcb(const std::string& zones) {
    return read_kicad_pcb("(kicad_pcb (version 20260206) (generator test) "
                          "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal)) " + zones + ")");
}

const std::string both = "(tracks not_allowed) (vias not_allowed)";
const std::string outer = "(polygon F.Cu 0 8000 1000 12000 1000 12000 4000 8000 4000)";
}  // namespace

TEST_CASE("Only a unique DSN copy of a native rule area uses the margin alone", "[plan_contract][item390]") {
    const std::string copy = "(keepout \"\" " + outer + ")";
    const auto window = "(window (polygon F.Cu 0 9000 2000 10000 2000 10000 3000 9000 3000))";
    const auto native_window = "(polygon (pts (xy 9 -2) (xy 10 -2) (xy 10 -3) (xy 9 -3)))";
    const std::string with_window = "(keepout \"\" " + outer + window + ")";
    const auto zone = rule_area(both);
    auto matches = [](const std::string& dsn, const std::string& areas) {
        Board b = area_board(dsn);
        REQUIRE_FALSE(b.keepouts.empty());
        match_rule_areas(b, area_pcb(areas));
        return std::count_if(b.keepouts.begin(), b.keepouts.end(), [](const Keepout& ko) {
            return ko.source == Keepout::Source::RuleArea;
        });
    };
    auto raw = area_board(copy, false);
    match_rule_areas(raw, area_pcb(zone));
    CHECK(raw.keepouts.at(0).source == Keepout::Source::Other);
    CHECK(matches(copy, zone) == 1);
    CHECK(matches(copy + copy, zone) == 0);
    CHECK(matches(copy, zone + zone) == 0);
    CHECK(matches(copy + "(via_keepout \"\" " + outer + ")", zone) == 0);
    CHECK(matches("(keepout named " + outer + ")", zone) == 0);
    CHECK(matches("(keepout \"\" " + outer + " (rule (clearance 250)))", zone) == 0);
    CHECK(matches("(wire_keepout \"\" " + outer + ")", zone) == 0);
    CHECK(matches("(keepout \"\" (polygon B.Cu 0 8000 1000 12000 1000 12000 4000 8000 4000))", zone) == 0);
    CHECK(matches("(keepout \"\" (polygon F.Cu 0 8000 1000 12000 1000 12000 4000 8000 4000.001))", zone) == 0);
    CHECK(matches(with_window, zone) == 0);
    CHECK(matches(copy, rule_area(both, native_window)) == 0);
    CHECK(matches(with_window, rule_area(both, native_window)) == 1);
}

TEST_CASE("A rule area applies only to the forbidden copper and keeps the configured margin", "[plan_contract][item390]") {
    const auto kind = GENERATE(Keepout::Kind::All, Keepout::Kind::Wire, Keepout::Kind::Via);
    const bool wire = kind != Keepout::Kind::Via, via = kind != Keepout::Kind::Wire;
    const std::string type = !wire ? "via_keepout" : !via ? "wire_keepout" : "keepout";
    auto b = area_board("(" + type + " \"\" " + outer + ")");
    RouterOptions opt;
    b.via_span_rules.backdrill_allowed = GENERATE(false, true);  // exercise both verifier paths
    opt.clearance_margin_um = GENERATE(10., 25.);
    opt.hole_clearance_um = 500;
    auto clear = [&](bool drill, double gap) {
        RouteResult r;
        r.nets.resize(1);
        if (drill) r.nets[0].vias.push_back({0, {10000, 4300 + gap}});
        else r.nets[0].wires.push_back({0, 150, {{9000, 4075 + gap}, {11000, 4075 + gap}}});
        return verify_routes(b, r, opt).empty();
    };
    // A standalone DSN still needs net clearance and, for a full keepout, hole clearance.
    CHECK(clear(false, 100) == !wire);
    CHECK(clear(true, 100) == !via);
    CHECK(clear(true, 200) == (kind != Keepout::Kind::All));
    match_rule_areas(b, area_pcb(rule_area(!wire ? "(tracks allowed) (vias not_allowed)" :
                                          !via ? "(tracks not_allowed) (vias allowed)" : both)));
    for (bool drill : {false, true}) {
        CHECK(clear(drill, opt.clearance_margin_um));
        CHECK(clear(drill, opt.clearance_margin_um - 1) == !(drill ? via : wire));
        CHECK(clear(drill, -20) == !(drill ? via : wire));
    }
}

TEST_CASE("A through via fits the native slot by its copper diameter", "[plan_contract][item390]") {
    BoardSpec spec;
    spec.comps = {{"SMD1", "U1", 3000, 5000}, {"SMD1", "U2", 17000, 5000, "back"}};
    spec.nets = {{"A", {"U1-1", "U2-1"}}};
    auto b = read_dsn(make_dsn(spec));
    const auto pcb = area_pcb(R"(
        (zone (layer "F.Cu") (keepout (tracks allowed) (vias not_allowed) (pads not_allowed))
              (polygon (pts (xy 0 0) (xy 9.66 0) (xy 9.66 -10) (xy 0 -10))))
        (zone (layer "F.Cu") (keepout (tracks allowed) (vias not_allowed))
              (polygon (pts (xy 10.34 0) (xy 20 0) (xy 20 -10) (xy 10.34 -10))))
        (zone (layer "F.Cu") (keepout (tracks allowed) (vias allowed) (pads not_allowed))
              (polygon (pts (xy 8 -1) (xy 12 -1) (xy 12 -9) (xy 8 -9)))))");
    b.keepouts = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb)).keepouts;
    REQUIRE(b.keepouts.size() == 2);
    for (const auto& ko : b.keepouts) {
        REQUIRE(ko.kind == Keepout::Kind::Via);
        REQUIRE(ko.source == Keepout::Source::RuleArea);
    }
    RouterOptions opt;
    opt.grid_um = 50;
    const auto result = route_board(b, opt);
    CHECK(copper_connected(b, result, 0));
    CHECK(verify_routes(b, result, opt).empty());
    REQUIRE(result.nets[0].vias.size() == 1);
    CHECK(std::abs(result.nets[0].vias[0].pos.x - 10000) <= 30);
    opt.clearance_margin_um = 41;
    CHECK_FALSE(verify_routes(b, result, opt).empty());
}

TEST_CASE("An ordinary net can use a narrow channel between native rule areas", "[plan_contract][item390]") {
    auto b = area_board(R"((keepout "" (polygon F.Cu 0 8000 0 12000 0 12000 4880 8000 4880))
                           (keepout "" (polygon F.Cu 0 8000 5120 12000 5120 12000 10000 8000 10000)))");
    const auto pcb = area_pcb(R"(
        (zone (layer "F.Cu") (keepout (tracks not_allowed) (vias not_allowed))
              (polygon (pts (xy 8 0) (xy 12 0) (xy 12 -4.88) (xy 8 -4.88))))
        (zone (layer "F.Cu") (keepout (tracks not_allowed) (vias not_allowed))
              (polygon (pts (xy 8 -5.12) (xy 12 -5.12) (xy 12 -10) (xy 8 -10)))))");
    match_rule_areas(b, pcb);
    RouterOptions opt;
    opt.grid_um = 50;
    const auto result = route_board(b, opt);
    CHECK(copper_connected(b, result, 0));
    CHECK(verify_routes(b, result, opt).empty());
    CHECK(result.nets[0].vias.empty());
    CHECK_FALSE(verify_routes(area_board("(keepout \"\" (polygon F.Cu 0 8000 0 12000 0 12000 4880 8000 4880))"),
                              result, opt).empty());
}

namespace {
struct PathPad {
    std::string ref, pin;
    int leg;  // 0 = P, 1 = N
    double x, y;
};

// One pair A_P / A_N with 0.2 mm tracks and gap. The DSN board and the KiCad board have the same pads.
StagePairBoard path_board(const std::vector<PathPad>& pads, const std::string& extra = {}) {
    StagePairBoard out;
    out.gap_um["A"] = 200;
    out.board.layers = {{"F.Cu"}, {"B.Cu"}};
    out.board.vias.push_back({"Via[0-1]_600:300_um", 600, 300, 0, 1});
    for (const auto* name : {"A_P", "A_N"}) {
        Net net;
        net.name = name;
        net.width = 200;
        net.clearance = 150;
        net.via = 0;
        out.board.nets.push_back(net);
    }
    std::ostringstream body;
    for (const auto& pad : pads) {
        const Vec2 at{pad.x * 1000, -pad.y * 1000};
        const std::vector<Vec2> box = {{at.x - 100, at.y - 100}, {at.x + 100, at.y - 100},
                                       {at.x + 100, at.y + 100}, {at.x - 100, at.y + 100}};
        out.board.nets[pad.leg].pads.push_back(static_cast<int>(out.board.pads.size()));
        out.board.pads.push_back({pad.ref, pad.pin, pad.leg, at, {{0, Shape::polygon(box)}}});
        body << "(footprint \"T\" (layer \"F.Cu\") (at " << pad.x << " " << pad.y << ") (property \"Reference\" \"" << pad.ref
             << "\" (at 0 0) (layer \"F.SilkS\")) (pad \"" << pad.pin << "\" smd rect (at 0 0) (size 0.2 0.2) (layers \"F.Cu\") (net "
             << pad.leg + 1 << " \"" << out.board.nets[pad.leg].name << "\")))\n";
    }
    out.pcb = "(kicad_pcb (version 20260101) (generator \"test\") (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
              "(net 1 \"A_P\") (net 2 \"A_N\")\n" + body.str() + extra +
              "(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\")))\n";
    return out;
}

using PairPath = std::vector<std::array<std::string, 2>>;

PlanExecutionReport run_path(const StagePairBoard& b, const PairPath& path, int threads = 1,
                             DiffPairStageMode mode = DiffPairStageMode::Joint, double time_limit_s = 0) {
    const auto pcb = read_kicad_pcb(b.pcb);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    options.threads_override = threads;
    options.base_options.time_limit_s = time_limit_s;
    DiffPairsStageParams params;
    params.mode = mode;
    params.pair_rules.emplace_back();
    params.pair_rules[0].name = "A";
    params.pair_rules[0].width_um = params.pair_rules[0].gap_um = 200;
    params.pair_rules[0].path = path;
    RoutingPlan plan;
    plan.stages = {{"pairs", PlanStageKind::DiffPairs, true, true, false, params},
                   {"verify", PlanStageKind::Verify, true, true, false, VerifyStageParams{}}};
    return RoutingPlanRunner(options).run(b.board, plan);
}

bool track_ends_at(const KiCadPcb& pcb, const std::string& net, double x, double y) {
    const auto tracks = pcb.segments_on_net(net);
    return std::any_of(tracks.begin(), tracks.end(), [&](const auto* s) {
        return norm(s->start_um - Vec2{x * 1000, y * 1000}) < 1 || norm(s->end_um - Vec2{x * 1000, y * 1000}) < 1;
    });
}

// A protection part D1 is away from the direct line between U1 and J1.
const std::vector<PathPad> kProtection = {{"U1", "1", 0, 5, 5},  {"U1", "2", 1, 5, 5.6},  {"D1", "1", 0, 15, 11},
                                          {"D1", "2", 1, 15, 11.6}, {"J1", "1", 0, 25, 5}, {"J1", "2", 1, 25, 5.6}};
const PairPath kProtectionPath = {{"U1-1", "U1-2"}, {"D1-1", "D1-2"}, {"J1-1", "J1-2"}};
}  // namespace

TEST_CASE("The pair search respects additional DSN walls before the pair check", "[plan_contract][item390]") {
    const auto mode = GENERATE(DiffPairStageMode::Joint, DiffPairStageMode::LeadAndFollow);
    auto b = path_board({{"U", "1", 0, 5, 6}, {"U", "2", 1, 5, 6.5},
                         {"J", "1", 0, 25, 6}, {"J", "2", 1, 25, 6.5}});
    // The central gap is 0.8 mm. Two 0.2 mm tracks and their gap would fit
    // with the rule-area margin, but not with the full DSN clearance.
    auto wall = [](double y0, double y1) {
        Keepout ko;
        ko.shape = Shape::rect(8000, y0, 22000, y1);
        return ko;
    };
    b.board.keepouts = {wall(-20000, -6650), wall(-5850, 0)};
    const auto blocked = run_path(b, {}, 1, mode);
    REQUIRE(blocked.validation_errors.empty());
    const auto& stage = blocked.stages.at(0);
    CHECK_FALSE(stage.pairs.at(0).ok);
    CHECK(stage.violations.empty());  // the search itself had to refuse it
    for (auto& ko : b.board.keepouts) ko.kind = Keepout::Kind::Via;
    const auto open = run_path(b, {}, 1, mode);
    REQUIRE(open.stages.at(0).pairs.at(0).ok);
    CHECK(open.final_metrics.drc_violations == 0);
    CHECK(copper_connected(b.board, open.result, 0));
    CHECK(copper_connected(b.board, open.result, 1));
}

TEST_CASE("A pair goes through the named pads in order", "[plan_contract][item363]") {
    const auto b = path_board(kProtection);
    for (const auto mode : {DiffPairStageMode::Joint, DiffPairStageMode::LeadAndFollow}) {
        const auto report = run_path(b, kProtectionPath, 1, mode);
        REQUIRE(report.validation_errors.empty());
        INFO(report.stages.at(0).error);
        CHECK(report.stages.at(0).ok);
        CHECK(report.verdict == PlanVerdict::CompleteClean);
        CHECK(report.final_metrics.connections_routed == 4);
        CHECK(report.final_metrics.drc_violations == 0);
        const auto pcb = read_kicad_pcb(report.native_pcb_text);
        CHECK(track_ends_at(pcb, "A_P", 15, 11));
        CHECK(track_ends_at(pcb, "A_N", 15, 11.6));
        const auto other = run_path(b, kProtectionPath, 4, mode);
        CHECK(other.native_pcb_text == report.native_pcb_text);
        CHECK(format_plan_report_json(other, false) == format_plan_report_json(report, false));
    }
    // Without the path, the plan cannot know the ends of the pair.
    const auto report = run_path(b, {});
    CHECK(report.stages.at(0).rolled_back);
    CHECK_THAT(report.stages.at(0).pairs.at(0).reason, ContainsSubstring("explicit source and load endpoints are required"));
}

TEST_CASE("The pair stage connects the second row of a connector", "[plan_contract][item363]") {
    // Row B of J1 has the two nets in the opposite order.
    const auto b = path_board({{"U1", "1", 0, 5, 5}, {"U1", "2", 1, 5, 5.6}, {"J1", "A6", 0, 22, 5}, {"J1", "A7", 1, 22, 5.6},
                               {"J1", "B7", 1, 25, 5}, {"J1", "B6", 0, 25, 5.6}});
    const PairPath path = {{"U1-1", "U1-2"}, {"J1-A6", "J1-A7"}};
    const auto report = run_path(b, path);
    INFO(report.stages.at(0).error);
    CHECK(report.stages.at(0).ok);
    CHECK(report.verdict == PlanVerdict::CompleteClean);
    CHECK(report.final_metrics.connections_routed == 4);
    CHECK(report.final_metrics.drc_violations == 0);
    // The board file has the same copper as the result.
    const auto pcb = read_kicad_pcb(report.native_pcb_text);
    for (int net : {0, 1}) {
        std::size_t segments = 0;
        for (const auto& w : report.result.nets.at(net).wires) segments += w.pts.size() - 1;
        CHECK(pcb.segments_on_net(b.board.nets[net].name).size() == segments);
        CHECK(pcb.vias_on_net(b.board.nets[net].name).size() == report.result.nets.at(net).vias.size());
    }
    CHECK(run_path(b, path, 4).native_pcb_text == report.native_pcb_text);
}

TEST_CASE("A pair stage names the pad that it cannot connect", "[plan_contract][item363]") {
    // A rule area closes the second row.
    const auto b = path_board({{"U1", "1", 0, 5, 5}, {"U1", "2", 1, 5, 5.6}, {"J1", "A6", 0, 22, 5}, {"J1", "A7", 1, 22, 5.6},
                               {"J1", "B6", 0, 25, 5}});
    auto closed = b;
    for (int layer : {0, 1}) {
        Keepout ko;
        ko.layer = layer;
        ko.shape = Shape::polygon({{24000, -4000}, {26000, -4000}, {26000, -6000}, {24000, -6000}});
        closed.board.keepouts.push_back(ko);
    }
    CHECK(run_path(b, {{"U1-1", "U1-2"}, {"J1-A6", "J1-A7"}}).verdict == PlanVerdict::CompleteClean);
    const auto report = run_path(closed, {{"U1-1", "U1-2"}, {"J1-A6", "J1-A7"}});
    CHECK(report.stages.at(0).rolled_back);
    CHECK_THAT(report.stages.at(0).pairs.at(0).reason, ContainsSubstring("Incomplete native connection on A_P: pad J1-B6: no terminal"));
    CHECK(report.native_pcb_text == b.pcb);
}

TEST_CASE("The time limit of the job applies when the pair stage connects the other pads", "[plan_contract][item363]") {
    const auto b = path_board({{"U1", "1", 0, 5, 5}, {"U1", "2", 1, 5, 5.6}, {"J1", "A6", 0, 22, 5}, {"J1", "A7", 1, 22, 5.6},
                               {"J1", "B7", 1, 25, 5}, {"J1", "B6", 0, 25, 5.6}});
    const PairPath path = {{"U1-1", "U1-2"}, {"J1-A6", "J1-A7"}};
    const auto report = run_path(b, path, 1, DiffPairStageMode::Joint, 1e-9);
    CHECK(report.verdict == PlanVerdict::Incomplete);
    CHECK(report.stages.at(0).stopped_early);
    CHECK_THAT(report.stages.at(0).pairs.at(0).reason, ContainsSubstring("time limit"));
    CHECK(report.native_pcb_text == b.pcb);
    // A long limit does not change the result.
    CHECK(run_path(b, path, 1, DiffPairStageMode::Joint, 1e6).native_pcb_text == run_path(b, path).native_pcb_text);
}

TEST_CASE("The time limit stops the search for the other pads of a pair", "[plan_contract][item363]") {
    // The pair is short. A rule area closes each other pad, so the search for them takes much longer than the limit.
    std::vector<PathPad> pads = {{"U1", "1", 0, 5, 5}, {"U1", "2", 1, 5, 5.6}, {"J1", "1", 0, 8, 5}, {"J1", "2", 1, 8, 5.6}};
    std::string walls;
    for (int i = 0; i < 12; ++i) {
        const double x = 4 + 2 * i, y = 15;
        pads.push_back({"T" + std::to_string(i), "1", i % 2, x, y});
        std::ostringstream wall;
        wall << "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (keepout (tracks not_allowed) (vias not_allowed)) "
             << "(polygon (pts (xy " << x - 0.6 << ' ' << y - 0.6 << ") (xy " << x + 0.6 << ' ' << y - 0.6 << ") (xy " << x + 0.6 << ' '
             << y + 0.6 << ") (xy " << x - 0.6 << ' ' << y + 0.6 << "))))\n";
        walls += wall.str();
    }
    const auto b = path_board(pads, walls);
    const PairPath path = {{"U1-1", "U1-2"}, {"J1-1", "J1-2"}};
    // The limit can end before or during this search. The stage reports the stop in the two cases.
    const auto report = run_path(b, path, 1, DiffPairStageMode::Joint, 0.01);
    CHECK(report.verdict == PlanVerdict::Incomplete);
    CHECK(report.stages.at(0).stopped_early);
    CHECK_FALSE(run_path(b, path).stages.at(0).stopped_early);
}

TEST_CASE("The plan refuses a wrong pad name in a pair path", "[plan_contract][item363]") {
    const auto b = path_board(kProtection);
    auto path = kProtectionPath;
    path[1][1] = "D1-9";
    auto report = run_path(b, path);
    REQUIRE(report.validation_errors.size() == 1);
    CHECK(report.validation_errors[0].path == "stages[0].params.pair_rules[0].path[1]");
    CHECK_THAT(report.validation_errors[0].message, ContainsSubstring("Net A_N has no pad D1-9"));
    path[1] = {"D1-2", "D1-1"};  // The legs are exchanged.
    CHECK(run_path(b, path).validation_errors.size() == 1);
}

TEST_CASE("A blocked pair names the obstacle and the place", "[plan_contract][item363]") {
    const std::string wall = "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (keepout (tracks not_allowed) (vias not_allowed)) "
                             "(polygon (pts (xy 19 0) (xy 20 0) (xy 20 20) (xy 19 20))))\n";
    const auto b = path_board(kProtection, wall);
    for (const auto mode : {DiffPairStageMode::Joint, DiffPairStageMode::LeadAndFollow}) {
        const auto report = run_path(b, kProtectionPath, 1, mode);
        CHECK(report.stages.at(0).rolled_back);
        const auto& reason = report.stages.at(0).pairs.at(0).reason;
        INFO(reason);
        CHECK_THAT(reason, ContainsSubstring("a rule area stopped it at (18") && ContainsSubstring("(from D1 to J1)"));
        CHECK(report.native_pcb_text == b.pcb);
    }
    // The pads of the source have no exit.
    const std::string box = "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (keepout (tracks not_allowed) (vias not_allowed)) "
                            "(polygon (pts (xy 4 4) (xy 6 4) (xy 6 6.6) (xy 4 6.6))))\n";
    for (const auto mode : {DiffPairStageMode::Joint, DiffPairStageMode::LeadAndFollow}) {
        const auto report = run_path(path_board(kProtection, box), kProtectionPath, 1, mode);
        const auto& reason = report.stages.at(0).pairs.at(0).reason;
        INFO(reason);
        CHECK_THAT(reason, ContainsSubstring("no legal exit from U1-") && ContainsSubstring("stopped by a rule area"));
    }
}

namespace {
// The pair router goes nearer to a rule area than the check of a DSN board permits. A test with a bend at the gap
// thus gives the walls only to the KiCad board.
// Rule areas divide the board. Their one gap is on F.Cu and has space for one pair only.
struct GapPad {
    std::string ref;
    int net;
    double x, y;
};

struct ClosedArea {
    double x1, y1, x2, y2;
    std::vector<int> layers = {0, 1};
    bool in_dsn = true;
};

// Each pair name gives the nets <name>_P and <name>_N. The pads of one part have the numbers 1, 2, ...
StagePairBoard gap_board(const std::vector<std::string>& pairs, const std::vector<GapPad>& pads, std::vector<ClosedArea> closed = {},
                         bool walls_in_dsn = false) {
    StagePairBoard out;
    out.board.layers = {{"F.Cu"}, {"B.Cu"}};
    out.board.vias.push_back({"Via[0-1]_600:300_um", 600, 300, 0, 1});
    std::ostringstream body;
    for (const auto& pair : pairs) {
        out.gap_um[pair] = 200;
        for (const char* leg : {"_P", "_N"}) {
            Net net;
            net.name = pair + leg;
            net.width = 200;
            net.clearance = 150;
            net.via = 0;
            out.board.nets.push_back(net);
            body << "(net " << out.board.nets.size() << " \"" << net.name << "\")\n";
        }
    }
    std::map<std::string, int> pins;
    for (const auto& pad : pads) {
        const std::string pin = std::to_string(++pins[pad.ref]);
        const Vec2 at{pad.x * 1000, -pad.y * 1000};
        const std::vector<Vec2> box = {{at.x - 100, at.y - 100}, {at.x + 100, at.y - 100},
                                       {at.x + 100, at.y + 100}, {at.x - 100, at.y + 100}};
        out.board.nets[pad.net].pads.push_back(static_cast<int>(out.board.pads.size()));
        out.board.pads.push_back({pad.ref, pin, pad.net, at, {{0, Shape::polygon(box)}}});
        body << "(footprint \"T\" (layer \"F.Cu\") (at " << pad.x << " " << pad.y << ") (property \"Reference\" \"" << pad.ref
             << "\" (at 0 0) (layer \"F.SilkS\")) (pad \"" << pin << "\" smd rect (at 0 0) (size 0.2 0.2) (layers \"F.Cu\") (net "
             << pad.net + 1 << " \"" << out.board.nets[pad.net].name << "\")))\n";
    }
    closed.push_back({14, 0, 16, 9.4, {0}, walls_in_dsn});
    closed.push_back({14, 10.6, 16, 20, {0}, walls_in_dsn});
    closed.push_back({14, 0, 16, 20, {1}, walls_in_dsn});
    for (const auto& a : closed) {
        body << "(zone (net 0) (net_name \"\") (layers";
        for (const int layer : a.layers) body << " \"" << out.board.layers[layer].name << "\"";
        body << ") (keepout (tracks not_allowed) (vias not_allowed)) (polygon (pts (xy " << a.x1 << ' ' << a.y1 << ") (xy " << a.x2 << ' ' << a.y1 << ") (xy " << a.x2 << ' ' << a.y2 << ") (xy " << a.x1 << ' ' << a.y2
             << "))))\n";
        if (!a.in_dsn) continue;
        for (const int layer : a.layers) {
            Keepout ko;
            ko.layer = layer;
            ko.shape = Shape::polygon({{a.x1 * 1000, -a.y1 * 1000}, {a.x2 * 1000, -a.y1 * 1000},
                                       {a.x2 * 1000, -a.y2 * 1000}, {a.x1 * 1000, -a.y2 * 1000}});
            out.board.keepouts.push_back(ko);
        }
    }
    out.pcb = "(kicad_pcb (version 20260101) (generator \"test\") (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n" + body.str() +
              "(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\")))\n";
    return out;
}

// The part U<name> is the start and the part J<name> is the end of each pair.
PlanExecutionReport run_gap(const StagePairBoard& b, const std::vector<std::string>& order, int threads = 1, double time_limit_s = 0,
                            DiffPairStageMode mode = DiffPairStageMode::Joint) {
    const auto pcb = read_kicad_pcb(b.pcb);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    options.threads_override = threads;
    options.base_options.time_limit_s = time_limit_s;
    DiffPairsStageParams params;
    params.mode = mode;
    for (const auto& name : order)
        params.pair_rules.push_back({name, 200, 200, {}, {},
                                     {{"U" + name + "-1", "U" + name + "-2"}, {"J" + name + "-1", "J" + name + "-2"}}});
    RoutingPlan plan;
    plan.stages = {{"pairs", PlanStageKind::DiffPairs, true, true, false, params},
                   {"verify", PlanStageKind::Verify, true, true, false, VerifyStageParams{}}};
    return RoutingPlanRunner(options).run(b.board, plan);
}

// Give the four pads of a pair that goes through the gap. `y` is the place of its first net.
std::vector<GapPad> through_gap(const std::string& name, int net, double y) {
    return {{"U" + name, net, 5, y}, {"U" + name, net + 1, 5, y + 0.6}, {"J" + name, net, 25, y}, {"J" + name, net + 1, 25, y + 0.6}};
}

void append(std::vector<GapPad>& to, const std::vector<GapPad>& from) { to.insert(to.end(), from.begin(), from.end()); }

// The opposite order of the request and each number of threads give the same result.
void check_same_for_each_run(const StagePairBoard& b, std::vector<std::string> order, const PlanExecutionReport& report) {
    std::reverse(order.begin(), order.end());
    for (const int threads : {1, 4, 16}) {
        const auto other = run_gap(b, order, threads);
        CHECK(other.native_pcb_text == report.native_pcb_text);
        CHECK(format_plan_report_json(other, false) == format_plan_report_json(report, false));
    }
}
}  // namespace

TEST_CASE("A refused pair gets a second try after the pair in its gap is removed", "[plan_contract][item363][second_try]") {
    // Pair A takes the gap first. Then the closed pad TA-1 removes pair A.
    auto pads = through_gap("A", 0, 5);
    append(pads, through_gap("B", 2, 14));
    pads.push_back({"TA", 0, 8, 2});
    const auto b = gap_board({"A", "B"}, pads, {{7, 1, 9, 3}});
    for (const auto mode : {DiffPairStageMode::Joint, DiffPairStageMode::LeadAndFollow}) {
        const auto report = run_gap(b, {"A", "B"}, 1, 0, mode);
        REQUIRE(report.validation_errors.empty());
        const auto& stage = report.stages.at(0);
        INFO(stage.error << stage.note);
        CHECK_FALSE(stage.rolled_back);
        REQUIRE(stage.pairs.size() == 2);
        CHECK_FALSE(stage.pairs[0].ok);
        CHECK_THAT(stage.pairs[0].reason, ContainsSubstring("Incomplete native connection on A_P: pad TA-1"));
        CHECK(stage.pairs[1].ok);
        CHECK(stage.pairs[1].reason.empty());
        CHECK_THAT(stage.note, ContainsSubstring("tried again=1"));
        CHECK(report.verdict == PlanVerdict::Incomplete);
        CHECK(report.final_metrics.drc_violations == 0);
        CHECK(report.final_metrics.connections_routed == 2);
        const auto pcb = read_kicad_pcb(report.native_pcb_text);
        CHECK(pcb.segments_on_net("A_P").empty());
        CHECK(pcb.segments_on_net("A_N").empty());
        CHECK_FALSE(pcb.segments_on_net("B_P").empty());
    }
    check_same_for_each_run(b, {"A", "B"}, run_gap(b, {"A", "B"}));
}

TEST_CASE("The second try keeps the pairs that are already good", "[plan_contract][item363][second_try]") {
    // Pair A loses the gap. Pair B gets it, so pair C cannot have it. Pair D is good from the start.
    auto pads = through_gap("A", 0, 5);
    append(pads, through_gap("B", 2, 14));
    append(pads, through_gap("C", 4, 17));
    append(pads, {{"UD", 6, 18, 2}, {"UD", 7, 18, 2.6}, {"JD", 6, 26, 2}, {"JD", 7, 26, 2.6}});
    pads.push_back({"TA", 0, 8, 2});
    const auto b = gap_board({"A", "B", "C", "D"}, pads, {{7, 1, 9, 3}});
    const auto report = run_gap(b, {"A", "B", "C", "D"});
    REQUIRE(report.validation_errors.empty());
    const auto& stage = report.stages.at(0);
    INFO(stage.error << stage.note);
    REQUIRE(stage.pairs.size() == 4);
    std::vector<bool> ok;
    for (const auto& pair : stage.pairs) ok.push_back(pair.ok);
    CHECK(ok == std::vector<bool>{false, true, false, true});
    CHECK_FALSE(stage.pairs[2].reason.empty());
    CHECK_THAT(stage.note, ContainsSubstring("tried again=2"));
    CHECK(report.final_metrics.connections_routed == 4);
    CHECK(report.final_metrics.drc_violations == 0);
    check_same_for_each_run(b, {"A", "B", "C", "D"}, report);

    // Pair D has the same tracks as in a job without the other pairs.
    const auto alone = read_kicad_pcb(run_gap(b, {"D"}).native_pcb_text);
    const auto pcb = read_kicad_pcb(report.native_pcb_text);
    for (const char* net : {"D_P", "D_N"}) {
        const auto one = alone.segments_on_net(net), two = pcb.segments_on_net(net);
        REQUIRE(one.size() == two.size());
        REQUIRE_FALSE(one.empty());
        for (std::size_t i = 0; i < one.size(); ++i) {
            CHECK(norm(one[i]->start_um - two[i]->start_um) < 0.01);
            CHECK(norm(one[i]->end_um - two[i]->end_um) < 0.01);
        }
    }
}

TEST_CASE("A removed pair gets a second try when a different pair is removed also", "[plan_contract][item363][second_try]") {
    // Pair A is on the left, but its pad TA-1 is on the right. Pair B takes the gap, and its own pad TB-1 is closed.
    std::vector<GapPad> pads = {{"UA", 0, 3, 4}, {"UA", 1, 3, 4.6}, {"JA", 0, 11, 4}, {"JA", 1, 11, 4.6}, {"TA", 0, 20, 4}};
    append(pads, through_gap("B", 2, 9.7));
    pads.push_back({"TB", 2, 8, 18});
    const auto b = gap_board({"A", "B"}, pads, {{7, 17, 9, 19}}, true);
    const auto report = run_gap(b, {"A", "B"});
    REQUIRE(report.validation_errors.empty());
    const auto& stage = report.stages.at(0);
    INFO(stage.error << stage.note);
    REQUIRE(stage.pairs.size() == 2);
    CHECK(stage.pairs[0].ok);
    CHECK_FALSE(stage.pairs[1].ok);
    // Pair A has the gap now, so the second try of pair B finds no route.
    CHECK_THAT(stage.pairs[1].reason, ContainsSubstring("no legal coupled route"));
    CHECK_THAT(stage.note, ContainsSubstring("tried again=2"));
    CHECK(report.final_metrics.connections_routed == 3);
    CHECK(report.final_metrics.drc_violations == 0);
    check_same_for_each_run(b, {"A", "B"}, report);
}

TEST_CASE("The report has each violation of a pair one time after a second try", "[plan_contract][item363][second_try]") {
    // Only the board of the job has the keepout in the path of pair A, so each route of pair A has a violation.
    std::vector<GapPad> pads = {{"UA", 0, 3, 4}, {"UA", 1, 3, 4.6}, {"JA", 0, 11, 4}, {"JA", 1, 11, 4.6}};
    append(pads, through_gap("B", 2, 9.7));
    append(pads, {{"UC", 4, 18, 2}, {"UC", 5, 18, 2.6}, {"JC", 4, 26, 2}, {"JC", 5, 26, 2.6}});
    pads.push_back({"TB", 2, 8, 18});
    auto b = gap_board({"A", "B", "C"}, pads, {{7, 17, 9, 19}});
    for (const int layer : {0, 1}) {
        Keepout ko;
        ko.layer = layer;
        ko.source = Keepout::Source::RuleArea;
        ko.shape = Shape::polygon({{6000, 0}, {8000, 0}, {8000, -8000}, {6000, -8000}});
        b.board.keepouts.push_back(ko);
    }
    const auto report = run_gap(b, {"A", "B", "C"});
    REQUIRE(report.validation_errors.empty());
    const auto& stage = report.stages.at(0);
    INFO(stage.error << stage.note);
    REQUIRE(stage.pairs.size() == 3);
    CHECK_FALSE(stage.pairs[0].ok);
    CHECK_FALSE(stage.pairs[1].ok);
    CHECK(stage.pairs[2].ok);
    CHECK_THAT(stage.note, ContainsSubstring("tried again=2"));
    REQUIRE_FALSE(stage.violations.empty());
    for (std::size_t i = 0; i < stage.violations.size(); ++i)
        for (std::size_t j = 0; j < i; ++j) {
            const auto &v = stage.violations[i], &w = stage.violations[j];
            CHECK_FALSE((v.type == w.type && v.net == w.net && v.other == w.other && v.layer == w.layer && norm(v.where - w.where) < 0.01));
        }
}

TEST_CASE("A pair stage does not do a second try that cannot help", "[plan_contract][item363][second_try]") {
    SECTION("no pair was removed") {
        auto pads = through_gap("A", 0, 5);
        append(pads, through_gap("B", 2, 14));
        const auto report = run_gap(gap_board({"A", "B"}, pads), {"A", "B"});
        const auto& stage = report.stages.at(0);
        REQUIRE(stage.pairs.size() == 2);
        CHECK(stage.pairs[0].ok);
        CHECK_FALSE(stage.pairs[1].ok);
        CHECK_THAT(stage.note, !ContainsSubstring("tried again"));
    }
    SECTION("only one pair was removed, and the others are good") {
        auto pads = through_gap("A", 0, 5);
        append(pads, {{"UB", 2, 18, 14}, {"UB", 3, 18, 14.6}, {"JB", 2, 26, 14}, {"JB", 3, 26, 14.6}});
        pads.push_back({"TA", 0, 8, 2});
        const auto report = run_gap(gap_board({"A", "B"}, pads, {{7, 1, 9, 3}}), {"A", "B"});
        const auto& stage = report.stages.at(0);
        REQUIRE(stage.pairs.size() == 2);
        CHECK_FALSE(stage.pairs[0].ok);
        CHECK(stage.pairs[1].ok);
        CHECK_THAT(stage.note, !ContainsSubstring("tried again"));
    }
    SECTION("each pair fails its second try") {
        auto pads = through_gap("A", 0, 5);
        append(pads, through_gap("B", 2, 14));
        pads.push_back({"TA", 0, 8, 2});
        pads.push_back({"TB", 2, 8, 18});
        const auto b = gap_board({"A", "B"}, pads, {{7, 1, 9, 3}, {7, 17, 9, 19}});
        const auto report = run_gap(b, {"A", "B"});
        const auto& stage = report.stages.at(0);
        CHECK(stage.rolled_back);
        REQUIRE(stage.pairs.size() == 2);
        // Pair B has the cause of its last try, not the cause of the gap.
        CHECK_THAT(stage.pairs[0].reason, ContainsSubstring("Incomplete native connection on A_P: pad TA-1"));
        CHECK_THAT(stage.pairs[1].reason, ContainsSubstring("Incomplete native connection on B_P: pad TB-1"));
        CHECK(report.native_pcb_text == b.pcb);
        CHECK(report.verdict == PlanVerdict::Incomplete);
    }
    SECTION("the time limit of the job ended") {
        auto pads = through_gap("A", 0, 5);
        append(pads, through_gap("B", 2, 14));
        pads.push_back({"TA", 0, 8, 2});
        const auto b = gap_board({"A", "B"}, pads, {{7, 1, 9, 3}});
        const auto report = run_gap(b, {"A", "B"}, 1, 1e-9);
        const auto& stage = report.stages.at(0);
        CHECK(stage.stopped_early);
        REQUIRE(stage.pairs.size() == 2);
        CHECK_FALSE(stage.pairs[1].ok);
        CHECK_THAT(stage.pairs[1].reason, ContainsSubstring("The time limit of the job stopped the second try."));
        CHECK(report.native_pcb_text == b.pcb);
        CHECK(run_gap(b, {"A", "B"}, 1, 1e6).native_pcb_text == run_gap(b, {"A", "B"}).native_pcb_text);
    }
}

TEST_CASE("A pair path stays the same after a write and a read", "[plan_contract][item363]") {
    RoutingPlan plan;
    DiffPairsStageParams params;
    params.pair_rules.push_back({"A", 200, 200, {}, 5.0, kProtectionPath});
    params.pair_rules.push_back({"B", 200, 200, {}, {}, {}});
    plan.stages = {{"pairs", PlanStageKind::DiffPairs, true, true, false, params}};
    const auto text = serialize_routing_plan_json(plan);
    const auto read = parse_routing_plan_json(text);
    REQUIRE(read.ok);
    CHECK(std::get<DiffPairsStageParams>(read.plan.stages.at(0).params) == params);

    for (const auto* bad : {R"([])", R"([["U1-1", "U1-2"]])", R"([["U1-1", "U1-2"], ["J1-1"]])", R"([["U1-1", "U1-2"], ["J1-1", ""]])",
                            R"([["U1-1", "U1-2"], ["U1-1", "J1-2"]])", R"("U1-1")"}) {
        INFO(bad);
        const auto result = parse_routing_plan_json(
            std::string(R"({"schema_version": 1, "stages": [{"stage": "diff_pairs", "params": {"pair_rules": [{"name": "A", "path": )") +
            bad + "}]}}]}");
        const bool refused = !result.ok || !validate_routing_plan(result.plan).empty();
        CHECK(refused);
    }
}

namespace {
// Four layers and a GND pour on In1.Cu. The DSN board gets its tracks and vias from the PCB text.
StagePairBoard job_board(const std::string& copper) {
    struct JobPad {
        const char* ref;
        const char* pin;
        int net;
        double x, y;
    };
    const std::vector<std::string> names = {"A_P", "A_N", "S", "K", "GND", "X"};
    const std::vector<JobPad> pads = {
        {"U1", "1", 0, 5, 5},   {"U1", "2", 1, 5, 5.6},  {"J1", "1", 0, 25, 5},  {"J1", "2", 1, 25, 5.6}, {"R1", "1", 2, 5, 10},
        {"R1", "2", 2, 25, 10}, {"R2", "1", 3, 5, 13},   {"R2", "2", 3, 25, 13}, {"C1", "1", 4, 8, 16},   {"C2", "1", 4, 22, 16},
        {"C3", "1", 4, 15, 17}, {"R3", "1", 5, 5, 18.5}, {"R3", "2", 5, 25, 18.5}};
    StagePairBoard out;
    out.gap_um["A"] = 200;
    out.board.layers = {{"F.Cu"}, {"In1.Cu"}, {"In2.Cu"}, {"B.Cu"}};
    out.board.vias.push_back({"Via[0-3]_600:300_um", 600, 300, 0, 3});
    std::ostringstream body;
    for (std::size_t i = 0; i < names.size(); ++i) {
        Net net;
        net.name = names[i];
        net.width = 200;
        net.clearance = 150;
        net.via = 0;
        out.board.nets.push_back(net);
        body << "(net " << i + 1 << " \"" << names[i] << "\")\n";
    }
    std::string_view part;
    for (const auto& pad : pads) {
        const Vec2 at{pad.x * 1000, -pad.y * 1000};
        const std::vector<Vec2> box = {{at.x - 100, at.y - 100}, {at.x + 100, at.y - 100},
                                       {at.x + 100, at.y + 100}, {at.x - 100, at.y + 100}};
        out.board.nets[pad.net].pads.push_back(static_cast<int>(out.board.pads.size()));
        out.board.pads.push_back({pad.ref, pad.pin, pad.net, at, {{0, Shape::polygon(box)}}});
        // The pads of one part are next to each other in the list.
        if (std::string_view(pad.ref) != part) {
            body << (part.empty() ? "" : ")\n") << "(footprint \"T\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"" << pad.ref
                 << "\" (at 0 0) (layer \"F.SilkS\"))";
            part = pad.ref;
        }
        body << " (pad \"" << pad.pin << "\" smd rect (at " << pad.x << " " << pad.y << ") (size 0.2 0.2) (layers \"F.Cu\") (net "
             << pad.net + 1 << " \"" << names[pad.net] << "\"))";
    }
    body << ")\n";
    out.board.planes.push_back({4, 1, {{500, -500}, {29500, -500}, {29500, -19500}, {500, -19500}}, {}});
    out.pcb = "(kicad_pcb (version 20260101) (generator \"test\") (layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" power) "
              "(6 \"In2.Cu\" signal) (2 \"B.Cu\" signal))\n" + body.str() + copper +
              "(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\")))\n";
    const auto pcb = read_kicad_pcb(out.pcb);
    const auto layers = pcb.copper_layer_names();
    auto add = [&](const KiCadSegment& s) {
        const int layer = static_cast<int>(std::find(layers.begin(), layers.end(), s.layer) - layers.begin());
        out.board.fixed_wires.push_back({out.board.net_index(s.net_name), layer, s.width_um,
                                         {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
    };
    for (const auto& s : pcb.segments) add(s);
    for (const auto& arc : pcb.arcs)
        for (const auto& s : arc.chords(true)) add(s);
    for (const auto& v : pcb.vias) {
        FixedVia via;
        via.net = out.board.net_index(v.net_name);
        via.padstack = 0;
        via.pos = {v.position_um.x, -v.position_um.y};
        out.board.fixed_vias.push_back(via);
    }
    return out;
}

// Net K has a track, a via, an arc and a second track on B.Cu, but R2-2 is open.
const std::string kKept =
    "(segment (start 5 13) (end 15 13) (width 0.25) (layer \"F.Cu\") (net 4) (uuid \"00000000-0000-0000-0000-000000000001\"))\n"
    "(via (at 15 13) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 4) (uuid \"00000000-0000-0000-0000-000000000002\"))\n"
    "(arc (start 15 13) (mid 16 14) (end 17 13) (width 0.25) (layer \"B.Cu\") (net 4) (uuid \"00000000-0000-0000-0000-000000000003\"))\n"
    "(segment (start 17 13) (end 20 13) (width 0.25) (layer \"B.Cu\") (net 4) (uuid \"00000000-0000-0000-0000-000000000004\"))\n";
const std::string kPairTracks =
    "(segment (start 5 5) (end 25 5) (width 0.2) (layer \"F.Cu\") (net 1) (uuid \"00000000-0000-0000-0000-000000000005\"))\n"
    "(segment (start 5 5.6) (end 25 5.6) (width 0.2) (layer \"F.Cu\") (net 2) (uuid \"00000000-0000-0000-0000-000000000006\"))\n";

PlanExecutionReport run_job(const StagePairBoard& b, std::vector<PlanStage> stages, const std::vector<std::string>& skip, int threads = 1,
                            std::vector<NetLayerRestriction> layers = {}) {
    const auto pcb = read_kicad_pcb(b.pcb);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    options.threads_override = threads;
    options.base_options.skip_nets = skip;
    options.base_options.net_layer_restrictions = std::move(layers);
    RoutingPlan plan;
    plan.stages = std::move(stages);
    plan.stages.push_back({"verify", PlanStageKind::Verify, true, true, false, VerifyStageParams{}});
    return RoutingPlanRunner(options).run(b.board, plan);
}

const PlanStage kPairStage{"pairs", PlanStageKind::DiffPairs, true, true, false, DiffPairsStageParams{}};
const PlanStage kRouteStage{"route", PlanStageKind::Route, true, true, false, RouteStageParams{}};
}  // namespace

TEST_CASE("One native job routes pairs, a plane net and other nets around kept copper", "[plan_contract][item364]") {
    const auto b = job_board(kKept);
    const auto report = run_job(b, {kPairStage, kRouteStage}, {"GND", "X"});
    for (const auto& e : report.validation_errors) INFO(e.format());
    REQUIRE(report.validation_errors.empty());
    for (const auto& stage : report.stages) {
        INFO(stage.id << ": " << stage.error << stage.rollback_reason);
        CHECK(stage.ok);
        CHECK_FALSE(stage.rolled_back);
    }
    // Only the DSN has the plane. The PCB has no zone to verify.
    CHECK(report.verdict == PlanVerdict::Incomplete);
    CHECK(report.final_metrics.drc_violations == 0);
    CHECK(report.final_metrics.connections == 6);
    CHECK(report.final_metrics.connections_routed == 4);
    CHECK(report.result.connections == 6);
    CHECK(report.result.connections_routed == 4);
    CHECK(report.result.nets_skipped == 2);
    CHECK(report.result.nets_to_route == 5);
    CHECK(report.result.nets_complete == 4);
    REQUIRE(report.result.pour_connections.size() == 1);
    CHECK(report.result.pour_connections.front().estimated == 2);
    CHECK(report.result.pour_connections.front().verified == 0);

    // The kept copper has the same bytes, in the same place.
    CHECK(report.native_pcb_text.find(kKept) == b.pcb.find(kKept));
    const auto pcb = read_kicad_pcb(report.native_pcb_text);
    CHECK(pcb.arcs.size() == 1);
    // Net X stays open. Net GND has vias to its pour and no track on the layer of the pour.
    CHECK(pcb.segments_on_net("X").empty());
    CHECK(pcb.vias_on_net("X").empty());
    CHECK(pcb.vias_on_net("GND").size() == 3);
    for (const auto* s : pcb.segments_on_net("GND")) CHECK(s->layer == "F.Cu");
    // The native board has the new copper only one time.
    std::size_t segments = 3;
    for (const auto& net : report.result.nets)
        for (const auto& w : net.wires) segments += w.pts.size() - 1;
    CHECK(pcb.segments.size() == segments - 1);

    const auto other = run_job(b, {kPairStage, kRouteStage}, {"X", "GND"}, 4);
    CHECK(other.native_pcb_text == report.native_pcb_text);
    CHECK(format_plan_report_json(other, false) == format_plan_report_json(report, false));
}

TEST_CASE("Only the open connections of a skipped net are not counted", "[plan_contract][item364]") {
    const auto b = job_board(kKept);
    SECTION("a net that is not skipped") {
        const auto report = run_job(b, {kPairStage}, {"X"});
        CHECK(report.verdict == PlanVerdict::Incomplete);
        CHECK(report.final_metrics.connections == 6);
        CHECK(report.final_metrics.connections_routed == 2);
        CHECK(report.result.nets_skipped == 1);
    }
    SECTION("a plane net without its vias") {
        const auto report = run_job(b, {kPairStage}, {"GND", "X"});
        CHECK(report.verdict == PlanVerdict::Incomplete);
        CHECK(report.final_metrics.connections == 6);
    }
    SECTION("a skipped net with a kept connection") {
        const auto closed = job_board(kKept + "(segment (start 5 18.5) (end 25 18.5) (width 0.2) (layer \"F.Cu\") (net 6))\n");
        const auto report = run_job(closed, {kPairStage}, {"X"});
        CHECK(report.final_metrics.connections == 7);
        CHECK(report.final_metrics.connections_routed == 3);
        CHECK(report.result.connections == 7);
    }
}

TEST_CASE("A failed pair stage does not change the count of skipped nets", "[plan_contract][item364]") {
    // The rule area stops the pair. The later route stage gives its own count of skipped nets.
    const auto b = job_board(kKept + "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"In1.Cu\" \"In2.Cu\" \"B.Cu\") (keepout (tracks not_allowed) "
                                     "(vias not_allowed)) (polygon (pts (xy 19 0) (xy 20 0) (xy 20 20) (xy 19 20))))\n");
    const auto report = run_job(b, {kPairStage, kRouteStage}, {"GND", "X"});
    REQUIRE(report.validation_errors.empty());
    REQUIRE(report.stages.size() == 3);
    CHECK_FALSE(report.stages[0].ok);
    CHECK(report.stages[1].ok);
    CHECK(report.result.nets_skipped == 2);
}

TEST_CASE("A native job names a pour that a rule area cuts", "[plan_contract][item364]") {
    const std::string pour = "(zone (net 5) (net_name \"GND\") (layer \"In1.Cu\") (polygon (pts (xy 0.5 0.5) (xy 29.5 0.5) (xy 29.5 19.5) (xy 0.5 19.5))))\n";
    auto area = [](const std::string& layers, const std::string& fill, double x) {
        std::ostringstream s;
        s << "(zone (net 0) (net_name \"\") (layers " << layers << ") (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour " << fill
          << ") (footprints allowed)) (polygon (pts (xy " << x << " 0) (xy " << x + 1 << " 0) (xy " << x + 1 << " 20) (xy " << x << " 20))))\n";
        return s.str();
    };
    auto notes = [&](const std::string& copper) {
        const auto report = run_job(job_board(kKept + copper), {kPairStage, kRouteStage}, {"GND", "X"});
        REQUIRE(report.validation_errors.empty());
        std::vector<std::string> out;
        for (const auto& note : report.result.notes)
            if (note.find("rule area") != std::string::npos) out.push_back(note);
        return out;
    };
    const std::vector<std::string> expected = {
        "A rule area without copper fill covers a part of the pour of net GND on In1.Cu. The outline estimate ignores this area."};
    CHECK(notes(pour + area("\"In1.Cu\"", "not_allowed", 11)) == expected);
    CHECK(notes(pour + area("\"*.Cu\"", "not_allowed", 11)) == expected);
    CHECK(notes(area("\"*.Cu\"", "not_allowed", 11) + area("\"In1.Cu\"", "not_allowed", 18) + pour) == expected);
    CHECK(notes(pour + "(footprint \"T\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"H1\" (at 0 0) (layer \"F.SilkS\"))\n" +
                area("\"In1.Cu\"", "not_allowed", 11) + ")\n") == expected);
    CHECK(notes(pour).empty());
    CHECK(notes(pour + area("\"In1.Cu\"", "allowed", 11)).empty());
    CHECK(notes(pour + area("\"F&B.Cu\"", "not_allowed", 11)).empty());
    CHECK(notes(pour + area("\"In1.Cu\"", "not_allowed", 40)).empty());
    // Tracks connect the net, so the fill has no effect on the count.
    CHECK(notes(pour + area("\"In1.Cu\"", "not_allowed", 11) +
                "(segment (start 8 16) (end 15 17) (width 0.2) (layer \"F.Cu\") (net 5))\n"
                "(segment (start 15 17) (end 22 16) (width 0.2) (layer \"F.Cu\") (net 5))\n").empty());
}

TEST_CASE("A pair with a kept arc on one of its nets routes", "[plan_contract][item364]") {
    const std::string arc = "(arc (start 25 5) (mid 26 4) (end 25 3) (width 0.2) (layer \"F.Cu\") (net 1) (uuid \"00000000-0000-0000-0000-000000000009\"))";
    const auto report = run_job(job_board(arc + "\n"), {kPairStage}, {});
    REQUIRE(report.validation_errors.empty());
    REQUIRE(report.stages.at(0).pairs.size() == 1);
    CHECK(report.stages[0].pairs[0].ok);
    CHECK_FALSE(report.stages[0].rolled_back);
    CHECK_THAT(report.native_pcb_text, Catch::Matchers::ContainsSubstring(arc));
}

TEST_CASE("Kept copper that connects a pair stays as it is", "[plan_contract][item364]") {
    const auto b = job_board(kPairTracks);
    auto stage = kPairStage;
    const auto report = run_job(b, {stage}, {"S", "K", "GND", "X"});
    REQUIRE(report.validation_errors.empty());
    INFO(report.stages.at(0).error);
    CHECK(report.stages.at(0).ok);
    CHECK_THAT(report.stages.at(0).note, ContainsSubstring("connected before=1"));
    REQUIRE(report.stages.at(0).pairs.size() == 1);
    CHECK(report.stages.at(0).pairs[0].ok);
    CHECK(read_kicad_pcb(report.native_pcb_text).segments.size() == 2);
    CHECK(report.result.nets.at(0).wires.empty());

    // The tuner must add length to a leg, but it cannot change the kept tracks.
    const auto uneven = job_board("(segment (start 5 5) (end 5 3) (width 0.2) (layer \"F.Cu\") (net 1))\n"
                                  "(segment (start 5 3) (end 25 3) (width 0.2) (layer \"F.Cu\") (net 1))\n"
                                  "(segment (start 25 3) (end 25 5) (width 0.2) (layer \"F.Cu\") (net 1))\n"
                                  "(segment (start 5 5.6) (end 25 5.6) (width 0.2) (layer \"F.Cu\") (net 2))\n");
    std::get<DiffPairsStageParams>(stage.params).skew_budget_mm = 0.5;
    const auto tuned = run_job(uneven, {stage}, {"S", "K", "GND", "X"});
    CHECK(tuned.stages.at(0).rolled_back);
    INFO(tuned.stages.at(0).pairs.at(0).reason);
    CHECK_THAT(tuned.stages.at(0).pairs.at(0).reason, ContainsSubstring("The skew tuner cannot change the input tracks of A_N"));
    CHECK(tuned.native_pcb_text == uneven.pcb);
}

TEST_CASE("A native stage cannot change kept copper", "[plan_contract][item364]") {
    const auto b = job_board(kKept);
    SECTION("a cleanup that removes dangling copper") {
        CleanupHygieneStageParams cleanup;
        cleanup.drop_dangling = true;
        const auto report = run_job(b, {kPairStage, kRouteStage, {"clean", PlanStageKind::CleanupHygiene, true, true, false, cleanup}}, {"GND", "X"});
        REQUIRE(report.validation_errors.empty());
        CHECK_THAT(report.native_pcb_text, ContainsSubstring(kKept));

        // Without a route, the end of the kept copper is open.
        const auto open = run_job(b, {kPairStage, {"clean", PlanStageKind::CleanupHygiene, true, true, false, cleanup}}, {"GND", "X"});
        CHECK(open.stages.at(1).rolled_back);
        CHECK_THAT(open.stages.at(1).rollback_reason, ContainsSubstring("cannot remove or widen input tracks or vias"));
        CHECK_THAT(open.native_pcb_text, ContainsSubstring(kKept));
        CHECK(std::count(open.result.fixed_wire_removed.begin(), open.result.fixed_wire_removed.end(), 1) == 0);
    }
    SECTION("a length match of kept tracks") {
        LengthMatchStageParams match;
        PlanLengthMatchGroupSpec group;
        group.name = "g";
        group.net_patterns = {"A_P", "S"};
        group.target_mm = 24.0;
        group.tolerance_mm = 0.2;
        match.groups.push_back(group);
        const auto kept = job_board(kPairTracks + "(segment (start 5 10) (end 25 10) (width 0.2) (layer \"F.Cu\") (net 3))\n");
        const auto report = run_job(kept, {{"match", PlanStageKind::LengthMatch, true, true, false, match}}, {"K", "GND", "X"});
        REQUIRE(report.validation_errors.empty());
        CHECK(report.stages.at(0).rolled_back);
        CHECK_THAT(report.stages.at(0).rollback_reason, ContainsSubstring("cannot change the input tracks of"));
        CHECK(report.native_pcb_text == kept.pcb);
    }
}

TEST_CASE("The PCB and the DSN of a native job have the same copper", "[plan_contract][item364]") {
    const auto b = job_board(kKept);
    auto difference = [&](auto&& change) {
        auto other = b;
        change(other.board);
        const auto report = run_job(other, {kPairStage}, {});
        CHECK(report.stages_executed == 0);
        return report.validation_errors.empty() ? std::string{} : report.validation_errors.front().message;
    };
    CHECK_THAT(difference([](Board& d) { d.fixed_wires.erase(d.fixed_wires.begin()); }), Catch::Matchers::StartsWith("Only the PCB has a track of net K on F.Cu"));
    CHECK_THAT(difference([](Board& d) { d.fixed_wires.pop_back(); }), Catch::Matchers::StartsWith("Only the PCB has a track of net K on B.Cu"));
    CHECK_THAT(difference([](Board& d) { d.fixed_wires[0].pts[1].x += 500; }), Catch::Matchers::StartsWith("Only the DSN has a track of net K on F.Cu"));
    CHECK_THAT(difference([](Board& d) { d.fixed_wires[0].layer = 2; }), Catch::Matchers::StartsWith("Only the PCB has a track"));
    CHECK_THAT(difference([](Board& d) { d.fixed_vias.clear(); }), Catch::Matchers::StartsWith("Only the PCB has a via of net K"));
    CHECK_THAT(difference([](Board& d) { d.fixed_vias.push_back(d.fixed_vias[0]); }), Catch::Matchers::StartsWith("Only the DSN has a via of net K"));
    CHECK_THAT(difference([](Board& d) { d.fixed_vias[0].pos.y += 20; }), Catch::Matchers::StartsWith("Only the PCB has a via of net K"));

    using Catch::Matchers::StartsWith;
    for (const double width : {150.0, 240.0, 260.0, 400.0}) {
        INFO(width);
        CHECK_THAT(difference([&](Board& d) { d.fixed_wires[0].width = width; }),
                   StartsWith("The PCB and the DSN have different widths for a track of net K on F.Cu"));
    }
    // Size, drill, last layer.
    for (const ViaPadstack& other : {ViaPadstack{"v", 500, 300, 0, 3}, ViaPadstack{"v", 600, 250, 0, 3}, ViaPadstack{"v", 600, 300, 0, 1}}) {
        INFO(other.diameter << " " << other.drill << " " << other.bot);
        CHECK_THAT(difference([&](Board& d) {
            d.vias.push_back(other);
            d.fixed_vias[0].padstack = 1;
        }), StartsWith("The PCB and the DSN have a different size, drill or layer span for a via of net K"));
    }
    // The DSN can have rounded widths and a via without a drill.
    auto rounded = b;
    rounded.board.fixed_wires[0].width += 0.4;
    rounded.board.vias.push_back({"no drill", 600, 0, 0, 3});
    rounded.board.fixed_vias[0].padstack = 1;
    CHECK(run_job(rounded, {kPairStage}, {}).validation_errors.empty());
}

TEST_CASE("The copper check of a native job compares the full length of a track", "[plan_contract][item364]") {
    using Catch::Matchers::StartsWith;
    auto track = [](double from, double to, double width = 0.25) {
        std::ostringstream s;
        s << "(segment (start " << from << " 13) (end " << to << " 13) (width " << width << ") (layer \"F.Cu\") (net 4))\n";
        return s.str();
    };
    // The board file has the first copper, and the DSN has the second copper.
    auto check = [](const std::string& pcb, const std::string& dsn) {
        auto b = job_board(pcb);
        b.board = job_board(dsn).board;
        const auto report = run_job(b, {kPairStage}, {});
        return report.validation_errors.empty() ? std::string{} : report.validation_errors.front().message;
    };
    const std::string whole = track(5, 15);
    SECTION("a gap") {
        // Between two of the points start, middle and end, near one end, and a small gap.
        for (const auto& gap : {track(5, 7.8) + track(9.2, 15), track(5, 14.4) + track(14.6, 15), track(5, 5.2) + track(5.4, 15),
                                track(5, 8) + track(8.025, 15), track(5, 7) + track(8, 12) + track(13, 15)}) {
            INFO(gap);
            CHECK_THAT(check(gap, whole), StartsWith("Only the DSN has a track of net K on F.Cu"));
            CHECK_THAT(check(whole, gap), StartsWith("Only the PCB has a track of net K on F.Cu"));
        }
        // A track of the same net that goes across the gap does not close it.
        const std::string across = "(segment (start 8.5 12) (end 8.5 14) (width 0.25) (layer \"F.Cu\") (net 4))\n";
        CHECK_THAT(check(track(5, 7.8) + track(9.2, 15) + across, whole + across), StartsWith("Only the DSN has a track of net K on F.Cu"));
        CHECK_THAT(check(whole + across, track(5, 7.8) + track(9.2, 15) + across), StartsWith("Only the PCB has a track of net K on F.Cu"));
    }
    SECTION("the tolerance cannot close a gap wider than the track") {
        const auto thin = track(5, 15, 0.015);
        const auto open = track(5, 8, 0.015) + track(8.019, 15, 0.015);
        CHECK_THAT(check(thin, open), StartsWith("Only the PCB has a track"));
        CHECK_THAT(check(open, thin), StartsWith("Only the DSN has a track"));
        CHECK(check(thin, track(5, 8, 0.015) + track(8.015, 15, 0.015)).empty());
    }
    SECTION("an extra parallel track on either side is different copper") {
        for (const auto y : {"12.9", "13.1"}) {
            const auto extra = whole + "(segment (start 6 " + y + ") (end 12 " + y +
                               ") (width 0.25) (layer \"F.Cu\") (net 4))\n";
            CHECK_THAT(check(extra, whole), StartsWith("Only the PCB has a track"));
            CHECK_THAT(check(whole, extra), StartsWith("Only the DSN has a track"));
        }
    }
    SECTION("the longest piece still covers later pieces in reverse order") {
        std::string split;
        for (int i = 999; i >= 0; --i) split += track(5 + i * 0.01, 5 + (i + 1) * 0.01);
        CHECK(check(whole + split, split).empty());
        CHECK_THAT(check(split + track(16, 17), whole), StartsWith("Only the PCB has a track"));
    }
    SECTION("other division points") {
        const std::vector<std::string> same = {whole, track(5, 8) + track(8, 11) + track(11, 15), track(15, 9) + track(5, 9),
                                               track(5, 9) + track(8, 15), whole + track(7, 9), whole + whole, whole + track(6, 6)};
        for (const auto& pcb : same)
            for (const auto& dsn : same) {
                INFO(pcb << dsn);
                CHECK(check(pcb, dsn).empty());
            }
    }
    SECTION("a different width on a part of the length") {
        for (const auto& other : {track(5, 8) + track(8, 9, 0.4) + track(9, 15), track(5, 8) + track(8, 9, 0.15) + track(9, 15),
                                  whole + track(8, 9, 0.4), track(5, 14.8) + track(14.8, 15, 0.4)}) {
            INFO(other);
            CHECK_THAT(check(other, whole), StartsWith("The PCB and the DSN have different widths for a track of net K on F.Cu"));
            CHECK_THAT(check(whole, other), StartsWith("The PCB and the DSN have different widths for a track of net K on F.Cu"));
        }
        // A narrow track below a wide one does not change the copper.
        const std::string wide = track(8, 9, 0.4), parts = track(5, 8) + wide + track(9, 15);
        CHECK(check(whole + wide, parts).empty());
        CHECK(check(parts, whole + wide).empty());
    }
    SECTION("an arc") {
        // A half circle with a radius of 1 mm. A different tool can use other chords.
        auto b = job_board("(arc (start 15 13) (mid 16 14) (end 17 13) (width 0.25) (layer \"B.Cu\") (net 4))\n");
        auto chords = [](int count) {
            std::vector<Vec2> pts;
            for (int i = 0; i <= count; ++i) {
                const double angle = 3.14159265358979 * i / count;
                pts.push_back({16000 - 1000 * std::cos(angle), -13000 - 1000 * std::sin(angle)});
            }
            return pts;
        };
        const FixedWire part{b.board.net_index("K"), 3, 250, {}};
        for (const int count : {13, 16, 37, 100}) {
            INFO(count);
            b.board.fixed_wires = {part};
            b.board.fixed_wires[0].pts = chords(count);
            CHECK(run_job(b, {kPairStage}, {}).validation_errors.empty());
            // Without one chord there is a gap.
            auto pts = chords(count);
            b.board.fixed_wires = {part, part};
            b.board.fixed_wires[0].pts.assign(pts.begin(), pts.begin() + 6);
            b.board.fixed_wires[1].pts.assign(pts.begin() + 6, pts.end());
            const auto report = run_job(b, {kPairStage}, {});
            REQUIRE(report.validation_errors.size() == 1);
            CHECK_THAT(report.validation_errors[0].message, StartsWith("Only the PCB has a track of net K on B.Cu"));
        }
    }
}

TEST_CASE("The position tolerance of the copper check is not larger than the clearance margin", "[plan_contract][item364]") {
    const auto b = job_board(kKept);
    const auto pcb = read_kicad_pcb(b.pcb);
    // The track is horizontal, so a move in x is along it and a move in y is across it.
    const bool along = GENERATE(false, true);
    INFO("along the track: " << along);
    auto accepted = [&](double moved_um, double margin_um) {
        auto board = b.board;
        for (auto& p : board.fixed_wires[0].pts) (along ? p.x : p.y) += moved_um;
        const NativePlanInputs inputs{pcb, {}, {}, {}};
        RoutingPlan plan;
        plan.stages = {kPairStage};
        std::vector<PlanValidationError> errors;
        validate_native_plan(board, plan, inputs, margin_um, errors);
        return errors.empty();
    };
    CHECK(accepted(9.9, 10));
    CHECK_FALSE(accepted(10.1, 50));
    CHECK(accepted(4.9, 5));
    CHECK_FALSE(accepted(5.1, 5));
    CHECK_FALSE(accepted(9.9, 0));
    CHECK(accepted(0.9, 0));  // The DSN rounds positions.
}

TEST_CASE("The native job uses its own clearance margin for kept copper", "[plan_contract][item364]") {
    auto b = job_board(kKept);
    for (auto& p : b.board.fixed_wires[0].pts) p.y += 6;
    const auto pcb = read_kicad_pcb(b.pcb);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    options.base_options.clearance_margin_um = 5;
    RoutingPlan plan;
    plan.stages = {kPairStage};
    const auto report = RoutingPlanRunner(options).run(b.board, plan);
    REQUIRE_FALSE(report.validation_errors.empty());
    CHECK_THAT(report.validation_errors.front().message, Catch::Matchers::StartsWith("Only the PCB has a track"));
    CHECK(report.stages_executed == 0);
}

TEST_CASE("The copper check accepts each division of a track and finds each gap", "[plan_contract][item364]") {
    // Only the numbers of the engine, because the distributions of the libraries are different.
    std::mt19937 engine(364);
    auto random = [&](double low, double high) { return low + (high - low) * (engine() / 4294967296.0); };
    auto b = job_board({});
    const int net = b.board.net_index("K");
    for (int run = 0; run < 200; ++run) {
        const Vec2 from{random(1000, 29000), random(1000, 19000)}, to{random(1000, 29000), random(1000, 19000)};
        const double len = norm(to - from);
        if (len < 500) continue;
        INFO(run << ": " << from.x << " " << from.y << " " << to.x << " " << to.y);
        std::ostringstream text;
        text << std::setprecision(12) << "(segment (start " << from.x / 1000 << " " << from.y / 1000 << ") (end " << to.x / 1000 << " "
             << to.y / 1000 << ") (width 0.25) (layer \"F.Cu\") (net 4))\n";
        const auto pcb = job_board(text.str()).pcb;
        // Divide the DSN track at random points. Some pieces overlap, and some have the other direction.
        std::vector<double> cuts = {0, 1};
        for (int i = run % 5; i > 0; --i) cuts.push_back(random(0, 1));
        std::sort(cuts.begin(), cuts.end());
        auto at = [&](double f) { return Vec2{from.x + (to.x - from.x) * f, -(from.y + (to.y - from.y) * f)}; };
        auto job = [&](double gap_from, double gap_to) {
            auto other = b;
            other.pcb = pcb;
            for (std::size_t i = 1; i < cuts.size(); ++i) {
                const double start = std::max(0.0, cuts[i - 1] - (i % 2 ? 0 : 0.01)), end = cuts[i];
                for (const auto& [f, g] : {std::pair{start, std::min(end, gap_from)}, std::pair{std::max(start, gap_to), end}}) {
                    if (f >= g) continue;
                    std::vector<Vec2> pts = {at(f), at(g)};
                    if (i % 3 == 0) std::reverse(pts.begin(), pts.end());
                    other.board.fixed_wires.push_back({net, 0, 250, pts});
                }
            }
            // Only the plan check. A route of the pair would take most of the time.
            const auto native = read_kicad_pcb(other.pcb);
            const NativePlanInputs inputs{native, {}, {}, {}};
            RoutingPlan plan;
            plan.stages = {kPairStage};
            std::vector<PlanValidationError> errors;
            validate_native_plan(other.board, plan, inputs, 10, errors);
            return errors.empty();
        };
        CHECK(job(2, 2));
        // The caps of the two sides use 10 um each, so the check finds a gap above 20 um.
        const double gap = random(21, 100) / len, start = random(0, 1 - gap);
        CHECK_FALSE(job(start, start + gap));
    }
}

TEST_CASE("A native job refuses copper without a net that the DSN does not have", "[plan_contract][item364]") {
    // KiCad does not write a track or a via without a net to the DSN.
    const std::string track = "(segment (start 12 8) (end 18 8) (width 0.25) (layer \"F.Cu\") (net 0))\n";
    const std::string arc = "(arc (start 12 8) (mid 14 7) (end 16 8) (width 0.25) (layer \"B.Cu\") (net 0))\n";
    const std::string via = "(via (at 15 8) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 0))\n";
    for (const auto& [copper, what] : {std::pair{track, "a track without a net on F.Cu"}, std::pair{arc, "a track without a net on B.Cu"},
                                       std::pair{via, "a via without a net"}}) {
        INFO(what);
        auto b = job_board(copper);
        CHECK(run_job(b, {kPairStage}, {}).validation_errors.empty());
        std::erase_if(b.board.fixed_wires, [](const FixedWire& w) { return w.net < 0; });
        std::erase_if(b.board.fixed_vias, [](const FixedVia& v) { return v.net < 0; });
        const auto report = run_job(b, {kPairStage}, {});
        REQUIRE(report.validation_errors.size() == 1);
        CHECK_THAT(report.validation_errors[0].message, Catch::Matchers::StartsWith(std::string("Only the PCB has ") + what));
        CHECK(report.stages_executed == 0);
    }
}

TEST_CASE("A damaged track arc does not stop a native job", "[plan_contract][item364]") {
    struct Damaged {
        const char* name;
        Vec2 start, mid, end;  // millimetres
    };
    const auto arc = GENERATE(Damaged{"no length", {5, 13}, {5, 13}, {5, 13}}, Damaged{"two equal ends", {5, 13}, {6, 13}, {5, 13}},
                              Damaged{"middle at the start", {5, 13}, {5, 13}, {15, 13}}, Damaged{"straight", {5, 13}, {10, 13}, {15, 13}},
                              Damaged{"almost straight", {5, 13}, {10, 13.000001}, {15, 13}},
                              Damaged{"middle after the end", {5, 13}, {20, 13.000001}, {15, 13}});
    INFO(arc.name);
    std::ostringstream text;
    text << std::setprecision(12) << "(arc (start " << arc.start.x << " " << arc.start.y << ") (mid " << arc.mid.x << " " << arc.mid.y
         << ") (end " << arc.end.x << " " << arc.end.y << ") (width 0.25) (layer \"F.Cu\") (net 4))\n";
    auto b = job_board(text.str());
    const std::vector<Vec2> line = {{arc.start.x * 1000, -arc.start.y * 1000}, {arc.end.x * 1000, -arc.end.y * 1000}};
    b.board.fixed_wires = {{b.board.net_index("K"), 0, 250, line}};
    restore_track_arcs(b.board, read_kicad_pcb(b.pcb));
    REQUIRE(b.board.fixed_wires.size() == 1);
    const auto& pts = b.board.fixed_wires[0].pts;
    REQUIRE(pts.size() >= 2);
    CHECK(norm(pts.front() - line.front()) == 0);
    CHECK(norm(pts.back() - line.back()) == 0);
    for (const auto& p : pts) CHECK((std::isfinite(p.x) && std::isfinite(p.y)));
    const auto report = run_job(b, {kPairStage}, {"S", "K", "GND", "X"});
    if (std::string_view(arc.name) == "middle after the end") {
        // KiCad reads a circle that is much larger than the board.
        REQUIRE(report.validation_errors.size() == 1);
        CHECK_THAT(report.validation_errors[0].message, ContainsSubstring("arc of net K on F.Cu"));
    } else {
        REQUIRE(report.validation_errors.empty());
        CHECK(report.stages.at(0).ok);
        CHECK_THAT(report.native_pcb_text, ContainsSubstring(text.str()));
    }
}

TEST_CASE("A native job names the open skipped nets", "[plan_contract][item364]") {
    const auto notes = [](const PlanExecutionReport& report) {
        std::vector<std::string> out;
        for (const auto& note : report.result.notes)
            if (note.find("kipped net") != std::string::npos) out.push_back(note);
        return out;
    };
    const auto report = run_job(job_board(kKept), {kPairStage, kRouteStage}, {"X", "GND", "X"});
    // The PCB has no fill for GND. Only X can stay open.
    CHECK(report.verdict == PlanVerdict::Incomplete);
    CHECK(report.final_metrics.unrouted_connections == 2);
    CHECK_FALSE(report.result.nets.at(4).complete());
    CHECK(notes(report) == std::vector<std::string>{"Skipped net X has 1 open connection. The connection counts do not include it."});
    const auto closed = job_board(kKept + "(segment (start 5 18.5) (end 25 18.5) (width 0.2) (layer \"F.Cu\") (net 6))\n");
    CHECK(notes(run_job(closed, {kPairStage, kRouteStage}, {"X", "GND"})).empty());
}

TEST_CASE("A plan without native stages names an open skipped net", "[plan_contract][item387]") {
    BoardSpec s;
    s.comps = {{"TP1", "A1", 2000, 2000}, {"TP1", "A2", 18000, 2000}, {"TP1", "G1", 2000, 8000}, {"TP1", "G2", 18000, 8000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"G", {"G1-1", "G2-1"}}};
    const Board board = read_dsn(make_dsn(s));
    RoutingPlanRunnerOptions options;
    options.base_options.skip_nets = {"G", "G"};
    RoutingPlan plan;
    SECTION("the router leaves the net open") {
        plan.stages = {kRouteStage};
        const auto report = RoutingPlanRunner(options).run(board, plan);
        CHECK(report.verdict == PlanVerdict::CompleteClean);
        CHECK(report.final_metrics.connections == 1);
        CHECK(report.final_metrics.unrouted_connections == 0);
        CHECK(report.result.connections == 1);
        CHECK(report.result.nets_to_route == 1);
        CHECK(report.result.nets_complete == 1);
        CHECK(report.result.nets_skipped == 1);
        const auto open = detail::skipped_net_counts(board, options.base_options, report.result);
        REQUIRE(open.size() == 1);
        CHECK(open[0].open == 1);
        CHECK(std::count(report.result.notes.begin(), report.result.notes.end(), open[0].note) == 1);
    }
    SECTION("a net with a generated plane must connect") {
        RouteResult result;
        result.nets.resize(board.nets.size());
        PlannedPlaneZone zone;
        zone.net = board.net_index("G");
        result.power_planes.zones.push_back(zone);
        auto counts = detail::skipped_net_counts(board, options.base_options, result);
        REQUIRE(counts.size() == 1);
        CHECK(counts[0].must_connect);
        CHECK(counts[0].open == 1);
        CHECK(counts[0].note.empty());
        detail::count_skipped_nets(board, options.base_options, result);
        CHECK(result.connections == 1);
        CHECK(result.connections_routed == 0);
        CHECK(result.nets_to_route == 1);
        CHECK(result.nets_complete == 0);
        CHECK(result.notes.empty());
        CHECK(compute_stage_metrics(board, result, options.base_options, nullptr, {"G"}).unrouted_connections == 2);
        result.power_planes.zones.clear();
        counts = detail::skipped_net_counts(board, options.base_options, result);
        REQUIRE(counts.size() == 1);
        CHECK_FALSE(counts[0].must_connect);
        CHECK_FALSE(counts[0].note.empty());
        detail::count_skipped_nets(board, options.base_options, result);
        CHECK(result.connections == 0);
        CHECK(result.nets_to_route == 0);
        CHECK(result.notes == std::vector<std::string>{counts[0].note});
        CHECK(compute_stage_metrics(board, result, options.base_options, nullptr, {"G"}).unrouted_connections == 1);
    }
}

TEST_CASE("Only the copper of the final refill can verify a skipped pour", "[routing_plan][item396]") {
    BoardSpec spec;
    spec.comps = {{"TP1", "G1", 2000, 7000}, {"TP1", "G2", 10000, 7000}, {"TP1", "G3", 18000, 7000}};
    spec.nets = {{"G", {"G1-1", "G2-1", "G3-1"}}};
    spec.extra_structure = "    (plane G (polygon B.Cu 0  500 5000 19000 5000 19000 9500 500 9500))\n";
    auto board = read_dsn(make_dsn(spec));
    RouterOptions options;
    options.skip_nets = {"G", "G"};
    RouteResult result;
    result.nets.resize(1);
    detail::PourCheck check;
    const auto polygon = [](int left, int right) {
        const auto x = std::to_string(left);
        const auto y = std::to_string(right);
        return "(filled_polygon (layer \"B.Cu\") (pts (xy " + x + " -5) (xy " + y + " -5) (xy " +
               y + " -9) (xy " + x + " -9)))";
    };
    int expected = 2;
    int estimate = 2;
    auto fill = polygon(1, 19);
    SECTION("Two pads have a connection") {
        fill = polygon(1, 12);
        expected = 1;
    }
    SECTION("A cutout divides the fill") {
        fill = polygon(1, 12) + polygon(14, 19);
        expected = 1;
    }
    SECTION("The estimate misses a connection") {
        board.planes[0].outline[1].x = board.planes[0].outline[2].x = 12000;
        estimate = 1;
    }
    SECTION("The refill has no copper") {
        fill.clear();
        expected = 0;
    }
    SECTION("KiCad reports two opens") {
        check.opens["G"] = 2;
        expected = 0;
    }
    SECTION("The complete fill connects all three pads") {}
    check.pcb_text = "(kicad_pcb (version 20260206) (generator \"pcbnew\") (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))"
                     "(zone (net \"G\") (layer \"B.Cu\") (polygon (pts (xy 1 -5) (xy 19 -5) (xy 19 -9) (xy 1 -9)))" + fill + "))";
    detail::count_skipped_nets(board, options, result, &check);
    REQUIRE(result.pour_connections.size() == 1);
    CHECK(result.pour_connections[0].estimated == estimate);
    CHECK(result.pour_connections[0].verified == expected);
    CHECK(result.connections_existing == expected);
    CHECK(result.connections_routed == expected);
    CHECK(result.nets_complete == (expected == 2 ? 1 : 0));
    // A later edit invalidates the check. Retain the estimate only.
    detail::count_skipped_nets(board, options, result);
    CHECK(result.connections_routed == 0);
    CHECK(result.nets_complete == 0);
    CHECK_FALSE(result.pour_connections[0].refill_checked);
}

TEST_CASE("A skipped net with a pour in two parts is incomplete", "[plan_contract][item364]") {
    auto b = job_board(kKept);
    SECTION("two outlines") {
        b.board.planes = {{4, 1, {{500, -500}, {11500, -500}, {11500, -19500}, {500, -19500}}, {}},
                          {4, 1, {{12500, -500}, {29500, -500}, {29500, -19500}, {12500, -19500}}, {}}};
    }
    SECTION("a kept track that divides the pour") {
        b = job_board(kKept + "(segment (start 11 0.6) (end 11 19.4) (width 0.25) (layer \"In1.Cu\") (net 4))\n");
    }
    const auto report = run_job(b, {kPairStage, kRouteStage}, {"GND", "X"});
    REQUIRE(report.validation_errors.empty());
    CHECK(report.verdict == PlanVerdict::Incomplete);
    CHECK(report.final_metrics.connections == 6);
    CHECK(report.final_metrics.connections_routed == 4);
    REQUIRE(report.result.pour_connections.size() == 1);
    CHECK(report.result.pour_connections.front().estimated == 1);
    CHECK_FALSE(report.result.nets.at(4).complete());
}

TEST_CASE("A straight track with the ends of an arc stays", "[plan_contract][item384]") {
    const std::string straight = "(segment (start 17 13) (end 15 13) (width 0.25) (layer \"B.Cu\") (net 4))\n";
    const auto pcb = read_kicad_pcb(job_board(kKept + straight).pcb);
    auto board = job_board(kKept).board;
    const int net = board.net_index("K");
    const FixedWire line{net, 3, 250, {{15000, -13000}, {17000, -13000}}};
    std::erase_if(board.fixed_wires, [](const FixedWire& w) { return w.layer == 3; });
    const auto lines = [&] {
        return std::count_if(board.fixed_wires.begin(), board.fixed_wires.end(), [](const FixedWire& w) { return w.layer == 3 && w.pts.size() == 2; });
    };
    SECTION("the DSN has one line for the arc and one for the track") {
        board.fixed_wires.push_back(line);
        board.fixed_wires.push_back(line);
        CHECK(restore_track_arcs(board, pcb).empty());
        CHECK(lines() == 1);
        CHECK(restore_track_arcs(board, pcb).empty());  // A second call changes nothing.
        CHECK(lines() == 1);
    }
    SECTION("the straight track is wider and comes first in the DSN") {
        auto mixed = pcb;
        for (auto& track : mixed.segments)
            if (track.layer == "B.Cu") track.width_um = 500;
        auto wide = line;
        wide.width = 500;
        board.fixed_wires.push_back(wide);
        board.fixed_wires.push_back(line);
        CHECK(restore_track_arcs(board, mixed).empty());
        REQUIRE(lines() == 1);
        CHECK(board.fixed_wires[board.fixed_wires.size() - 2].pts.size() == 2);
        CHECK(board.fixed_wires.back().pts.size() > 2);
    }
    SECTION("the DSN has the chords of the arc and one line for the track") {
        board.fixed_wires.push_back(line);
        CHECK(restore_track_arcs(board, pcb).empty());
        CHECK(lines() == 1);
    }
}

TEST_CASE("An arc replaces only a line with its net, layer and width", "[plan_contract][item384]") {
    auto pcb = read_kicad_pcb(job_board(kKept).pcb);
    auto board = job_board(kKept).board;
    REQUIRE(pcb.arcs.size() == 1);
    pcb.segments.clear();
    const FixedWire line{board.net_index("K"), 3, 250, {{15000, -13000}, {17000, -13000}}};
    auto other = line;
    const auto check = [&](bool other_stays) {
        board.fixed_wires = {other, line};
        CHECK(restore_track_arcs(board, pcb).empty());
        CHECK((board.fixed_wires[0].pts.size() == 2) == other_stays);
        CHECK((board.fixed_wires[1].pts.size() == 2) != other_stays);
    };
    SECTION("a line on a different layer stays") {
        other.layer = 0;
        check(true);
    }
    SECTION("a line of a different net stays") {
        other.net = board.net_index("S");
        check(true);
    }
    SECTION("the DSN rounds the width to six digits") {
        pcb.arcs[0].width_um = 123.4567;
        other.width = 123.457;
        check(false);
        other.width = 123.459;  // This is a different width.
        board.fixed_wires = {other};
        CHECK(restore_track_arcs(board, pcb).empty());
        CHECK(board.fixed_wires[0].pts.size() == 2);
    }
    SECTION("only a segment with the net, layer and width of the arc keeps its line") {
        const auto lines_left = [&](const std::string& net, const std::string& layer, double width) {
            KiCadSegment track;
            track.start_um = pcb.arcs[0].start_um;
            track.end_um = pcb.arcs[0].end_um;
            track.net_name = net;
            track.layer = layer;
            track.width_um = width;
            pcb.segments = {track};
            board.fixed_wires = {line};
            CHECK(restore_track_arcs(board, pcb).empty());
            return board.fixed_wires[0].pts.size() == 2;
        };
        CHECK(lines_left("K", "B.Cu", 250));
        CHECK_FALSE(lines_left("S", "B.Cu", 250));
        CHECK_FALSE(lines_left("K", "F.Cu", 250));
        CHECK_FALSE(lines_left("K", "B.Cu", 500));
    }
}

namespace {
// The simple form of restore_track_arcs(): it compares each arc with each track of the board.
void restore_arcs_one_by_one(Board& board, const KiCadPcb& pcb) {
    const auto layers = pcb.copper_layer_names();
    const auto dsn = [](Vec2 p) { return Vec2{p.x, -p.y}; };
    for (const auto& arc : pcb.arcs) {
        const auto joins = [&](Vec2 a, Vec2 b) { return norm(a - dsn(arc.start_um)) <= 1 && norm(b - dsn(arc.end_um)) <= 1; };
        const auto width = [&](double w) { return std::abs(w - arc.width_um) <= arc.width_um * 5e-6; };
        const auto on_arc = [&](const FixedWire& w) {
            return w.net >= 0 && board.nets[static_cast<std::size_t>(w.net)].name == arc.net_name &&
                   layers.at(static_cast<std::size_t>(w.layer)) == arc.layer && width(w.width);
        };
        int lines = 0;
        for (const auto& w : board.fixed_wires)
            for (std::size_t i = 1; on_arc(w) && i < w.pts.size(); ++i) lines += joins(w.pts[i - 1], w.pts[i]) || joins(w.pts[i], w.pts[i - 1]);
        for (const auto& s : pcb.segments)
            lines -= s.net_name == arc.net_name && s.layer == arc.layer && width(s.width_um) &&
                     (joins(dsn(s.start_um), dsn(s.end_um)) || joins(dsn(s.end_um), dsn(s.start_um)));
        std::vector<Vec2> inside;
        for (const auto& chord : arc.chords()) inside.push_back(dsn(chord.end_um));
        inside.pop_back();
        bool open = lines > 0;
        for (auto& w : board.fixed_wires)
            for (std::size_t i = 1; open && on_arc(w) && i < w.pts.size(); ++i) {
                const bool forward = joins(w.pts[i - 1], w.pts[i]);
                if (!forward && !joins(w.pts[i], w.pts[i - 1])) continue;
                if (!forward) std::reverse(inside.begin(), inside.end());
                w.pts.insert(w.pts.begin() + static_cast<std::ptrdiff_t>(i), inside.begin(), inside.end());
                open = false;
            }
    }
}
}  // namespace

TEST_CASE("An arc replaces the first of two equal chords of one line", "[plan_contract][item384]") {
    auto b = job_board(kKept);
    auto pcb = read_kicad_pcb(b.pcb);
    REQUIRE(pcb.arcs.size() == 1);
    pcb.segments.clear();
    const FixedWire line{b.board.net_index("K"), 3, 250, {{15000, -13000}, {17000, -13000}}};
    b.board.fixed_wires = {line};
    // The second arc replaces the first chord of the half circle. It goes the other way around the same circle,
    // so it passes each other chord in the opposite direction.
    const auto chords = pcb.arcs[0].chords();
    auto around = pcb.arcs[0];
    around.end_um = chords[0].end_um;
    around.mid_um = pcb.arcs[0].end_um;
    pcb.arcs.push_back(around);
    auto two_arcs = b.board;
    CHECK(restore_track_arcs(two_arcs, pcb).empty());
    const auto& chord = chords.at(chords.size() / 2);
    const Vec2 from{chord.start_um.x, -chord.start_um.y}, to{chord.end_um.x, -chord.end_um.y};
    std::vector<std::size_t> same, opposite;
    const auto& pts = two_arcs.fixed_wires[0].pts;
    for (std::size_t i = 1; i < pts.size(); ++i) {
        if (norm(pts[i - 1] - from) <= 1 && norm(pts[i] - to) <= 1) same.push_back(i);
        if (norm(pts[i - 1] - to) <= 1 && norm(pts[i] - from) <= 1) opposite.push_back(i);
    }
    REQUIRE(same.size() == 1);
    REQUIRE(opposite.size() == 1);
    REQUIRE(opposite[0] < same[0]);

    // The third arc has the ends of these two chords.
    auto small = around;
    small.start_um = chord.start_um;
    small.end_um = chord.end_um;
    small.mid_um = (chord.start_um + chord.end_um) * 0.5 + Vec2{0, 200};
    if (GENERATE(false, true)) std::swap(small.start_um, small.end_um);
    pcb.arcs.push_back(small);
    const auto added = static_cast<std::ptrdiff_t>(small.chords().size()) - 1;
    REQUIRE(added > 0);
    auto expected = b.board;
    restore_arcs_one_by_one(expected, pcb);
    CHECK(restore_track_arcs(b.board, pcb).empty());
    const auto &got = b.board.fixed_wires[0].pts, &want = expected.fixed_wires[0].pts;
    REQUIRE(got.size() == want.size());
    for (std::size_t i = 0; i < got.size(); ++i) REQUIRE((got[i].x == want[i].x && got[i].y == want[i].y));
    // The points before the first chord stay, and the points after it move.
    REQUIRE(got.size() == pts.size() + static_cast<std::size_t>(added));
    const auto first = static_cast<std::ptrdiff_t>(opposite[0]);
    const auto equal = [](Vec2 a, Vec2 c) { return norm(a - c) == 0; };
    CHECK(std::equal(pts.begin(), pts.begin() + first, got.begin(), equal));
    CHECK(std::equal(pts.begin() + first, pts.end(), got.begin() + first + added, equal));
}

TEST_CASE("A track with the ends of an almost closed arc counts one time", "[plan_contract][item384]") {
    // The ends are 0.5 um apart, so each track agrees with the arc in both directions.
    auto b = job_board("(arc (start 5 13) (mid 5 15) (end 5.0005 13) (width 0.25) (layer \"F.Cu\") (net 4))\n"
                       "(segment (start 5 13) (end 5.0005 13) (width 0.25) (layer \"F.Cu\") (net 4))\n");
    auto pcb = read_kicad_pcb(b.pcb);
    const FixedWire line{b.board.net_index("K"), 0, 250, {{5000, -13000}, {5000.5, -13000}}};
    const auto restore = [&](std::size_t wires) {
        b.board.fixed_wires.assign(wires, line);
        CHECK(restore_track_arcs(b.board, pcb).empty());
        std::vector<bool> changed;
        for (const auto& w : b.board.fixed_wires) changed.push_back(w.pts.size() > 2);
        return changed;
    };
    CHECK(restore(1) == std::vector<bool>{false});  // The segment has this line.
    CHECK(restore(2) == std::vector<bool>{true, false});
    pcb.segments.clear();
    CHECK(restore(1) == std::vector<bool>{true});
}

TEST_CASE("The search for the line of an arc agrees with a comparison of all tracks", "[plan_contract][item384]") {
    // Few places, nets, layers and widths give many equal lines, chains, reversed lines and near misses.
    std::mt19937 random(384);
    const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    const std::vector<std::string> nets = {"K", "K", "S", "no such net"}, layers = {"F.Cu", "B.Cu"};
    const std::vector<double> widths = {250, 250.001, 250.0014, 300};
    const auto empty = job_board("");
    const auto base = read_kicad_pcb(empty.pcb);
    int changed = 0, kept = 0;
    for (int round = 0; round < 1500; ++round) {
        CAPTURE(round);
        const std::size_t places = 2 + pick(4);
        const double unit = round % 2 == 0 ? 1 : 0.004;  // With the small unit, an arc can have the place of a chord of a different arc.
        // The places are negative and positive, and next to a multiple of 2 um. The noise is up to 0.8 um.
        const auto place = [&] {
            const auto n = static_cast<double>(pick(places));
            const auto noise = [&] { return (static_cast<double>(pick(17)) - 8) / 10; };
            return Vec2{(n - 2) * 400 * unit + noise(), static_cast<double>(static_cast<int>(n) % 3 - 1) * 300 * unit + noise()};
        };
        auto pcb = base;
        auto board = empty.board;
        board.fixed_wires.clear();
        const auto track = [&](KiCadSegment& s) {
            s.start_um = place();
            s.end_um = place();
            s.width_um = widths[pick(widths.size())];
            s.net_name = nets[pick(nets.size())];
            s.layer = layers[pick(layers.size())];
        };
        for (std::size_t n = 1 + pick(8); n > 0; --n) {
            KiCadArc arc;
            track(arc);
            arc.mid_um = pick(3) == 0 ? place() : (arc.start_um + arc.end_um) * 0.5 + Vec2{40, 90} * unit;
            const auto chords = arc.chords();  // An arc that is almost straight can be larger than the board.
            if (std::all_of(chords.begin(), chords.end(), [](const KiCadSegment& c) { return norm(c.end_um) < 1e5; })) pcb.arcs.push_back(arc);
        }
        for (std::size_t n = pick(4); n > 0; --n) track(pcb.segments.emplace_back());
        for (std::size_t n = 1 + pick(6); n > 0; --n) {
            FixedWire wire{board.net_index(nets[pick(nets.size())]), pick(2) == 0 ? 0 : 3, widths[pick(widths.size())], {}};
            for (std::size_t k = 1 + pick(6); k > 0; --k) {
                const auto p = place();
                wire.pts.push_back({p.x, -p.y});
            }
            board.fixed_wires.push_back(wire);
        }
        auto expected = board;
        restore_arcs_one_by_one(expected, pcb);
        const auto before = board.fixed_wires;
        CHECK(restore_track_arcs(board, pcb).empty());
        REQUIRE(board.fixed_wires.size() == expected.fixed_wires.size());
        for (std::size_t w = 0; w < before.size(); ++w) {
            const auto &got = board.fixed_wires[w].pts, &want = expected.fixed_wires[w].pts;
            REQUIRE(got.size() == want.size());
            for (std::size_t i = 0; i < got.size(); ++i) REQUIRE((got[i].x == want[i].x && got[i].y == want[i].y));
            ++(got.size() == before[w].pts.size() ? kept : changed);
        }
    }
    CHECK(changed > 100);
    CHECK(kept > 100);
}

TEST_CASE("An arc that is larger than the board limit gives a note", "[plan_contract][item384]") {
    auto b = job_board("(arc (start 5 13) (mid 20 13.000001) (end 15 13) (width 0.25) (layer \"F.Cu\") (net 4))\n");
    const FixedWire line{b.board.net_index("K"), 0, 250, {{5000, -13000}, {15000, -13000}}};
    b.board.fixed_wires = {line};
    const auto notes = restore_track_arcs(b.board, read_kicad_pcb(b.pcb));
    REQUIRE(notes.size() == 1);
    CHECK_THAT(notes[0], ContainsSubstring("The arc of net K on F.Cu exceeds the board limit"));
    REQUIRE(b.board.fixed_wires.size() == 1);
    CHECK(b.board.fixed_wires[0].pts.size() == 2);
}

TEST_CASE("A straight line of the DSN gets the chords of its arc", "[plan_contract][item364]") {
    auto b = job_board(kKept);
    const auto pcb = read_kicad_pcb(b.pcb);
    const int net = b.board.net_index("K");
    const Vec2 start{15000, -13000}, end{17000, -13000};
    // KiCad joins the arc and the next track into one wire. Net S has the same line, but no arc.
    std::erase_if(b.board.fixed_wires, [](const FixedWire& w) { return w.layer == 3; });
    const bool reversed = GENERATE(false, true);
    std::vector<Vec2> line{start, end, {20000, -13000}};
    if (reversed) std::reverse(line.begin(), line.end());
    b.board.fixed_wires.push_back({b.board.net_index("S"), 3, 250, {start, end}});
    b.board.fixed_wires.push_back({net, 3, 250, line});
    auto errors = [&] {
        NativePlanInputs inputs{pcb, {}, {}, {}};
        RoutingPlan plan;
        plan.stages = {kPairStage};
        std::vector<PlanValidationError> out;
        validate_native_plan(b.board, plan, inputs, 10, out);
        return out;
    };
    REQUIRE(errors().size() == 1);
    CHECK_THAT(errors()[0].message, Catch::Matchers::StartsWith("Only the PCB has a track of net K on B.Cu"));

    restore_track_arcs(b.board, pcb);
    CHECK(b.board.fixed_wires[b.board.fixed_wires.size() - 2].pts.size() == 2);
    const auto& pts = b.board.fixed_wires.back().pts;
    REQUIRE(pts.size() > 5);
    CHECK(norm(pts.front() - line.front()) == 0);
    CHECK(norm(pts.back() - line.back()) == 0);
    double length = 0;
    for (std::size_t i = 1; i < pts.size(); ++i) length += norm(pts[i] - pts[i - 1]);
    CHECK(std::abs(length - (3141.6 + 3000)) < 5);
    b.board.fixed_wires.erase(b.board.fixed_wires.end() - 2);
    CHECK(errors().empty());
}

TEST_CASE("A pair that kept copper stops names the net of the copper", "[plan_contract][item363][item364]") {
    std::string wall;
    for (const char* layer : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"})
        wall += std::string("(segment (start 15 0.3) (end 15 19.7) (width 0.25) (layer \"") + layer + "\") (net 4))\n";
    auto stage = kPairStage;
    for (const auto mode : {DiffPairStageMode::Joint, DiffPairStageMode::LeadAndFollow}) {
        std::get<DiffPairsStageParams>(stage.params).mode = mode;
        const auto report = run_job(job_board(wall), {stage}, {"S", "K", "GND", "X"});
        REQUIRE(report.validation_errors.empty());
        REQUIRE(report.stages.at(0).pairs.size() == 1);
        CHECK_THAT(report.stages.at(0).pairs[0].reason, ContainsSubstring("a track of net K stopped it at (14"));
    }
}

TEST_CASE("The pair stage uses only the layers that the job permits", "[plan_contract][item364]") {
    // Kept copper closes F.Cu, so the pair must change its layer.
    auto b = job_board("(segment (start 15 0.3) (end 15 19.7) (width 0.25) (layer \"F.Cu\") (net 4))\n");
    b.board.vias[0] = {"Via[0-3]_500:300_um", 500, 300, 0, 3};  // the KiCad minimum, because the board has no net class
    const std::vector<std::string> skip = {"S", "K", "GND", "X"};
    for (const std::string other : {"In2.Cu", "B.Cu"}) {
        const auto report = run_job(b, {kPairStage}, skip, 1, {{NetLayerRestriction::Target::Net, "A_*", {"F.Cu", other}}});
        INFO(other << ": " << report.stages.at(0).error);
        REQUIRE(report.validation_errors.empty());
        CHECK(report.stages.at(0).ok);
        CHECK(report.stages.at(0).violations.empty());
        std::set<std::string> used;
        const auto pcb = read_kicad_pcb(report.native_pcb_text);
        for (const char* net : {"A_P", "A_N"})
            for (const auto* s : pcb.segments_on_net(net)) used.insert(s->layer);
        CHECK(used == std::set<std::string>{"F.Cu", other});
    }
    // Each net has a layer, but the two nets have no common layer.
    const auto none = run_job(b, {kPairStage}, skip, 1, {{NetLayerRestriction::Target::Net, "A_P", {"F.Cu"}},
                                                         {NetLayerRestriction::Target::Net, "A_N", {"B.Cu"}}});
    CHECK(none.stages.at(0).rolled_back);
    CHECK_THAT(none.stages.at(0).rollback_reason, ContainsSubstring("no copper layer for pair A"));
}

TEST_CASE("The pair stage leaves out a skipped pair", "[plan_contract][item364]") {
    const auto b = job_board("");
    auto stage = kPairStage;
    auto report = run_job(b, {stage, kRouteStage}, {"A_N", "GND", "X"});
    CHECK_THAT(report.stages.at(0).rollback_reason, ContainsSubstring("The board has no differential pairs."));
    std::get<DiffPairsStageParams>(stage.params).pair_rules.push_back({"A", 200, 200, {}, {}, {}});
    report = run_job(b, {stage, kRouteStage}, {"A_N", "GND", "X"});
    CHECK_THAT(report.stages.at(0).rollback_reason, ContainsSubstring("The job skips a net of pair A"));
}

TEST_CASE("A pair without a route does not remove the good pairs", "[plan_contract][item357]") {
    const auto b = stage_pair_board({{"A", 2}, {"B", 8, true}, {"C", 14}});
    const auto report = run_pair_stage(b, {"A", "B", "C"});
    REQUIRE(report.validation_errors.empty());
    const auto& stage = report.stages.at(0);
    CHECK_FALSE(stage.ok);
    CHECK(stage.partial);
    CHECK_FALSE(stage.rolled_back);
    CHECK_THAT(stage.note, ContainsSubstring("pairs=2/3"));
    REQUIRE(stage.pairs.size() == 3);
    CHECK(stage.pairs[0].ok);
    CHECK(stage.pairs[0].reason.empty());
    CHECK_FALSE(stage.pairs[1].ok);
    CHECK_FALSE(stage.pairs[1].reason.empty());
    CHECK(stage.error == "B: " + stage.pairs[1].reason);
    CHECK(stage.pairs[2].ok);
    CHECK(report.verdict == PlanVerdict::Incomplete);
    CHECK(report.final_metrics.connections_routed == 4);
    CHECK(report.result.nets.at(2).wires.empty());
    const auto kept = read_kicad_pcb(report.native_pcb_text);
    CHECK_FALSE(kept.segments_on_net("A_P").empty());
    CHECK(kept.segments_on_net("B_P").empty());
    CHECK(kept.segments_on_net("B_N").empty());
    CHECK_FALSE(kept.segments_on_net("C_N").empty());
    const auto json = format_plan_report_json(report, false);
    CHECK_THAT(json, ContainsSubstring("\"partial\": true"));
    CHECK_THAT(json, ContainsSubstring("{\"name\": \"C\", \"net_p\": \"C_P\", \"net_n\": \"C_N\", \"ok\": true, \"reason\": \"\"}"));

    for (const auto& order : std::vector<std::vector<std::string>>{{"C", "B", "A"}, {"B", "C", "A"}})
        for (int threads : {1, 4}) {
            const auto other = run_pair_stage(b, order, threads);
            CHECK(format_plan_report_json(other, false) == json);
            CHECK(other.native_pcb_text == report.native_pcb_text);
        }
}

TEST_CASE("The report names each violation of a rejected pair", "[plan_contract][item357]") {
    // The tracks of the pairs are 400 um apart. The board file permits that, but the DSN needs 450 um for pair B.
    const auto b = stage_pair_board({{"A", 1.8}, {"B", 3.0, false, 800, 450}, {"C", 14}});
    const auto report = run_pair_stage(b, {"A", "B", "C"});
    REQUIRE(report.validation_errors.empty());
    const auto& stage = report.stages.at(0);
    CHECK(stage.partial);
    REQUIRE(stage.pairs.size() == 3);
    CHECK(stage.pairs[0].ok);
    CHECK_FALSE(stage.pairs[1].ok);
    CHECK(stage.pairs[2].ok);  // The rejected pair B has no effect on the check of pair C.
    CHECK_THAT(stage.pairs[1].reason, ContainsSubstring("clearance"));
    REQUIRE_FALSE(stage.violations.empty());
    for (const auto& v : stage.violations) {
        CHECK_THAT(v.type, ContainsSubstring("clearance"));
        CHECK(std::set<std::string>{v.net, v.other} == std::set<std::string>{"A_N", "B_P"});
        CHECK(v.layer == "F.Cu");
        CHECK(v.where.x >= 5000);
        CHECK(v.where.x <= 25000);
        CHECK(v.where.y <= -2400);
        CHECK(v.where.y >= -3000);
    }
    CHECK_THAT(format_plan_report_json(report, false), ContainsSubstring("\"layer\": \"F.Cu\", \"x_mm\": "));
    CHECK(report.final_metrics.drc_violations == 0);
    CHECK(read_kicad_pcb(report.native_pcb_text).segments_on_net("B_P").empty());
    const auto other = run_pair_stage(b, {"C", "B", "A"}, 4);
    CHECK(format_plan_report_json(other, false) == format_plan_report_json(report, false));
    CHECK(other.native_pcb_text == report.native_pcb_text);
}

TEST_CASE("A pair stage without a good pair goes back and gives each reason", "[plan_contract][item357]") {
    const auto b = stage_pair_board({{"A", 2, true}, {"B", 8, true}});
    const auto report = run_pair_stage(b, {"B", "A"});
    const auto& stage = report.stages.at(0);
    CHECK_FALSE(stage.ok);
    CHECK_FALSE(stage.partial);
    CHECK(stage.rolled_back);
    CHECK(stage.pairs.size() == 2);
    CHECK_THAT(stage.rollback_reason, ContainsSubstring("A: ") && ContainsSubstring("; B: "));
    CHECK(report.native_pcb_text == b.pcb);
}

TEST_CASE("A pair that fails its own check leaves the board", "[plan_contract][item357]") {
    auto b = stage_pair_board({{"A", 2}, {"B", 8}});
    SECTION("a net with a pad that the pair does not connect") {
        b.board.nets[2].pads.push_back(static_cast<int>(b.board.pads.size()));
        b.board.pads.push_back({"R1", "1", 2, {15000, -12000}, {{0, Shape::circle({15000, -12000}, 200)}}});
        b.pcb.insert(b.pcb.rfind("(gr_rect"), "(footprint \"T\" (layer \"F.Cu\") (at 15 12) (property \"Reference\" \"R1\" (at 0 0) "
                     "(layer \"F.SilkS\")) (pad \"1\" smd circle (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 3 \"B_P\")))\n");
    }
    SECTION("a layer that the DSN forbids") { b.board.pads[4].copper.clear(); }
    const auto report = run_pair_stage(b, {"A", "B"});
    REQUIRE(report.validation_errors.empty());
    const auto& stage = report.stages.at(0);
    CHECK(stage.partial);
    CHECK(stage.pairs.at(0).ok);
    CHECK_FALSE(stage.pairs.at(1).ok);
    CHECK_THAT(stage.error, ContainsSubstring("B: "));
    CHECK(report.result.nets.at(3).wires.empty());
    CHECK(read_kicad_pcb(report.native_pcb_text).segments_on_net("B_N").empty());
}

TEST_CASE("A removed stage names its violations", "[plan_contract][item357]") {
    RoutingPlanRunner runner;
    RoutingPlan plan;
    plan.stages = {{"short", PlanStageKind::Route, true, true, false, RouteStageParams{}}};
    runner.set_stage_id_handler("short", [](const PlanStage&, PlanStageContext& ctx) {
        ctx.result.nets.resize(2);
        ctx.result.nets[0].wires.push_back({1, 250, {{1000, -2000}, {11000, -2000}}});
        ctx.result.nets[1].wires.push_back({1, 250, {{5000, -1000}, {5000, -3000}}});
        return PlanStageOutcome{};
    });
    const auto report = runner.run(bare_plan_board(), plan);
    const auto& stage = report.stages.at(0);
    CHECK(stage.rolled_back);
    REQUIRE(stage.violations.size() == 1);
    CHECK(std::set<std::string>{stage.violations[0].net, stage.violations[0].other} == std::set<std::string>{"DATA", "CLK"});
    CHECK(stage.violations[0].layer == "B.Cu");

    // A violation without a measured distance gets the layer of the copper at its position.
    RouteResult copper;
    copper.nets.resize(2);
    copper.nets[0].wires.push_back({1, 250, {{1000, -2000}, {11000, -2000}}});
    copper.nets[0].vias.push_back({0, {11000, -2000}});
    const auto named = detail::describe_violations(bare_plan_board(), copper,
                                                   {{"wire", 0, -1, {6000, -2100}}, {"hole", 0, 1, {11000, -2000}},
                                                    {"board", -1, -1, {0, 0}}});
    REQUIRE(named.size() == 3);
    CHECK(named[0].layer == "B.Cu");
    CHECK(named[0].other.empty());
    CHECK(named[1].layer == "*.Cu");
    CHECK(named[1].other == "CLK");
    CHECK(named[2].net.empty());
}

TEST_CASE("A rolled-back route cannot add a skipped net to the job selection", "[item387][plan_contract]") {
    BoardSpec spec;
    spec.comps = {{"TP1", "S1", 2000, 2000}, {"TP1", "S2", 18000, 2000},
                  {"TP1", "X1", 2000, 8000}, {"TP1", "X2", 18000, 8000}};
    spec.nets = {{"S", {"S1-1", "S2-1"}}, {"X", {"X1-1", "X2-1"}}};
    const auto board = read_dsn(make_dsn(spec));
    RoutingPlanRunnerOptions options;
    options.base_options.skip_nets = {"X"};
    RoutingPlan plan;
    plan.stages = {kRouteStage};
    std::get<RouteStageParams>(plan.stages.front().params).net_patterns = {"S"};
    RoutingPlanRunner runner(options);
    const auto before = runner.run(board, plan);
    plan.stages.push_back({"reject", PlanStageKind::Route, true, true, false, RouteStageParams{}});
    runner.set_stage_id_handler("reject", [](const PlanStage&, PlanStageContext& ctx) {
        ctx.options.only_nets = {"X"};
        PlanStageOutcome outcome;
        outcome.drc_violations_override = 1;
        return outcome;
    });
    const auto after = runner.run(board, plan);
    REQUIRE(after.stages_rolled_back == 1);
    CHECK(after.result.nets_skipped == 0);
    CHECK(after.result.nets_not_selected == 1);
    CHECK(after.result.notes == before.result.notes);
    CHECK(render_ses(board, after.result) == render_ses(board, before.result));
}

TEST_CASE("Routing plan schema parses, validates and serializes pair trunk, breakout and leg limits",
          "[plan_contract][item368]") {
    RoutingPlan plan;
    DiffPairsStageParams dp;
    dp.max_breakout_mm = 2.5;
    dp.max_leg_length_mm = 2.0;
    dp.narrow_leg_layers = std::vector<std::string>{"F.Cu", "B.Cu"};
    dp.max_narrow_share = 0.2;
    dp.uncoupled_length_limit_mm = 3.0;
    DiffPairRuleSpec rule;
    rule.name = "USB";
    rule.trunk_width_um = 250.0;
    rule.trunk_gap_um = 150.0;
    rule.breakout_width_um = 120.0;
    rule.max_breakout_mm = 1.5;
    rule.max_leg_length_mm = 1.5;
    rule.narrow_leg_layers = std::vector<std::string>{"F.Cu"};
    rule.max_narrow_share = 0.15;
    rule.uncoupled_length_limit_mm = 2.0;
    dp.pair_rules.push_back(rule);
    plan.stages = {{"pairs", PlanStageKind::DiffPairs, true, true, false, dp}};

    const std::string json = serialize_routing_plan_json(plan);
    const PlanParseResult parsed = parse_routing_plan_json(json);
    REQUIRE(parsed.ok);
    CHECK(std::get<DiffPairsStageParams>(parsed.plan.stages.at(0).params) == dp);
    CHECK(serialize_routing_plan_json(parsed.plan) == json);

    // Unknown key typo suggestion works for new keys.
    {
        const PlanParseResult bad = parse_routing_plan_json(
            R"({"schema_version": 1, "stages": [{"stage": "diff_pairs", "params": {"pair_rules": [{"name": "A", "trunk_widht_um": 200}]}}]})");
        CHECK_FALSE(bad.ok);
        CHECK(has_error_at(bad.errors, "stages[0].params.pair_rules[0].trunk_widht_um", "trunk_width_um"));
    }
    // Conflicting width_um vs trunk_width_um, breakout_width_um > trunk_width_um, and out-of-range share are rejected.
    {
        const PlanParseResult bad = parse_routing_plan_json(
            R"({"schema_version": 1, "stages": [{"stage": "diff_pairs", "params": {"max_narrow_share": 1.5, "pair_rules": [{"name": "A", "width_um": 180, "trunk_width_um": 250, "breakout_width_um": 300, "max_breakout_mm": -1}]}}]})");
        CHECK_FALSE(bad.ok);
        CHECK(has_error_at(bad.errors, "stages[0].params.max_narrow_share"));
        CHECK(has_error_at(bad.errors, "stages[0].params.pair_rules[0].trunk_width_um"));
        CHECK(has_error_at(bad.errors, "stages[0].params.pair_rules[0].breakout_width_um"));
        CHECK(has_error_at(bad.errors, "stages[0].params.pair_rules[0].max_breakout_mm"));
    }
}

TEST_CASE("Native diff_pairs stage enforces trunk width, breakout length and leg limits and reports width-layer lengths",
          "[plan_contract][item368]") {
    // Build a 2-layer board where U1 has tight pads at 0.38 mm pitch flanked by foreign OBS pads so only a 120 um
    // breakout escapes into the 280 um / 150 um trunk.
    auto make_board = [&]() {
        StagePairBoard out;
        out.gap_um["A"] = 150;
        out.board.layers = {{"F.Cu"}, {"B.Cu"}};
        out.board.vias.push_back({"Via[0-1]_600:300_um", 600, 300, 0, 1});
        for (const char* name : {"A_P", "A_N", "OBS1", "OBS2"}) {
            Net net;
            net.name = name;
            net.width = 120;
            net.clearance = 120;
            net.via = 0;
            out.board.nets.push_back(net);
        }
        struct P {
            const char* ref;
            const char* pin;
            int net;
            double x, y, w, h;
        };
        const std::vector<P> pads = {
            {"U1", "1", 0, 5.0, 8.0, 0.5, 0.25},
            {"U1", "2", 1, 5.0, 8.38, 0.5, 0.25},
            {"J1", "1", 0, 25.0, 8.0, 0.5, 0.25},
            {"J1", "2", 1, 25.0, 8.5, 0.5, 0.25},
            {"K1", "1", 2, 5.25, 7.65, 1.5, 0.20},
            {"K2", "1", 3, 5.25, 8.73, 1.5, 0.20},
        };
        for (const auto& p : pads) {
            const Vec2 at{p.x * 1000.0, -p.y * 1000.0};
            const double hw = p.w * 500.0;
            const double hh = p.h * 500.0;
            const std::vector<Vec2> box = {{at.x - hw, at.y - hh}, {at.x + hw, at.y - hh},
                                           {at.x + hw, at.y + hh}, {at.x - hw, at.y + hh}};
            out.board.nets[p.net].pads.push_back(static_cast<int>(out.board.pads.size()));
            out.board.pads.push_back({p.ref, p.pin, p.net, at, {{0, Shape::polygon(box)}}});
        }
        out.pcb =
            "(kicad_pcb (version 20260206) (generator \"test\") (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
            "(net 1 \"A_P\") (net 2 \"A_N\") (net 3 \"OBS1\") (net 4 \"OBS2\")\n"
            "(footprint \"T\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"U1\" (at 0 0) (layer \"F.SilkS\"))"
            " (pad \"1\" smd rect (at 5 8) (size 0.5 0.25) (layers \"F.Cu\") (net 1 \"A_P\"))"
            " (pad \"2\" smd rect (at 5 8.38) (size 0.5 0.25) (layers \"F.Cu\") (net 2 \"A_N\")))\n"
            "(footprint \"T\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"J1\" (at 0 0) (layer \"F.SilkS\"))"
            " (pad \"1\" smd rect (at 25 8) (size 0.5 0.25) (layers \"F.Cu\") (net 1 \"A_P\"))"
            " (pad \"2\" smd rect (at 25 8.5) (size 0.5 0.25) (layers \"F.Cu\") (net 2 \"A_N\")))\n"
            "(footprint \"T\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"K1\" (at 0 0) (layer \"F.SilkS\"))"
            " (pad \"1\" smd rect (at 5.25 7.65) (size 1.5 0.2) (layers \"F.Cu\") (net 3 \"OBS1\")))\n"
            "(footprint \"T\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"K2\" (at 0 0) (layer \"F.SilkS\"))"
            " (pad \"1\" smd rect (at 5.25 8.73) (size 1.5 0.2) (layers \"F.Cu\") (net 4 \"OBS2\")))\n"
            "(gr_rect (start 0 0) (end 30 16) (layer \"Edge.Cuts\")))\n";
        return out;
    };

    const auto b = make_board();
    const KiCadPcb pcb = read_kicad_pcb(b.pcb);
    const KiCadDesignRules rules = parse_kicad_project_rules(
        R"({"board":{"design_settings":{"rules":{"min_track_width":0.10,"min_clearance":0.12}}}})");
    NativePlanInputs inputs{pcb, rules, {}, {}};

    auto run_plan = [&](const DiffPairsStageParams& dp, int threads = 1) {
        RoutingPlanRunnerOptions opt;
        opt.native = &inputs;
        opt.threads_override = threads;
        RoutingPlan plan;
        plan.stages = {{"pairs", PlanStageKind::DiffPairs, true, true, false, dp},
                       {"verify", PlanStageKind::Verify, true, true, false, VerifyStageParams{}}};
        return RoutingPlanRunner(opt).run(b.board, plan);
    };

    // 1. Unknown layer in narrow_leg_layers is rejected at plan validation.
    {
        DiffPairsStageParams dp;
        dp.narrow_leg_layers = std::vector<std::string>{"In9.Cu"};
        const auto rep = run_plan(dp);
        REQUIRE_FALSE(rep.validation_errors.empty());
        CHECK(rep.validation_errors.front().path == "stages[0].params.narrow_leg_layers[0]");
    }

    // 2. Passing plan routes narrow breakout on F.Cu + 280 um trunk, passes verify, reports width-layer lengths,
    //    and is byte-identical across 1 and 4 threads.
    DiffPairsStageParams dp_ok;
    DiffPairRuleSpec spec;
    spec.name = "A";
    spec.trunk_width_um = 280.0;
    spec.trunk_gap_um = 150.0;
    spec.breakout_width_um = 120.0;
    spec.max_breakout_mm = 2.5;
    spec.narrow_leg_layers = std::vector<std::string>{"F.Cu"};
    spec.max_narrow_share = 0.25;
    dp_ok.pair_rules.push_back(spec);

    const auto rep_ok = run_plan(dp_ok, 1);
    INFO(rep_ok.stages.at(0).error);
    REQUIRE(rep_ok.validation_errors.empty());
    CHECK(rep_ok.stages.at(0).ok);
    CHECK(rep_ok.verdict == PlanVerdict::CompleteClean);
    CHECK(rep_ok.final_metrics.drc_violations == 0);
    REQUIRE(rep_ok.stages.at(0).pairs.size() == 1);
    CHECK(rep_ok.stages.at(0).pairs[0].ok);
    CHECK(rep_ok.stages.at(0).pairs[0].length_by_width_layer.size() >= 2);
    const std::string rep_json = format_plan_report_json(rep_ok, false);
    CHECK_THAT(rep_json, ContainsSubstring("\"length_by_width_layer\":"));
    CHECK_THAT(rep_json, ContainsSubstring("\"width_um\": 120"));
    CHECK_THAT(rep_json, ContainsSubstring("\"width_um\": 280"));

    const auto rep_t4 = run_plan(dp_ok, 4);
    CHECK(rep_t4.native_pcb_text == rep_ok.native_pcb_text);
    CHECK(format_plan_report_json(rep_t4, false) == rep_json);

    // 3. Disallowing F.Cu in narrow_leg_layers fails and names the layer limit.
    {
        DiffPairsStageParams dp_bad = dp_ok;
        dp_bad.pair_rules[0].narrow_leg_layers = std::vector<std::string>{"B.Cu"};
        const auto rep_bad = run_plan(dp_bad);
        CHECK(rep_bad.stages.at(0).rolled_back);
        REQUIRE(rep_bad.stages.at(0).pairs.size() == 1);
        CHECK_FALSE(rep_bad.stages.at(0).pairs[0].ok);
        CHECK_THAT(rep_bad.stages.at(0).pairs[0].reason, ContainsSubstring("F.Cu"));
    }

    // 4. Tight max_narrow_share fails and names max_narrow_share.
    {
        DiffPairsStageParams dp_bad = dp_ok;
        dp_bad.pair_rules[0].max_narrow_share = 0.01;
        const auto rep_bad = run_plan(dp_bad);
        CHECK(rep_bad.stages.at(0).rolled_back);
        REQUIRE(rep_bad.stages.at(0).pairs.size() == 1);
        CHECK_FALSE(rep_bad.stages.at(0).pairs[0].ok);
        CHECK_THAT(rep_bad.stages.at(0).pairs[0].reason, ContainsSubstring("max_narrow_share"));
    }
}

namespace {

struct PourRefillFixture {
    Board board;
    std::string dsn;
    std::string pcb;
    std::string pro;
};

// 2-layer 20x12 mm board:
// - GND pour on F.Cu covering [1..19] x [1..11] connecting GND pads P1 (3, 6) and P2 (17, 6)
// - SIG pads S1 (10, 1.5) and S2 (10, 10.5) on F.Cu: routing SIG straight on F.Cu slices the GND pour in two!
// - Optional B.Cu keepout blocks SIG from crossing on B.Cu so repair fails.
PourRefillFixture make_pour_refill_fixture(bool block_bcu) {
    PourRefillFixture fx;
    std::ostringstream dsn;
    dsn << "(pcb pour.dsn\n"
        << " (resolution um 10)\n"
        << " (unit um)\n"
        << " (structure\n"
        << "  (layer F.Cu (type signal))\n"
        << "  (layer B.Cu (type signal))\n"
        << "  (boundary (path pcb 0 0 0 20000 0 20000 -12000 0 -12000 0 0))\n";
    if (block_bcu) {
        dsn << "  (keepout \"\" (polygon B.Cu 0 0 0 20000 0 20000 -12000 0 -12000))\n";
    }
    dsn << "  (via \"Via[0-1]_600:300_um\")\n"
        << "  (rule (width 250) (clearance 200)))\n"
        << " (placement\n"
        << "  (component P\n"
        << "   (place P1 3000 -6000 front 0)\n"
        << "   (place P2 17000 -6000 front 0)\n"
        << "   (place S1 10000 -1500 front 0)\n"
        << "   (place S2 10000 -10500 front 0)))\n"
        << " (library\n"
        << "  (image P (pin SMD 1 0 0))\n"
        << "  (padstack SMD (shape (rect F.Cu -300 -300 300 300)))\n"
        << "  (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600))))\n"
        << " (network\n"
        << "  (net GND (pins P1-1 P2-1))\n"
        << "  (net SIG (pins S1-1 S2-1))\n"
        << "  (class default GND SIG (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 250) (clearance 200)))))\n";
    fx.dsn = dsn.str();
    fx.board = read_dsn(fx.dsn);
    // Add the GND pour plane to the DSN board model so initial estimate treats GND as pour-connected.
    fx.board.planes.push_back({fx.board.net_index("GND"), 0,
                               {{1000, -1000}, {19000, -1000}, {19000, -11000}, {1000, -11000}}, {}});

    std::ostringstream pcb;
    pcb << "(kicad_pcb (version 20241229) (generator \"pcbnew\") (generator_version \"10.0\")\n"
        << " (general (thickness 1.6) (legacy_teardrops no))\n"
        << " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
        << " (setup (pad_to_mask_clearance 0))\n"
        << " (net 0 \"\") (net 1 \"GND\") (net 2 \"SIG\")\n"
        << " (gr_rect (start 0 0) (end 20 12) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
        << " (footprint \"T:P\" (layer \"F.Cu\") (at 3 6) (property \"Reference\" \"P1\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
        << "  (pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"GND\")))\n"
        << " (footprint \"T:P\" (layer \"F.Cu\") (at 17 6) (property \"Reference\" \"P2\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
        << "  (pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"GND\")))\n"
        << " (footprint \"T:P\" (layer \"F.Cu\") (at 10 1.5) (property \"Reference\" \"S1\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
        << "  (pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 2 \"SIG\")))\n"
        << " (footprint \"T:P\" (layer \"F.Cu\") (at 10 10.5) (property \"Reference\" \"S2\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
        << "  (pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 2 \"SIG\")))\n"
        << " (zone (net 1) (net_name \"GND\") (layer \"F.Cu\") (hatch edge 0.5)\n"
        << "  (connect_pads (clearance 0.2)) (min_thickness 0.2)\n"
        << "  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n"
        << "  (polygon (pts (xy 1 1) (xy 19 1) (xy 19 11) (xy 1 11))))\n";
    if (block_bcu) {
        pcb << " (zone (net 0) (net_name \"\") (layer \"B.Cu\") (hatch edge 0.5)\n"
            << "  (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
            << "  (polygon (pts (xy 0 0) (xy 20 0) (xy 20 12) (xy 0 12))))\n";
    }
    pcb << ")\n";
    fx.pcb = pcb.str();
    fx.pro = R"({"board":{"design_settings":{"rules":{)"
             R"("min_clearance":0.15,"min_track_width":0.15,"min_via_diameter":0.5,)"
             R"("min_through_hole_diameter":0.25,"min_hole_clearance":0.15,"min_hole_to_hole":0.25,)"
             R"("min_copper_edge_clearance":0.3}}},)"
             R"("net_settings":{"classes":[{"name":"Default","clearance":0.2,"track_width":0.25,)"
             R"("via_diameter":0.6,"via_drill":0.3}]}})";
    return fx;
}

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
    return text;
}

// The board file has KiCad's codes such as {slash}. A KiCad report has the characters, and brackets around the name.
void rename_net(PourRefillFixture& fx, const std::string& net) {
    const std::string name = "/BUS[1]{slash}" + net + "[0]";
    fx.pcb = replace_all(fx.pcb, "\"" + net + "\"", "\"" + name + "\"");
    fx.board.nets.at(static_cast<std::size_t>(fx.board.net_index(net))).name = name;
}

RoutingPlan make_route_and_refill_verify_plan() {
    RoutingPlan plan;
    plan.name = "refill_check";
    RouteStageParams rp;
    rp.net_patterns = {"SIG"};
    rp.max_iterations = 10;
    VerifyStageParams vp;
    vp.require_zero_drc = true;
    vp.min_routed_ratio = 1.0;
    vp.refill_zones = true;
    plan.stages = {
        {"route_sig", PlanStageKind::Route, true, true, false, rp},
        {"verify_refill", PlanStageKind::Verify, true, true, false, vp},
    };
    return plan;
}

}  // namespace

TEST_CASE("verify refill_zones reports a missing KiCad program cleanly", "[plan_contract][item365]") {
    const auto fx = make_pour_refill_fixture(false);
    const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
    NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
    RoutingPlanRunnerOptions ropt;
    ropt.base_options.grid_um = 200;
    ropt.base_options.threads = 1;
    ropt.native = &native;
    ropt.kicad_cli_command = "hyperroute_missing_kicad_cli_item365";

    RoutingPlanRunner runner(ropt);
    const PlanExecutionReport rep = runner.run(fx.board, make_route_and_refill_verify_plan());
    for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
    REQUIRE(rep.validation_errors.empty());
    REQUIRE(rep.stages.size() == 2);
    CHECK(rep.stages[0].ok);
    CHECK_FALSE(rep.stages[1].ok);
    CHECK_THAT(rep.stages[1].error, ContainsSubstring("Cannot find KiCad command"));
    CHECK(rep.verdict == PlanVerdict::Incomplete);
    CHECK_FALSE(rep.ok);
}

#ifndef _WIN32
namespace {

struct RefillTestDir {
    std::filesystem::path path;
    RefillTestDir() {
        std::string name = (std::filesystem::temp_directory_path() / "kr-refill-XXXXXX").string();
        REQUIRE(::mkdtemp(name.data()) != nullptr);
        path = name;
    }
    ~RefillTestDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Fake kicad-cli 10.0.9 that detects whether a SIG track crosses y in [3.5..8.5] on F.Cu (dividing GND pour),
// appends a synthetic marker on --save-board, and optionally reports a new DRC error.
const char* const kFakeKiCad1009Script = R"SH(#!/usr/bin/env python3
import json, re, sys
if len(sys.argv) >= 2 and sys.argv[1] == "version":
    print("10.0.9")
    sys.exit(0)
out_json = None
save_board = False
pcb_path = sys.argv[-1]
i = 1
while i < len(sys.argv):
    if sys.argv[i] == "--output" and i + 1 < len(sys.argv):
        out_json = sys.argv[i + 1]
        i += 2
        continue
    if sys.argv[i] == "--save-board":
        save_board = True
    i += 1
txt = open(pcb_path, "r", encoding="utf-8").read()
# Detect whether any F.Cu segment on net 2 ("SIG") crosses the middle of the GND pour (y between 3.5 and 8.5).
cut = False
for blk in re.findall(r'\(segment\b(?:(?!\(segment\b).)*?\(net\s+(?:2|"SIG")\)\s*(?:\(uuid\s+"[^"]*"\)\s*)?\)', txt, re.S):
    if '(layer "F.Cu")' not in blk:
        continue
    ms = re.search(r'\(start\s+([-\d.]+)\s+([-\d.]+)\)', blk)
    me = re.search(r'\(end\s+([-\d.]+)\s+([-\d.]+)\)', blk)
    if ms and me:
        y0, y1 = float(ms.group(2)), float(me.group(2))
        if min(y0, y1) < 8.5 and max(y0, y1) > 3.5:
            cut = True
unconn = []
if "(segment" not in txt:
    unconn.append({
        "description": "Missing connection between items",
        "severity": "error",
        "type": "unconnected_items",
        "items": [
            {"description": "Pad 1 [SIG] of S1 on F.Cu", "pos": {"x": 10.0, "y": 1.5}},
            {"description": "Pad 1 [SIG] of S2 on F.Cu", "pos": {"x": 10.0, "y": 10.5}},
        ],
    })
if cut:
    unconn.append({
        "description": "Missing connection between items",
        "severity": "error",
        "type": "unconnected_items",
        "items": [
            {"description": "Zone [GND] on F.Cu, priority 0", "pos": {"x": 1.0, "y": 1.0}},
            {"description": "Zone [GND] on F.Cu, priority 0", "pos": {"x": 19.0, "y": 1.0}},
        ],
    })
viols = [
    {"type": "missing_courtyard", "severity": "warning", "description": "Pre-existing warning",
     "items": [{"description": "Footprint P1", "pos": {"x": 3.0, "y": 6.0}}]},
]
if "INJECT_NEW_DRC_ERROR" in txt:
    viols.append({
        "type": "clearance", "severity": "error", "description": "Clearance violation",
        "items": [
            {"description": "Track [SIG] on F.Cu, length 2.0000 mm", "pos": {"x": 10.0, "y": 6.0}},
            {"description": "Zone [GND] on F.Cu, priority 0", "pos": {"x": 10.0, "y": 6.0}},
        ],
    })
if save_board and "(filled_polygon" not in txt:
    idx = txt.rfind(")")
    txt = txt[:idx] + " (property \"kr.refilled\" \"1\")\n)\n"
    open(pcb_path, "w", encoding="utf-8").write(txt)
json.dump({"kicad_version": "10.0.9", "coordinate_units": "mm", "ignored_checks": [], "unconnected_items": unconn, "violations": viols}, open(out_json, "w"))
)SH";

std::string write_executable_script(const std::filesystem::path& dir, const std::string& name, const std::string& body) {
    namespace fs = std::filesystem;
    const fs::path sp = dir / name;
    std::ofstream f(sp, std::ios::binary | std::ios::trunc);
    REQUIRE(f.good());
    f << body;
    f.close();
    fs::permissions(sp, fs::perms::owner_exec | fs::perms::owner_read | fs::perms::owner_write);
    return sp.string();
}

void check_separate_refill(const PlanExecutionReport& report, const std::string& project) {
    RefillTestDir tmp;
    const auto board = tmp.path / "board.kicad_pcb";
    const auto output = tmp.path / "check.json";
    std::ofstream(board) << report.native_pcb_text;
    std::ofstream(tmp.path / "board.kicad_pro") << project;
    const auto pid = ::fork();
    if (pid == 0) {
        ::execlp("kicad-cli", "kicad-cli", "pcb", "drc", "--refill-zones", "--format", "json",
                 "--output", output.c_str(), board.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }
    REQUIRE(pid > 0);
    int status = 0;
    REQUIRE(::waitpid(pid, &status, 0) == pid);
    REQUIRE(status == 0);
    std::ifstream file(output);
    const std::string json((std::istreambuf_iterator<char>(file)), {});
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    const auto& opens = root.obj_val.at("unconnected_items").arr_val;
    CHECK(report.final_metrics.unrouted_connections == static_cast<int>(opens.size()));
    CHECK(report.result.connections - report.result.connections_routed == static_cast<int>(opens.size()));
}

}  // namespace

TEST_CASE("verify refill_zones checks KiCad version, repairs divided pours, and keeps the last passing board",
          "[plan_contract][item365]") {
    RefillTestDir folder;
    const auto& tmp = folder.path;

    auto write_script = [&](const std::string& name, const std::string& body) -> std::string {
        return write_executable_script(tmp, name, body);
    };

    SECTION("A different KiCad version is refused and recorded in checker_versions") {
        const std::string fake_old = write_script("kicad-10-0-8", "#!/bin/sh\necho 10.0.8\n");
        const auto fx = make_pour_refill_fixture(false);
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_old;

        RoutingPlanRunner runner(ropt);
        const PlanExecutionReport rep = runner.run(fx.board, make_route_and_refill_verify_plan());
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        CHECK_FALSE(rep.stages[1].ok);
        CHECK_THAT(rep.stages[1].error, ContainsSubstring("Unsupported KiCad version '10.0.8'") && ContainsSubstring("10.0.9"));
        REQUIRE(rep.checker_versions.count("kicad-cli") == 1);
        CHECK(rep.checker_versions.at("kicad-cli") == "10.0.8");
        CHECK(rep.verdict == PlanVerdict::Incomplete);
    }

    const std::string fake_kicad_body = kFakeKiCad1009Script;
    const std::string fake_kicad = write_script("kicad-fake-10-0-9", fake_kicad_body);

    SECTION("A divided ground pour triggers bounded repair and passes") {
        const auto fx = make_pour_refill_fixture(false);
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_kicad;

        RoutingPlanRunner runner(ropt);
        const PlanExecutionReport rep = runner.run(fx.board, make_route_and_refill_verify_plan());
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        REQUIRE(rep.stages.size() == 2);
        CHECK(rep.stages[1].ok);
        CHECK_THAT(rep.stages[1].note, ContainsSubstring("repaired in"));
        CHECK(rep.final_metrics.unrouted_connections == 0);
        CHECK(rep.checker_versions.at("kicad-cli") == "10.0.9");
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK(rep.native_pcb_text.find("(property \"kr.refilled\" \"1\")") != std::string::npos);
        // SIG was moved onto B.Cu to avoid dividing the F.Cu ground pour.
        const auto repaired = read_kicad_pcb(rep.native_pcb_text);
        const auto sig_segs = repaired.segments_on_net("SIG");
        CHECK(std::any_of(sig_segs.begin(), sig_segs.end(), [](const KiCadSegment* s) { return s->layer == "B.Cu"; }));
    }

    SECTION("The repair finds a net with brackets and an escaped slash in its name") {
        auto fx = make_pour_refill_fixture(false);
        rename_net(fx, "GND");
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command =
            write_script("kicad-fake-names", replace_all(fake_kicad_body, "[GND]", "[/BUS[1]/GND[0]]"));
        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
        REQUIRE(rep.stages.size() == 2);
        INFO(rep.stages[1].error);
        CHECK(rep.stages[1].ok);
        CHECK_THAT(rep.stages[1].note, ContainsSubstring("repaired in"));
        CHECK(rep.final_metrics.unrouted_connections == 0);
    }

    SECTION("An open connection of a skipped net with brackets in its name does not count") {
        for (const bool skip : {true, false}) {
            auto fx = make_pour_refill_fixture(true);
            rename_net(fx, "SIG");
            const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
            NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
            RoutingPlanRunnerOptions ropt;
            ropt.base_options.grid_um = 200;
            if (skip) ropt.base_options.skip_nets = {"/BUS[1]{slash}SIG[0]"};
            ropt.native = &native;
            ropt.kicad_cli_command = write_script("kicad-fake-skipped" + std::to_string(skip),
                                                  replace_all(fake_kicad_body, "[SIG]", "[/BUS[1]/SIG[0]]"));
            auto plan = make_route_and_refill_verify_plan();
            plan.stages.erase(plan.stages.begin());  // no route stage: the net stays open
            const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(fx.board, plan);
            REQUIRE(rep.stages.size() == 1);
            INFO("skip " << skip << ": " << rep.stages[0].error);
            CHECK(rep.stages[0].ok == skip);
            CHECK(rep.final_metrics.unrouted_connections == (skip ? 0 : 1));
        }
    }

    SECTION("When repair cannot fix the divided pour, verify reports the KiCad open count and fails cleanly") {
        const auto fx = make_pour_refill_fixture(true);  // B.Cu blocked by keepout
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_kicad;

        RoutingPlanRunner runner(ropt);
        const PlanExecutionReport rep = runner.run(fx.board, make_route_and_refill_verify_plan());
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        CHECK_FALSE(rep.stages[1].ok);
        CHECK_THAT(rep.stages[1].error, ContainsSubstring("1 open") && ContainsSubstring("repair failed"));
        CHECK(rep.final_metrics.unrouted_connections == 1);
        CHECK(rep.checker_versions.at("kicad-cli") == "10.0.9");
        CHECK(rep.verdict == PlanVerdict::Incomplete);
    }

    SECTION("When a later verify fails and repair fails, the last board that passed is kept") {
        const auto fx = make_pour_refill_fixture(true);  // B.Cu blocked so repair cannot fix a cut pour
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_kicad;

        RoutingPlan plan;
        plan.name = "keep_last_passed";
        VerifyStageParams vp;
        vp.require_zero_drc = true;
        vp.min_routed_ratio = 0.0;  // allow passing before SIG is routed
        vp.refill_zones = true;
        VerifyStageParams vp2 = vp;
        vp2.min_routed_ratio = 1.0;
        RouteStageParams rp;
        rp.net_patterns = {"SIG"};
        rp.max_iterations = 10;
        plan.stages = {
            {"verify_before", PlanStageKind::Verify, true, true, false, vp},
            {"route_cut", PlanStageKind::Route, true, true, false, rp},
            {"verify_after", PlanStageKind::Verify, true, true, false, vp2},
        };

        RoutingPlanRunner runner(ropt);
        const PlanExecutionReport rep = runner.run(fx.board, plan);
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        REQUIRE(rep.stages.size() == 3);
        CHECK(rep.stages[0].ok);
        CHECK(rep.stages[1].ok);
        std::ostringstream dbg;
        for (const auto& s : rep.stages) dbg << s.id << " ok=" << s.ok << " rb=" << s.rolled_back << " rr=" << s.rollback_reason << " note=" << s.note << " err=" << s.error << " | ";
        INFO(dbg.str());
        CHECK_FALSE(rep.stages[2].ok);
        CHECK(rep.stages[2].rolled_back);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        // The kept board is the board from verify_before (no SIG segments cutting the pour, and refilled).
        CHECK(rep.native_pcb_text.find("(property \"kr.refilled\" \"1\")") != std::string::npos);
        CHECK(read_kicad_pcb(rep.native_pcb_text).segments_on_net("SIG").empty());
    }

    SECTION("New KiCad DRC errors are reported as StageViolation items while baseline warnings are ignored") {
        const auto fx = make_pour_refill_fixture(true);
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;

        const std::string fake_err_body = R"ERR(#!/usr/bin/env python3
import json, sys
if len(sys.argv) >= 2 and sys.argv[1] == "version":
    print("10.0.9")
    sys.exit(0)
out_json = None
save_board = False
pcb_path = sys.argv[-1]
i = 1
while i < len(sys.argv):
    if sys.argv[i] == "--output" and i + 1 < len(sys.argv):
        out_json = sys.argv[i + 1]
        i += 2
        continue
    if sys.argv[i] == "--save-board":
        save_board = True
    i += 1
txt = open(pcb_path, "r", encoding="utf-8").read()
viols = [
    {"type": "missing_courtyard", "severity": "warning", "description": "Pre-existing warning",
     "items": [{"description": "Footprint P1", "pos": {"x": 3.0, "y": 6.0}}]},
]
if "(segment" in txt:
    viols.append({
        "type": "clearance", "severity": "error", "description": "Clearance violation",
        "items": [
            {"description": "Track [SIG] on F.Cu, length 2.0000 mm", "pos": {"x": 10.0, "y": 6.0}},
            {"description": "Zone [GND] on F.Cu, priority 0", "pos": {"x": 10.0, "y": 6.0}},
        ],
    })
if save_board and '(property "kr.refilled"' not in txt:
    idx = txt.rfind(")")
    txt = txt[:idx] + ' (property "kr.refilled" "1")\n)\n'
    open(pcb_path, "w", encoding="utf-8").write(txt)
json.dump({"kicad_version": "10.0.9", "coordinate_units": "mm", "ignored_checks": [], "unconnected_items": [], "violations": viols}, open(out_json, "w"))
)ERR";
        ropt.kicad_cli_command = write_script("kicad-fake-drc-err", fake_err_body);

        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        CHECK_FALSE(rep.stages[1].ok);
        REQUIRE(rep.stages[1].violations.size() == 1);
        CHECK(rep.stages[1].violations[0].type == "clearance");
        CHECK(rep.stages[1].violations[0].net == "SIG");
        CHECK(rep.stages[1].violations[0].other == "GND");
        CHECK(rep.stages[1].violations[0].layer == "F.Cu");
        CHECK(rep.verdict == PlanVerdict::DrcFailed);
    }

    // Write the requested report and leave the temporary board unchanged.
    const std::string fixed_report = R"PY(#!/usr/bin/env python3
import json, sys
if sys.argv[1] == "version":
    print("10.0.9")
    sys.exit(0)
routed = "--save-board" in sys.argv
def item(net):
    return {"description": "Track [" + net + "] on F.Cu", "pos": {"x": 10.0, "y": 6.0}}
opens = [{"type": "unconnected_items", "severity": "error", "items": [item(n)]} for n in [@OPENS@] if routed]
errors = [{"type": "clearance", "severity": "error", "items": [item(n)]} for n in [@ERRORS@] if routed]
report = {"kicad_version": "10.0.9", "coordinate_units": "mm", "ignored_checks": [], "unconnected_items": opens, "violations": errors}
json.dump(report, open(sys.argv[sys.argv.index("--output") + 1], "w"))
sys.exit(@EXIT@)
)PY";
    auto fixed_program = [&](const std::string& name, const std::string& opens, const std::string& errors, const std::string& exit) {
        return write_script(name, replace_all(replace_all(replace_all(fixed_report, "@OPENS@", opens), "@ERRORS@", errors), "@EXIT@", exit));
    };

    SECTION("A KiCad check that ends with an error is not a pass, also with a good report file") {
        for (const std::string exit : {"0", "5"}) {
            const auto fx = make_pour_refill_fixture(true);
            const auto pcb = read_kicad_pcb(fx.pcb);
            NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
            RoutingPlanRunnerOptions ropt;
            ropt.base_options.grid_um = 200;
            ropt.native = &native;
            ropt.kicad_cli_command = fixed_program("exit-" + exit, "", "", exit);
            const auto rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
            REQUIRE(rep.stages.size() == 2);
            INFO(rep.stages[1].error);
            CHECK(rep.stages[1].ok == (exit == "0"));
            if (exit == "5") CHECK_THAT(rep.stages[1].error, ContainsSubstring("kicad-cli pcb drc failed (exit 5)"));
        }
    }

    SECTION("The open count of KiCad replaces the count of the program in the stage and in the report") {
        // The program counts one open connection, because the track of SIG divides the pour in its own model of the board.
        for (const int opens : {0, 2}) {
            const auto fx = make_pour_refill_fixture(true);
            const auto pcb = read_kicad_pcb(fx.pcb);
            NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
            RoutingPlanRunnerOptions ropt;
            ropt.base_options.grid_um = 200;
            ropt.native = &native;
            ropt.kicad_cli_command = fixed_program("open" + std::to_string(opens), opens ? "\"GND\", \"SIG\"" : "", "", "0");
            const auto rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
            REQUIRE(rep.stages.size() == 2);
            INFO(rep.stages[1].error);
            CHECK(rep.stages[0].after.unrouted_connections == 1);
            CHECK(rep.stages[1].ok == (opens == 0));
            CHECK(rep.stages[1].after.unrouted_connections == opens);
            CHECK(rep.stages[1].after.connections_routed == rep.stages[1].after.connections - opens);
            CHECK(rep.final_metrics.unrouted_connections == opens);
            CHECK(rep.result.connections_routed == rep.result.connections - opens);
        }
    }

    SECTION("A repair must not add an internal violation even when the plan permits existing errors") {
        // SIG crosses the pour on F.Cu. The repair can move it to B.Cu, where it runs near a switching trace.
        // The repair search omits the quiet zone. The check of the complete result must enforce it.
        auto fx = make_pour_refill_fixture(false);
        Net sw;
        sw.name = "SW";
        fx.board.nets.push_back(sw);
        fx.board.fixed_wires.push_back({fx.board.net_index("SW"), 1, 200, {{11000, -4000}, {11000, -8000}}, true});
        fx.pcb.insert(fx.pcb.rfind(')'), R"((net 3 "SW")
 (segment (start 11 4) (end 11 8) (width 0.2) (layer "B.Cu") (net 3)))");
        const auto pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_kicad;
        auto plan = make_route_and_refill_verify_plan();
        std::get<VerifyStageParams>(plan.stages.back().params).require_zero_drc = false;
        const auto repaired = RoutingPlanRunner(ropt).run(fx.board, plan);
        for (const auto& error : repaired.validation_errors) UNSCOPED_INFO(error.format());
        REQUIRE(repaired.stages.size() == 2);
        INFO(repaired.stages[1].error);
        REQUIRE(repaired.stages[1].ok);
        REQUIRE_THAT(repaired.stages[1].note, ContainsSubstring("repaired in"));

        auto& tap = ropt.base_options.sense_taps.emplace_back();
        tap.net = "SIG";
        tap.sense_pin = "S1:1";
        auto& rule = tap.quiet_keep_away.emplace_back();
        rule.net = "SW";
        rule.min_clearance_um = 1800;
        rule.adjacent_layer_guard = false;
        REQUIRE_FALSE(verify_routes(fx.board, repaired.result, ropt.base_options).empty());
        const auto rejected = RoutingPlanRunner(ropt).run(fx.board, plan);
        for (const auto& error : rejected.validation_errors) UNSCOPED_INFO(error.format());
        REQUIRE(rejected.stages.size() == 2);
        INFO(rejected.stages[1].note);
        CHECK(rejected.stages[0].ok);
        CHECK_FALSE(rejected.stages[1].ok);
        CHECK_THAT(rejected.stages[1].error, ContainsSubstring("repair failed after 2 rounds"));
        CHECK(verify_routes(fx.board, rejected.result, ropt.base_options).empty());
    }

    SECTION("The repair does not change a protected net") {
        // The first program gives an error on the net SIG. The second gives an open pour that the track of SIG crosses.
        for (const bool open_pour : {false, true})
            for (const bool protect : {false, true}) {
                const auto fx = make_pour_refill_fixture(false);
                const auto pcb = read_kicad_pcb(fx.pcb);
                NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
                RoutingPlanRunnerOptions ropt;
                ropt.base_options.grid_um = 200;
                ropt.native = &native;
                ropt.kicad_cli_command = fixed_program("protect" + std::to_string(2 * open_pour + protect), open_pour ? "\"GND\"" : "",
                                                       open_pour ? "" : "\"SIG\"", "0");
                auto plan = make_route_and_refill_verify_plan();
                RouteStageParams second;
                second.net_patterns = {"SIG"};
                if (protect) second.protect_nets = {"SIG"};
                plan.stages.insert(plan.stages.begin() + 1, {"route_again", PlanStageKind::Route, true, true, false, second});
                const auto rep = RoutingPlanRunner(ropt).run(fx.board, plan);
                for (const auto& e : rep.validation_errors) UNSCOPED_INFO(e.format());
                REQUIRE(rep.stages.size() == 3);
                INFO("open pour " << open_pour << ", protect " << protect << ": " << rep.stages[2].error);
                CHECK_FALSE(rep.stages[2].ok);
                CHECK_THAT(rep.stages[2].error, ContainsSubstring(protect     ? "repair failed after 0 rounds"
                                                                      : open_pour ? "repair failed after 2 rounds"
                                                                                  : "repair failed after 1 round"));
            }
    }

    SECTION("A missing count in the KiCad report is not a pass") {
        const auto fx = make_pour_refill_fixture(false);
        const auto pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.native = &native;
        ropt.kicad_cli_command = write_script("incomplete", R"SH(#!/bin/sh
if [ "$1" = version ]; then echo 10.0.9; exit 0; fi
while [ "$1" != --output ]; do shift; done
echo '{"kicad_version":"10.0.9","coordinate_units":"mm","ignored_checks":[],"violations":[]}' > "$2"
)SH");
        const auto rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
        REQUIRE(rep.stages.size() == 2);
        CHECK_FALSE(rep.stages.back().ok);
        CHECK_THAT(rep.stages.back().error, ContainsSubstring("unconnected_items"));
    }

    SECTION("A KiCad list that can be cut short is not a pass") {
        struct Case { const char* list; int entries; const char* text; bool ok; };
        for (const Case& c : {Case{"unconnected_items", 499, "499 open connections", false},
                              Case{"unconnected_items", 498, "", true},
                              Case{"violations", 199, "199 findings of the type 'clearance'", false}}) {
            const auto fx = make_pour_refill_fixture(true);
            const auto pcb = read_kicad_pcb(fx.pcb);
            NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
            RoutingPlanRunnerOptions ropt;
            ropt.base_options.grid_um = 200;
            ropt.native = &native;
            const std::string body = R"PY(#!/usr/bin/env python3
import json, sys
if sys.argv[1] == "version":
    print("10.0.9")
    sys.exit(0)
report = {"kicad_version": "10.0.9", "coordinate_units": "mm", "ignored_checks": [], "unconnected_items": [], "violations": []}
report["@LIST@"] = [{"type": "clearance", "severity": "error", "items": []}] * @COUNT@
json.dump(report, open(sys.argv[sys.argv.index("--output") + 1], "w"))
)PY";
            ropt.kicad_cli_command = write_script(
                std::string("full-") + c.list + std::to_string(c.entries),
                replace_all(replace_all(body, "@LIST@", c.list), "@COUNT@", std::to_string(c.entries)));
            auto plan = make_route_and_refill_verify_plan();
            std::get<VerifyStageParams>(plan.stages.back().params).min_routed_ratio = 0.0;
            const auto rep = RoutingPlanRunner(ropt).run(fx.board, plan);
            REQUIRE(rep.stages.size() == 2);
            INFO(c.list << " " << c.entries << ": " << rep.stages.back().error);
            CHECK(rep.stages.back().ok == c.ok);
            CHECK_THAT(rep.stages.back().error, ContainsSubstring(c.text));
        }
    }

    SECTION("A KiCad report that does not prove a pass fails the stage") {
        const std::string item = R"({"description": "Track [SIG] on F.Cu", "pos": {"x": 1.0, "y": 2.0}, "uuid": "u"})";
        auto finding = [&](const std::string& fields, const std::string& items) {
            return "{" + fields + ", \"description\": \"d\", \"items\": [" + items + "]}";
        };
        const std::string error = R"("type": "clearance", "severity": "error")";
        const std::string warning = R"("type": "clearance", "severity": "warning")";
        struct Case {
            std::string name, violations, opens, fields, text;  // an empty text: the stage passes
        };
        const std::string fields = R"("coordinate_units": "mm", "ignored_checks": [])";
        const std::string full = R"(] * 199 + [)";
        const std::vector<Case> cases = {
            {"no-findings", "", "", fields, ""},
            {"one-warning", finding(warning, item + "," + item), "", fields, ""},
            {"excluded-warning", finding(warning + R"(, "excluded": true, "comment": "c")", item), "", fields, ""},
            {"other-check-ignored", "", "", R"("coordinate_units": "mm", "ignored_checks": [{"key": "silk_overlap"}])", ""},
            {"opens-ignored", "", "", R"("coordinate_units": "mm", "ignored_checks": [{"key": "unconnected_items"}])",
             "ignores 'unconnected_items'"},
            {"no-ignored-checks", "", "", R"("coordinate_units": "mm")", "ignored_checks"},
            {"mils", "", "", R"("coordinate_units": "mils", "ignored_checks": [])", "the unit 'mils'"},
            {"no-units", "", "", R"("ignored_checks": [])", "coordinate_units"},
            {"no-severity", finding(R"("type": "clearance")", item), "", fields, "severity"},
            {"number-severity", finding(R"("type": "clearance", "severity": 2)", item), "", fields, "severity"},
            {"case-severity", finding(R"("type": "clearance", "severity": "Error")", item), "", fields, "severity 'Error'"},
            {"exclusion-severity", finding(R"("type": "clearance", "severity": "exclusion")", item), "", fields,
             "severity 'exclusion'"},
            {"no-type", finding(R"("severity": "warning")", item), "", fields, "'type'"},
            {"null-finding", "None", "", fields, "'type'"},
            {"null-open", "", "None", fields, "'type'"},
            {"no-items", R"({"type": "clearance", "severity": "warning"})", "", fields, "'items'"},
            {"no-position", finding(warning, R"({"description": "d"})"), "", fields, "'pos'"},
            {"text-position", finding(warning, R"({"description": "d", "pos": {"x": "1", "y": 2}})"), "", fields, "'x'"},
            {"199-warnings", finding(warning, item) + full, "", fields, "199 findings of the type 'clearance'"},
            {"198-warnings", finding(warning, item) + R"(] * 198 + [)", "", fields, ""},
            {"mixed", finding(warning, item) + R"(] * 198 + [)" + finding(error, item), "", fields,
             "199 findings of the type 'clearance'"},
        };
        const std::string body = R"PY(#!/usr/bin/env python3
import json, sys
true = True
if sys.argv[1] == "version":
    print("10.0.9")
    sys.exit(0)
report = {"kicad_version": "10.0.9", "unconnected_items": [@OPENS@], "violations": [@VIOLATIONS@], @FIELDS@}
if "@INPUT@" and "--save-board" in sys.argv:  # the second call checks the routed board
    report["violations"] = []
json.dump(report, open(sys.argv[sys.argv.index("--output") + 1], "w"))
)PY";
        auto run = [&](const Case& c, bool only_input, bool zero_drc) {
            const auto fx = make_pour_refill_fixture(true);
            const auto pcb = read_kicad_pcb(fx.pcb);
            NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
            RoutingPlanRunnerOptions ropt;
            ropt.base_options.grid_um = 200;
            ropt.native = &native;
            std::string script = replace_all(replace_all(body, "@OPENS@", c.opens), "@VIOLATIONS@", c.violations);
            script = replace_all(replace_all(script, "@FIELDS@", c.fields), "@INPUT@", only_input ? "1" : "");
            ropt.kicad_cli_command = write_script(c.name, script);
            auto plan = make_route_and_refill_verify_plan();
            auto& verify = std::get<VerifyStageParams>(plan.stages.back().params);
            verify.min_routed_ratio = 0.0;
            verify.require_zero_drc = zero_drc;
            return RoutingPlanRunner(ropt).run(fx.board, plan);
        };
        for (const auto& c : cases) {
            const auto rep = run(c, false, true);
            REQUIRE(rep.stages.size() == 2);
            INFO(c.name << ": " << rep.stages.back().error);
            CHECK(rep.stages.back().ok == c.text.empty());
            CHECK_THAT(rep.stages.back().error, ContainsSubstring(c.text));
            CHECK((rep.verdict == PlanVerdict::CompleteClean) == c.text.empty());
        }
        const Case input{"input-199-warnings", finding(warning, item) + full, "", fields, ""};
        const auto cut = run(input, true, true);
        CHECK_FALSE(cut.stages.back().ok);
        CHECK_THAT(cut.stages.back().error, ContainsSubstring("for the input board, KiCad lists 199 findings"));
        CHECK(run(input, true, false).stages.back().ok);
        CHECK(run(input, false, false).stages.back().ok);
    }

    SECTION("A failing kicad-cli process is reported cleanly") {
        const std::string fake_fail = write_script("kicad-fail", "#!/bin/sh\necho bad >&2\nexit 2\n");
        const auto fx = make_pour_refill_fixture(false);
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_fail;

        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        CHECK_FALSE(rep.stages[1].ok);
        CHECK_THAT(rep.stages[1].error, ContainsSubstring("kicad-cli version failed"));
    }
}

TEST_CASE("A failed zone refill rollback restores the net selection of the last passing board",
          "[plan_contract][item365][item387]") {
    RefillTestDir folder;
    const std::string fake_kicad = write_executable_script(folder.path, "kicad-fake-selection", kFakeKiCad1009Script);
    const std::string unselected_note = "1 nets not selected (--only-nets, --only-parts): left as they are";

    auto make_two_refill_plan = [](const std::string& second_route_id) {
        RoutingPlan plan;
        plan.name = "refill_selection_rollback";
        RouteStageParams rp_gnd;
        rp_gnd.net_patterns = {"GND"};
        rp_gnd.max_iterations = 10;
        VerifyStageParams vp_first;
        vp_first.require_zero_drc = true;
        vp_first.min_routed_ratio = 0.0;
        vp_first.refill_zones = true;
        RouteStageParams rp_sig;
        rp_sig.net_patterns = {"SIG"};
        rp_sig.max_iterations = 10;
        VerifyStageParams vp_second = vp_first;
        vp_second.min_routed_ratio = 1.0;
        plan.stages = {
            {"route_gnd", PlanStageKind::Route, true, true, false, rp_gnd},
            {"verify_first", PlanStageKind::Verify, true, true, false, vp_first},
            {second_route_id, PlanStageKind::Route, true, true, false, rp_sig},
            {"verify_second", PlanStageKind::Verify, true, true, false, vp_second},
        };
        return plan;
    };

    auto register_custom_sig_handler = [](RoutingPlanRunner& runner, const std::string& stage_id) {
        runner.set_stage_id_handler(stage_id, [](const PlanStage&, PlanStageContext& ctx) {
            ctx.options.only_nets = {"SIG"};
            const int sig = ctx.board.net_index("SIG");
            REQUIRE(sig >= 0);
            if (ctx.result.nets.size() < ctx.board.nets.size()) ctx.result.nets.resize(ctx.board.nets.size());
            // Route around P2 on F.Cu so the track clears GND copper while still crossing the F.Cu pour.
            ctx.result.nets[static_cast<std::size_t>(sig)].wires.push_back(
                {0, 250.0, {{10000.0, -1500.0}, {18400.0, -1500.0}, {18400.0, -10500.0}, {10000.0, -10500.0}}});
            ctx.has_routed = true;
            return PlanStageOutcome{};
        });
    };

    SECTION("Built-in route stage rollback restores nets_not_selected and the unselected-net note") {
        const auto fx = make_pour_refill_fixture(true);  // B.Cu blocked so second refill fails
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_kicad;

        auto plan = make_two_refill_plan("route_sig");
        RoutingPlan base_plan = plan;
        base_plan.stages.resize(2);
        const PlanExecutionReport before = RoutingPlanRunner(ropt).run(fx.board, base_plan);
        REQUIRE(before.validation_errors.empty());
        REQUIRE(before.stages.size() == 2);
        REQUIRE(before.stages[0].ok);
        REQUIRE(before.stages[1].ok);
        REQUIRE(before.result.nets_not_selected == 1);
        REQUIRE(std::find(before.result.notes.begin(), before.result.notes.end(), unselected_note) !=
                before.result.notes.end());

        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(fx.board, plan);
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        REQUIRE(rep.stages.size() == 4);
        CHECK(rep.stages[0].ok);
        CHECK(rep.stages[1].ok);
        CHECK(rep.stages[2].ok);
        CHECK_FALSE(rep.stages[2].rolled_back);
        CHECK_FALSE(rep.stages[3].ok);
        CHECK(rep.stages[3].rolled_back);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        CHECK(read_kicad_pcb(rep.native_pcb_text).segments_on_net("SIG").empty());
        CHECK(rep.result.nets_not_selected == 1);
        CHECK(std::find(rep.result.notes.begin(), rep.result.notes.end(), unselected_note) != rep.result.notes.end());
        CHECK(rep.result.notes == before.result.notes);
    }

    SECTION("Custom route handler rollback restores nets_not_selected and the unselected-net note") {
        const auto fx = make_pour_refill_fixture(true);  // B.Cu blocked so second refill fails
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_kicad;

        auto plan = make_two_refill_plan("route_sig_custom");
        RoutingPlanRunner runner(ropt);
        register_custom_sig_handler(runner, "route_sig_custom");
        const PlanExecutionReport rep = runner.run(fx.board, plan);
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        REQUIRE(rep.stages.size() == 4);
        CHECK(rep.stages[0].ok);
        CHECK(rep.stages[1].ok);
        CHECK(rep.stages[2].ok);
        CHECK_FALSE(rep.stages[2].rolled_back);
        CHECK_FALSE(rep.stages[3].ok);
        CHECK(rep.stages[3].rolled_back);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        CHECK(read_kicad_pcb(rep.native_pcb_text).segments_on_net("SIG").empty());
        CHECK(rep.result.nets_not_selected == 1);
        CHECK(std::find(rep.result.notes.begin(), rep.result.notes.end(), unselected_note) != rep.result.notes.end());
    }

    SECTION("Passing second refill preserves both selections and reports zero unselected nets") {
        const bool custom_handler = GENERATE(false, true);
        const auto fx = make_pour_refill_fixture(false);  // B.Cu open so second refill repairs and passes
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;
        ropt.kicad_cli_command = fake_kicad;

        const std::string second_id = custom_handler ? "route_sig_custom" : "route_sig";
        auto plan = make_two_refill_plan(second_id);
        RoutingPlanRunner runner(ropt);
        if (custom_handler) register_custom_sig_handler(runner, second_id);
        const PlanExecutionReport rep = runner.run(fx.board, plan);
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        REQUIRE(rep.stages.size() == 4);
        CHECK(rep.stages[0].ok);
        CHECK(rep.stages[1].ok);
        CHECK(rep.stages[2].ok);
        CHECK_FALSE(rep.stages[2].rolled_back);
        CHECK(rep.stages[3].ok);
        CHECK_FALSE(rep.stages[3].rolled_back);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK(rep.final_metrics.unrouted_connections == 0);
        CHECK(rep.result.nets_not_selected == 0);
        CHECK(std::none_of(rep.result.notes.begin(), rep.result.notes.end(),
                           [](const std::string& n) { return n.find("nets not selected") != std::string::npos; }));
        const KiCadPcb final_pcb = read_kicad_pcb(rep.native_pcb_text);
        const auto sig_segs = final_pcb.segments_on_net("SIG");
        CHECK(std::any_of(sig_segs.begin(), sig_segs.end(), [](const KiCadSegment* s) { return s->layer == "B.Cu"; }));
    }
}

TEST_CASE("verify refill_zones matches live KiCad 10.0.9 refill and DRC", "[plan_contract][item365][live_kicad]") {
    // Check whether KiCad 10.0.9 is installed in this environment.
    const bool require_live = std::getenv("KR_REQUIRE_LIVE") && std::string(std::getenv("KR_REQUIRE_LIVE")) == "1";
    const auto fx_probe = make_pour_refill_fixture(false);
    const KiCadPcb pcb_probe = read_kicad_pcb(fx_probe.pcb);
    NativePlanInputs probe_native{pcb_probe, KiCadDesignRules{}, TeardropOptions{}, fx_probe.pro, {}};
    RoutingPlanRunnerOptions probe_opt;
    probe_opt.base_options.grid_um = 200;
    probe_opt.base_options.threads = 1;
    probe_opt.native = &probe_native;
    RoutingPlan probe_plan;
    VerifyStageParams pvp;
    pvp.min_routed_ratio = 0.0;
    pvp.refill_zones = true;
    probe_plan.stages = {{"probe", PlanStageKind::Verify, true, true, false, pvp}};
    const auto probe_rep = RoutingPlanRunner(probe_opt).run(fx_probe.board, probe_plan);
    const bool have_kicad_1009 =
        probe_rep.checker_versions.count("kicad-cli") && probe_rep.checker_versions.at("kicad-cli").rfind("10.0.9", 0) == 0;
    if (!have_kicad_1009) {
        if (require_live) FAIL("KR_REQUIRE_LIVE=1 but KiCad 10.0.9 kicad-cli is unavailable: " << (probe_rep.stages.empty() ? (probe_rep.validation_errors.empty() ? std::string("no stages") : probe_rep.validation_errors[0].format()) : probe_rep.stages[0].error));
        SKIP("KiCad 10.0.9 kicad-cli not installed");
    }

    SECTION("Live KiCad 10.0.9 detects divided ground pour, repairs SIG to B.Cu, and agrees with separate DRC") {
        const auto fx = make_pour_refill_fixture(false);
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;

        const PlanExecutionReport rep1 = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
        REQUIRE(rep1.validation_errors.empty());
        INFO(rep1.stages[1].note << " | " << rep1.stages[1].error);
        REQUIRE(rep1.stages[1].ok);
        CHECK(rep1.verdict == PlanVerdict::CompleteClean);
        check_separate_refill(rep1, fx.pro);
        CHECK(rep1.final_metrics.unrouted_connections == 0);
        CHECK(rep1.final_metrics.drc_violations == 0);
        CHECK(rep1.checker_versions.at("kicad-cli") == "10.0.9");
        CHECK(rep1.native_pcb_text.find("(filled_polygon") != std::string::npos);

        // Determinism across 1, 4 and 16 threads (compare routed copper geometry).
        for (int th : {4, 16}) {
            ropt.base_options.threads = th;
            const PlanExecutionReport repn = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
            REQUIRE(repn.stages[1].ok);
            CHECK(repn.final_metrics.unrouted_connections == rep1.final_metrics.unrouted_connections);
            CHECK(repn.final_metrics.vias == rep1.final_metrics.vias);
            CHECK(repn.final_metrics.track_um_quantized == rep1.final_metrics.track_um_quantized);
        }

        // End-to-end CLI check: write refilled --pcb-out and verify --plan-report records kicad-cli 10.0.9.
        RefillTestDir folder;
        const auto& cdir = folder.path;
        auto put = [&](const std::string& name, const std::string& content) {
            std::ofstream f(cdir / name, std::ios::binary | std::ios::trunc);
            REQUIRE(f.good());
            f.write(content.data(), static_cast<std::streamsize>(content.size()));
            return (cdir / name).string();
        };
        const std::string dsn_p = put("b.dsn", fx.dsn);
        const std::string pcb_p = put("b.kicad_pcb", fx.pcb);
        put("b.kicad_pro", fx.pro);
        const std::string plan_p = put("p.json", serialize_routing_plan_json(make_route_and_refill_verify_plan()));
        const std::string ses_out = (cdir / "out.ses").string();
        const std::string pcb_out = (cdir / "out.kicad_pcb").string();
        const std::string prep_out = (cdir / "plan_report.json").string();
        std::ostringstream cout, cerr;
        const int rc = run_cli({"--input", dsn_p, "--output", ses_out, "--pcb-in", pcb_p, "--pcb-out", pcb_out,
                                "--plan", plan_p, "--plan-report", prep_out, "--grid-um", "200", "--threads", "1"},
                               cout, cerr);
        INFO(cout.str() << cerr.str());
        REQUIRE(rc == kExitOk);
        std::ifstream prf(prep_out, std::ios::binary);
        const std::string pr_json((std::istreambuf_iterator<char>(prf)), {});
        CHECK_THAT(pr_json, ContainsSubstring("\"kicad-cli\": \"10.0.9\""));
        CHECK_THAT(pr_json, ContainsSubstring("\"verdict\": \"complete-clean\""));
        std::ifstream pof(pcb_out, std::ios::binary);
        const std::string po_txt((std::istreambuf_iterator<char>(pof)), {});
        CHECK(po_txt.find("(filled_polygon") != std::string::npos);
    }

    SECTION("A project that ignores the open connections does not pass, and the plan does not change the project") {
        for (const std::string severity : {"ignore", "warning"}) {
            const auto fx = make_pour_refill_fixture(true);
            const std::string rules = R"("design_settings":{)";
            REQUIRE(fx.pro.find(rules) != std::string::npos);
            const std::string project =
                replace_all(fx.pro, rules, rules + R"("rule_severities":{"unconnected_items":")" + severity + R"("},)");
            const auto pcb = read_kicad_pcb(fx.pcb);
            NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, project, {}};
            RoutingPlanRunnerOptions ropt;
            ropt.base_options.grid_um = 200;
            ropt.native = &native;
            auto plan = make_route_and_refill_verify_plan();
            plan.stages.erase(plan.stages.begin());  // SIG stays open
            const auto rep = RoutingPlanRunner(ropt).run(fx.board, plan);
            REQUIRE(rep.stages.size() == 1);
            INFO(severity << ": " << rep.stages[0].error);
            CHECK_FALSE(rep.stages[0].ok);
            CHECK(rep.verdict == PlanVerdict::Incomplete);
            CHECK_THAT(rep.stages[0].error,
                       ContainsSubstring(severity == "ignore" ? "ignores 'unconnected_items'" : "1 open"));
            CHECK(native.project == project);
        }
    }

    SECTION("KiCad 10.0.9 prints the characters of an escaped net name, and the repair finds the net") {
        auto fx = make_pour_refill_fixture(false);
        rename_net(fx, "GND");
        const auto pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.native = &native;
        const auto rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
        REQUIRE(rep.stages.size() == 2);
        INFO(rep.stages[1].note << " | " << rep.stages[1].error);
        CHECK(rep.stages[1].ok);
        CHECK_THAT(rep.stages[1].note, ContainsSubstring("repaired in"));
        check_separate_refill(rep, fx.pro);
    }

    SECTION("A permitted open is still in the route and plan counts") {
        const auto fx = make_pour_refill_fixture(true);
        const auto pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.native = &native;
        auto plan = make_route_and_refill_verify_plan();
        std::get<VerifyStageParams>(plan.stages.back().params).min_routed_ratio = 0.0;
        const auto rep = RoutingPlanRunner(ropt).run(fx.board, plan);
        REQUIRE(rep.stages.size() == 2);
        REQUIRE(rep.stages.back().ok);
        CHECK(rep.final_metrics.unrouted_connections == 1);
        check_separate_refill(rep, fx.pro);
    }

    SECTION("Live KiCad 10.0.9 unrepairable divided ground pour reports the same open count as separate KiCad DRC") {
        const auto fx = make_pour_refill_fixture(true);  // B.Cu blocked by keepout
        const KiCadPcb pcb = read_kicad_pcb(fx.pcb);
        NativePlanInputs native{pcb, KiCadDesignRules{}, TeardropOptions{}, fx.pro, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.grid_um = 200;
        ropt.base_options.threads = 1;
        ropt.native = &native;

        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(fx.board, make_route_and_refill_verify_plan());
        for (const auto& ve : rep.validation_errors) UNSCOPED_INFO("ve: " << ve.format());
        REQUIRE(rep.validation_errors.empty());
        INFO(rep.stages[1].note << " | " << rep.stages[1].error);
        CHECK_FALSE(rep.stages[1].ok);
        CHECK_THAT(rep.stages[1].error, ContainsSubstring("1 open") && ContainsSubstring("repair failed"));
        check_separate_refill(rep, fx.pro);
        CHECK(rep.final_metrics.unrouted_connections == 1);
        CHECK(rep.checker_versions.at("kicad-cli") == "10.0.9");
        CHECK(rep.verdict == PlanVerdict::Incomplete);
    }
}
#endif

TEST_CASE("item366: routing plan serializes, validates, executes and rolls back driver-to-receiver length matching",
          "[plan_contract][item366]") {
    // 1. Round-trip serialization and validation of driver/receivers/max_diff fields.
    RoutingPlan plan;
    plan.name = "drv_rx_plan";
    LengthMatchStageParams lp;
    PlanLengthMatchGroupSpec grp;
    grp.name = "clk_tree";
    grp.driver = "U1-1";
    grp.receivers = {"U2-1", "U3-1"};
    grp.max_diff_mm = 0.25;
    lp.groups.push_back(grp);
    plan.stages = {{"match", PlanStageKind::LengthMatch, true, true, false, lp}};

    const std::string json = serialize_routing_plan_json(plan);
    CHECK_THAT(json, ContainsSubstring("\"driver\": \"U1-1\""));
    CHECK_THAT(json, ContainsSubstring("\"max_diff_mm\": 0.25"));
    const auto parsed = parse_routing_plan_json(json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);

    CHECK_THROWS_WITH(serialize_plugin_routing_plan_json(plan),
                      ContainsSubstring("driver-to-receiver length groups"));

    // receivers without driver is rejected.
    RoutingPlan bad_plan = plan;
    std::get<LengthMatchStageParams>(bad_plan.stages[0].params).groups[0].driver.clear();
    const auto errs = validate_routing_plan(bad_plan);
    CHECK(has_error_at(errs, "stages[0].params.groups[0].receivers", "driver"));

    // 2. Native stage execution on a 2-branch board: clean pass and clean rollback on impossible limit.
    constexpr const char* kBranchPcb = R"pcb((kicad_pcb
      (version 20260206) (generator "pcbnew") (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net 0 "") (net 1 "CLK")
      (gr_rect (start 0 0) (end 50 40) (stroke (width 0.1)) (layer "Edge.Cuts"))
      (footprint "Test:FP" (layer "F.Cu") (at 0 0) (property "Reference" "U1")
        (pad "1" smd rect (at 5 15) (size 0.3 0.3) (layers "F.Cu") (net 1 "CLK")))
      (footprint "Test:FP" (layer "F.Cu") (at 0 0) (property "Reference" "U2")
        (pad "1" smd rect (at 35 15) (size 0.3 0.3) (layers "F.Cu") (net 1 "CLK")))
      (footprint "Test:FP" (layer "F.Cu") (at 0 0) (property "Reference" "U3")
        (pad "1" smd rect (at 15 29) (size 0.3 0.3) (layers "F.Cu") (net 1 "CLK")))
    ))pcb";
    Board board;
    board.layers = {{"F.Cu"}, {"B.Cu"}};
    board.default_width = 200.0;
    board.default_clearance = 200.0;
    board.boundaries = {{{0, -40000}, {50000, -40000}, {50000, 0}, {0, 0}}};
    board.vias.push_back({"Via_Default", 450.0, 200.0, 0, 1});
    Net clk_net;
    clk_net.name = "CLK";
    clk_net.pads = {0, 1, 2};
    clk_net.width = 200.0;
    clk_net.clearance = 200.0;
    clk_net.via = 0;
    board.nets.push_back(std::move(clk_net));
    auto add_pad = [&](std::string ref, Vec2 pos) {
        Pad p;
        p.ref = std::move(ref);
        p.pin = "1";
        p.net = 0;
        p.pos = pos;
        p.copper.push_back({0, Shape::polygon({{pos.x - 150, pos.y - 150}, {pos.x + 150, pos.y - 150},
                                               {pos.x + 150, pos.y + 150}, {pos.x - 150, pos.y + 150}})});
        board.pads.push_back(std::move(p));
    };
    add_pad("U1", {5000, -15000});
    add_pad("U2", {35000, -15000});
    add_pad("U3", {15000, -29000});
    const KiCadPcb pcb = read_kicad_pcb(kBranchPcb);
    NativePlanInputs inputs{pcb, {}, {}, {}};

    RouterOptions ropt;
    RouteResult copper;
    copper.nets.resize(1);
    copper.nets[0].wires.push_back({0, 200.0, {{5000, -15000}, {15000, -15000}}});
    copper.nets[0].wires.push_back({0, 200.0, {{15000, -15000}, {35000, -15000}}});
    copper.nets[0].wires.push_back({0, 200.0, {{15000, -15000}, {15000, -29000}}});

    PlanStageContext ctx{board, ropt, copper, true, 0};
    std::string text = pcb.raw_text;
    std::set<std::string> keep;
    PlanStageOutcome out;
    apply_native_stage({"route", PlanStageKind::Route, true, true, false, RouteStageParams{}},
                       ctx, inputs, keep, text, out);
    apply_native_stage(plan.stages[0], ctx, inputs, keep, text, out);
    CHECK_THAT(out.note, ContainsSubstring("clk_tree meanders="));
    CHECK(verify_routes(board, copper, ropt).empty());
    CHECK(krtest::copper_connected(board, copper, 0));

    // Impossible target in a full RoutingPlanRunner triggers clean rollback.
    RoutingPlanRunnerOptions runner_opts;
    runner_opts.native = &inputs;
    RoutingPlanRunner runner(runner_opts);
    RoutingPlan rb_plan;
    LengthMatchStageParams bad_lp = lp;
    bad_lp.groups[0].target_mm = 10.0;  // shorter than existing 30 mm branch -> cannot shorten
    rb_plan.stages = {
        {"seed", PlanStageKind::Route, true, true, false, RouteStageParams{}},
        {"match", PlanStageKind::LengthMatch, true, true, false, bad_lp},
    };
    runner.set_stage_id_handler("seed", [&](const PlanStage&, PlanStageContext& sctx) {
        sctx.result = copper;
        sctx.has_routed = true;
        return PlanStageOutcome{};
    });
    const auto rep = runner.run(board, rb_plan);
    REQUIRE(rep.stages.size() == 2);
    CHECK_FALSE(rep.ok);
    CHECK(rep.stages[1].rolled_back);
    CHECK(rep.final_metrics.drc_violations == 0);
    CHECK(krtest::copper_connected(board, rep.result, 0));

    // Mode/unit mismatch: time_matching=true with max_diff_mm is rejected by validate_native_plan.
    RoutingPlan mismatch_plan = plan;
    std::get<LengthMatchStageParams>(mismatch_plan.stages[0].params).time_matching = true;
    const auto mm_rep = runner.run(board, mismatch_plan);
    CHECK(has_error_at(mm_rep.validation_errors, "stages[0].params.groups[0]", "matching mode"));
}

TEST_CASE("RouteStageParams inherits CLI wide_batch and max_iterations unless explicit in JSON",
          "[routing_plan][handover]") {
    const std::string implicit_json = R"({
        "schema_version": 1,
        "stages": [
            {"id": "route_main", "stage": "route", "enabled": true, "params": {}}
        ]
    })";
    const PlanParseResult parsed_imp = parse_routing_plan_json(implicit_json);
    REQUIRE(parsed_imp.ok);
    REQUIRE(parsed_imp.plan.stages.size() == 1);
    const auto& rp_imp = std::get<RouteStageParams>(parsed_imp.plan.stages[0].params);
    CHECK_FALSE(rp_imp.wide_batch_explicit);
    CHECK_FALSE(rp_imp.max_iterations_explicit);

    const std::string explicit_json = R"({
        "schema_version": 1,
        "stages": [
            {"id": "route_main", "stage": "route", "enabled": true,
             "params": {"wide_batch": false, "max_iterations": 7}}
        ]
    })";
    const PlanParseResult parsed_exp = parse_routing_plan_json(explicit_json);
    REQUIRE(parsed_exp.ok);
    const auto& rp_exp = std::get<RouteStageParams>(parsed_exp.plan.stages[0].params);
    CHECK(rp_exp.wide_batch_explicit);
    CHECK(rp_exp.max_iterations_explicit);
    CHECK_FALSE(rp_exp.wide_batch);
    CHECK(rp_exp.max_iterations == 7);

    // Run a board with multi-zone pour connectivity and verify both execution and CLI inheritance.
    Board b;
    b.name = "plan_inherit";
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.default_width = 200;
    b.default_clearance = 200;
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 12000}, {0, 12000}}};
    b.vias.push_back({"Via", 600, 300, 0, 1});
    {
        Net n;
        n.name = "GND";
        n.via = 0;
        b.nets.push_back(std::move(n));
    }
    {
        Net n;
        n.name = "SIG";
        n.via = 0;
        b.nets.push_back(std::move(n));
    }
    auto add_p = [&](int net, const char* ref, const char* pin, Vec2 pos, int layer) {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({layer, Shape::rect(pos.x - 300, pos.y - 300, pos.x + 300, pos.y + 300)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(p));
        b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    };
    add_p(0, "U1", "1", {4000, 6000}, 1);
    add_p(0, "U2", "1", {16000, 6000}, 1);
    add_p(1, "U3", "1", {4000, 3000}, 0);
    add_p(1, "U4", "1", {16000, 3000}, 0);
    Plane pl;
    pl.net = 0;
    pl.layer = 1;
    pl.outline = {{1000, 1000}, {19000, 1000}, {19000, 11000}, {1000, 11000}};
    b.planes.push_back(pl);

    RoutingPlanRunnerOptions ropt;
    ropt.base_options.grid_um = 250;
    ropt.base_options.threads = 1;
    ropt.base_options.wide_batch = true;
    ropt.base_options.max_iterations = 5;
    ropt.base_options.skip_nets = {"GND"};
    const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(b, parsed_imp.plan);
    REQUIRE(rep.stages.size() == 1);
    CHECK(rep.stages[0].ok);
    CHECK(rep.final_metrics.unrouted_connections == 1);
    CHECK(rep.verdict == PlanVerdict::Incomplete);
    CHECK(rep.final_metrics.drc_violations == 0);
}

TEST_CASE("Item 92 lockstep route params round-trip in pipeline and plugin plans", "[routing_plan]") {
    RoutingPlan plan = make_default_autoroute_plan();
    auto& route = std::get<RouteStageParams>(plan.stages[0].params);
    route.bus_corridors = true;
    route.guide_layers = {"User.Drawings", "User.1"};
    route.guide_mode = "hard";
    route.place_mode = "missing";
    route.place_rounds = 6;
    route.floorplan = "floorplan.json";

    const std::string pipe_json = serialize_routing_plan_json(plan);
    CHECK_THAT(pipe_json, ContainsSubstring("\"bus_corridors\": true"));
    CHECK_THAT(pipe_json, ContainsSubstring("\"guide_layers\": [\"User.Drawings\", \"User.1\"]"));
    CHECK_THAT(pipe_json, ContainsSubstring("\"guide_mode\": \"hard\""));
    CHECK_THAT(pipe_json, ContainsSubstring("\"place_mode\": \"missing\""));
    CHECK_THAT(pipe_json, ContainsSubstring("\"place_rounds\": 6"));
    CHECK_THAT(pipe_json, ContainsSubstring("\"floorplan\": \"floorplan.json\""));

    const PlanParseResult pipe_parsed = parse_routing_plan_json(pipe_json);
    REQUIRE(pipe_parsed.ok);
    CHECK(pipe_parsed.plan == plan);
    CHECK(serialize_routing_plan_json(pipe_parsed.plan) == pipe_json);

    const std::string plugin_json = serialize_plugin_routing_plan_json(plan);
    CHECK_THAT(plugin_json, ContainsSubstring("\"bus_corridors\": true"));
    CHECK_THAT(plugin_json, ContainsSubstring("\"guide_layers\": [\"User.Drawings\", \"User.1\"]"));
    CHECK_THAT(plugin_json, ContainsSubstring("\"guide_mode\": \"hard\""));
    CHECK_THAT(plugin_json, ContainsSubstring("\"place_mode\": \"missing\""));
    CHECK_THAT(plugin_json, ContainsSubstring("\"place_rounds\": 6"));
    CHECK_THAT(plugin_json, ContainsSubstring("\"floorplan\": \"floorplan.json\""));

    const PlanParseResult plugin_parsed = parse_routing_plan_json(plugin_json);
    REQUIRE(plugin_parsed.ok);
    bool found_route = false;
    for (const PlanStage& st : plugin_parsed.plan.stages) {
        if (st.kind != PlanStageKind::Route) continue;
        found_route = true;
        const auto& rp = std::get<RouteStageParams>(st.params);
        CHECK(rp.bus_corridors);
        CHECK(rp.guide_layers == std::vector<std::string>{"User.Drawings", "User.1"});
        CHECK(rp.guide_mode == "hard");
        CHECK(rp.place_mode == "missing");
        CHECK(rp.place_rounds == 6);
        CHECK(rp.floorplan == "floorplan.json");
    }
    CHECK(found_route);

    // Backward compatibility: schema_version=1 plugin plans omitting the new route options still parse cleanly.
    const char* legacy_plugin_json = R"({
      "schema_version": 1,
      "kind": "hyperroute_routing_plan",
      "preset": "standard",
      "gates": {
        "single_verdict": true,
        "improvement_gate": false,
        "rollback_on_regression": false,
        "zero_new_drc": true
      },
      "stages": [
        {
          "id": "route",
          "enabled": true,
          "options": {
            "wide_batch": false,
            "parallel_astar": false,
            "global_route": false,
            "portfolio": 1,
            "threads": 0,
            "max_iterations": 40,
            "incremental": true
          }
        }
      ]
    })";
    const PlanParseResult legacy_res = parse_routing_plan_json(legacy_plugin_json);
    REQUIRE(legacy_res.ok);
    const auto& lrp = std::get<RouteStageParams>(legacy_res.plan.stages[0].params);
    CHECK_FALSE(lrp.bus_corridors);
    CHECK(lrp.guide_layers.empty());
    CHECK(lrp.guide_mode == "soft");
    CHECK(lrp.place_mode == "off");
    CHECK(lrp.place_rounds == 4);
    CHECK(lrp.floorplan.empty());
}

TEST_CASE("Item 92 route param validation rejects invalid guide and placement fields", "[routing_plan]") {
    RoutingPlan bad = make_default_autoroute_plan();
    auto& route = std::get<RouteStageParams>(bad.stages[0].params);
    route.guide_layers = {"F.Cu"};
    route.guide_mode = "invalid";
    route.place_mode = "off";
    route.place_rounds = 25;
    route.floorplan = "fp.json";

    const auto errs = validate_routing_plan(bad);
    CHECK(has_error_at(errs, "stages[0].params.guide_layers[0]", "User.*"));
    CHECK(has_error_at(errs, "stages[0].params.guide_mode", "soft"));
    CHECK(has_error_at(errs, "stages[0].params.place_rounds", "[1, 20]"));
    CHECK(has_error_at(errs, "stages[0].params.floorplan", "place_mode='off'"));

    route.place_mode = "bogus";
    route.floorplan.clear();
    const auto errs2 = validate_routing_plan(bad);
    CHECK(has_error_at(errs2, "stages[0].params.place_mode", "off"));
}

TEST_CASE("Item 92 RoutingPlanRunner forwards bus_corridors and User.* guide polylines", "[routing_plan]") {
    const std::string pcb_with_guide =
        "(kicad_pcb (version 20240108) (generator pcbnew)\n"
        "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) (40 \"Dwgs.User\" user \"User.Drawings\"))\n"
        "  (net 0 \"\") (net 1 \"CLK\") (net 2 \"DATA\")\n"
        "  (gr_line (start 1 2) (end 11 2) (layer \"User.Drawings\") (stroke (width 0.2) (type solid)))\n"
        ")\n";
    const auto pcb = read_kicad_pcb(pcb_with_guide);
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    RoutingPlanRunner runner(options);

    RoutingPlan plan;
    RouteStageParams rp;
    rp.bus_corridors = true;
    rp.guide_layers = {"User.Drawings"};
    rp.guide_mode = "hard";
    plan.stages = {
        {"route", PlanStageKind::Route, true, false, false, rp},
    };
    const PlanExecutionReport rep = runner.run(bare_plan_board(), plan);
    REQUIRE(rep.validation_errors.empty());
    REQUIRE(rep.stages.size() == 1);
    CHECK(rep.stages[0].executed);
}

TEST_CASE("The grid follows physical layer directions in both thread modes", "[routing_plan][item909]") {
    struct Channel {
        const char* preferred;
        const char* other;
        int dx, dy;
    };
    for (const auto& channel : {Channel{"H", "V", 1, 0}, Channel{"V", "H", 0, 1},
                                Channel{"45", "135", 1, 1}, Channel{"135", "45", -1, 1},
                                Channel{"ANY", "V", 1, 0}}) {
        CAPTURE(channel.preferred);
        BoardSpec spec;
        spec.w = spec.h = 20000;
        const double dx = 6000.0 * channel.dx, dy = 6000.0 * channel.dy;
        spec.comps = {{"TP1", "A", 10000 - dx, 10000 - dy}, {"TP1", "B", 10000 + dx, 10000 + dy}};
        spec.nets = {{"SIG", {"A-1", "B-1"}}};
        const Board board = read_dsn(make_dsn(spec));
        for (int preferred : {0, 1}) {
            CAPTURE(preferred);
            RouterOptions options;
            options.threads = 1;
            options.grid_um = 200;
            options.global_route = true;
            options.global_min_cells = 1;
            if (std::string_view(channel.preferred) == "ANY") options.layer_direction_cost = 3;
            options.router_profile = LayerDirectionProfile::project();
            options.router_profile->set_direction(layer_name(preferred, 2) + "=" + channel.preferred);
            options.router_profile->set_direction(layer_name(1 - preferred, 2) + "=" + channel.other);
            const auto result = route_board(board, options);
            REQUIRE(verify_routes(board, result, options).empty());
            REQUIRE(copper_connected(board, result, 0));
            double aligned = 0, total = 0;
            for (const auto& wire : result.nets[0].wires) {
                REQUIRE(wire.layer == preferred);
                for (std::size_t i = 1; i < wire.pts.size(); ++i) {
                    const auto step = wire.pts[i] - wire.pts[i - 1];
                    total += std::hypot(step.x, step.y);
                    if (step.x * channel.dy == step.y * channel.dx) aligned += std::hypot(step.x, step.y);
                }
            }
            // Each 1600 um through pad can absorb 800 um of the centre-to-centre span.
            CHECK(total >= std::hypot(2 * dx, 2 * dy) - 1600);
            CHECK(aligned >= 0.99 * total);
            options.threads = 4;
            const auto parallel = route_board(board, options);
            CHECK(render_ses(board, result) == render_ses(board, parallel));
            CHECK(result.expansions == parallel.expansions);
        }
    }
}

TEST_CASE("A saved project profile changes the route and rejects absent copper", "[routing_plan][item909]") {
    BoardSpec spec;
    spec.layers = 4;
    spec.comps = {{"TP1", "A", 4000, 5000}, {"TP1", "B", 16000, 5000}};
    spec.nets = {{"SIG", {"A-1", "B-1"}}};
    const auto board = read_dsn(make_dsn(spec));
    auto plan = make_default_autoroute_plan();
    plan.stages.resize(1);
    const auto initial = RoutingPlanRunner().run(board, plan);
    REQUIRE(initial.ok);
    plan.router_profile = LayerDirectionProfile::project(R"({
        "via_weight":1.25, "off_axis_penalty":2,
        "avoidance":{"F.Cu":5,"In2.Cu":4,"B.Cu":3},
        "directions":{"In1.Cu":"H"}
    })");
    const auto parsed = parse_routing_plan_json(serialize_routing_plan_json(plan));
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan == plan);
    const auto report = RoutingPlanRunner().run(board, parsed.plan);
    REQUIRE(report.ok);
    REQUIRE(copper_connected(board, report.result, 0));
    REQUIRE(verify_routes(board, report.result, {}).empty());
    REQUIRE_FALSE(report.result.nets[0].wires.empty());
    for (const auto& wire : report.result.nets[0].wires) CHECK(wire.layer == 1);
    CHECK(render_ses(board, initial.result) != render_ses(board, report.result));
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);
    RouterOptions options;
    options.router_profile = plan.router_profile;
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(make_default_autoroute_plan(), options), std::invalid_argument);
    const auto two = make_simple_2layer_board();
    CHECK_THROWS_AS(route_board(two, options), std::invalid_argument);
    CHECK(has_error_at(RoutingPlanRunner().run(two, plan).validation_errors, "router_profile"));
    KiCadPcb pcb;
    std::vector<PlanValidationError> errors;
    validate_native_plan(board, plan, NativePlanInputs{pcb, {}, {}, {}}, 0, errors);
    CHECK(has_error_at(errors, "router_profile"));
}

TEST_CASE("Plan and standalone routing profiles use one strict schema", "[routing_plan][item909]") {
    const auto plan = serialize_routing_plan_json(make_default_autoroute_plan());
    const auto typo = parse_routing_plan_json("{\"router_profiel\":{}," + plan.substr(1));
    REQUIRE_FALSE(typo.ok);
    CHECK(has_error_at(typo.errors, "router_profiel", "router_profile"));
    for (const std::string bad : {"null", "[]", R"({"speed":2})", R"({"off_axis_penalty":true})",
                                  R"({"via_weight":0})", R"({"via_weight":101})", R"({"via_weight":1e100})",
                                  R"({"via_weight":1,"via_weight":2})", R"({"off_axis_penalty":-1})",
                                  R"({"off_axis_penalty":101})", R"({"avoidance":{"B.Cu":0.5}})",
                                  R"({"avoidance":{"B.Cu":101}})", R"({"directions":{"In31.Cu":"V"}})",
                                  R"({"directions":{"In01.Cu":"V"}})", R"({"directions":{"F.Cu":45}})",
                                  R"({"directions":{"F.Cu":"v"}})", R"({"directions":{"F.Cu":"H "}})"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(LayerDirectionProfile::project(bad), std::invalid_argument);
        CHECK_FALSE(parse_routing_plan_json("{\"router_profile\":" + bad + "," + plan.substr(1)).ok);
    }
    auto profile = LayerDirectionProfile::project(R"({"via_weight":0.01,"off_axis_penalty":0,"avoidance":{"B.Cu":100}})");
    profile.bind(make_simple_2layer_board());
    CHECK(profile.steps(1).cost[0] == 100);
    CHECK(profile.via_cost(100) == 1);
    CHECK_THROWS_AS(profile.via_cost(1e20), std::invalid_argument);
}

TEST_CASE("Via weight controls escape from an avoided layer with four active workers", "[routing_plan][item909]") {
    BoardSpec spec;
    spec.w = 30000;
    spec.h = 22000;
    for (int i = 0; i < 4; ++i) {
        const double y = 3500.0 + i * 5000;
        const auto id = std::to_string(i);
        spec.comps.push_back({"SMD1", "A" + id, 4000, y});
        spec.comps.push_back({"SMD1", "B" + id, 26000, y});
        spec.nets.push_back({"SIG" + id, {"A" + id + "-1", "B" + id + "-1"}});
    }
    const auto board = read_dsn(make_dsn(spec));
    RouterOptions opt;
    opt.grid_um = 200;
    opt.via_cost = 10;
    opt.cleanup = false;
    opt.escape_planner = false;
    for (bool expensive : {true, false}) {
        CAPTURE(expensive);
        opt.router_profile = LayerDirectionProfile::project(expensive
            ? R"({"via_weight":100,"avoidance":{"F.Cu":4},"directions":{"B.Cu":"H"}})"
            : R"({"via_weight":0.1,"avoidance":{"F.Cu":4},"directions":{"B.Cu":"H"}})");
        opt.threads = 1;
        const auto serial = route_board(board, opt);
        opt.threads = 4;
        const auto parallel = route_board(board, opt);
        REQUIRE(serial.workers == 1);
        REQUIRE(parallel.workers == 4);
        CHECK(render_ses(board, serial) == render_ses(board, parallel));
        CHECK(serial.expansions == parallel.expansions);
        for (const auto* result : {&serial, &parallel}) {
            CHECK(verify_routes(board, *result, opt).empty());
            for (int i = 0; i < 4; ++i) {
                REQUIRE(copper_connected(board, *result, i));
                CHECK(result->nets[i].vias.size() == (expensive ? 0u : 2u));
            }
        }
    }
}

TEST_CASE("Teardrop settings survive native and plugin plan exchange", "[862][routing_plan]") {
    const auto plan = [](const std::string& settings) {
        return parse_routing_plan_json(R"({"schema_version":1,"stages":[{"stage":"route"},
            {"stage":"cleanup_hygiene","params":{"teardrops":true,"teardrop_options":)" + settings + "}}]}");
    };
    const auto parsed = plan(R"({"style":"Arc","adjust_to_fit":true,"net_allowlist":["A","B"],
                                 "region_bbox_um":[1,2,3,4],"best_width_ratio":0.9})");
    REQUIRE(parsed.ok);
    const auto options = std::get<CleanupHygieneStageParams>(parsed.plan.stages.back().params).teardrop_options;
    for (const auto& text : {serialize_routing_plan_json(parsed.plan), serialize_plugin_routing_plan_json(parsed.plan)}) {
        auto replay = parse_routing_plan_json(text);
        REQUIRE(replay.ok);
        bool found = false;
        for (const auto& stage : replay.plan.stages)
            if (const auto* cp = std::get_if<CleanupHygieneStageParams>(&stage.params)) {
                CHECK(cp->teardrop_options == options);
                found = true;
            }
        CHECK(found);
    }
    for (const auto* bad : {R"({"unknown":1})", R"({"style":null})", R"({"style":"arc,allow_on_high_speed=yes"})",
                            R"({"net_allowlist":[{}]})", R"({"a=b":true})", "true"})
        CHECK_FALSE(plan(bad).ok);
}
