// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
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

    SECTION("all 7 built-in stage adapters, disabled stage skip, and post-route cleanup") {
        const Board board = make_4layer_plane_board();
        RoutingPlan plan;
        plan.name = "all-adapters";

        PlanStage ap{"auto_planes", PlanStageKind::AutoPlanes, true, true, false,
                     AutoPlanesStageParams{{}, 0.0, {}, false, true}};
        PlanStage esc{"escape", PlanStageKind::Escape, true, true, false,
                      EscapeStageParams{true, true, {"S1"}, {"Default"}}};
        PlanStage dp{"diff_pairs", PlanStageKind::DiffPairs, true, true, false, DiffPairsStageParams{}};
        PlanStage disabled{"disabled_stage", PlanStageKind::LengthMatch, false, true, false, LengthMatchStageParams{}};

        RouteStageParams rp;
        rp.net_patterns = {"DATA*", "GND", "+3V3", "+5V", "NONEXISTENT_NET"};
        rp.protect_nets = {};
        rp.incremental = IncrementalMode::Off;
        PlanStage rt{"route", PlanStageKind::Route, true, true, false, rp};

        PlanStage lm{"length_match", PlanStageKind::LengthMatch, true, true, false, LengthMatchStageParams{}};
        PlanStage cl{"cleanup_hygiene", PlanStageKind::CleanupHygiene, true, true, false,
                     CleanupHygieneStageParams{true, true, false, false}};
        PlanStage vf{"verify", PlanStageKind::Verify, true, false, false, VerifyStageParams{true, 1.0, false}};

        plan.stages = {ap, esc, dp, disabled, rt, lm, cl, vf};
        REQUIRE(validate_routing_plan(plan).empty());

        // Start with cleanup disabled in base_options so cleanup_hygiene runs its live post-route cleanup pass.
        RoutingPlanRunnerOptions ropt;
        ropt.base_options.cleanup = false;
        ropt.threads_override = 1;
        const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(board, plan);

        REQUIRE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::CompleteClean);
        CHECK(rep.stages_skipped == 1);
        CHECK(rep.stages_executed == 7);
        CHECK(rep.stages[3].skipped);
        CHECK(rep.stages[3].note == "disabled");
        CHECK(rep.stages[6].note == "applied cleanup pass");
        CHECK(rep.final_metrics.drc_violations == 0);
    }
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
                // Place an extra legal via on net 0 far from other nets, or override DRC to 0 to isolate via gate.
                RoutedVia v;
                v.padstack = 0;
                v.pos = {2000.0, 2000.0};
                ctx.result.nets[0].vias.push_back(v);
                PlanStageOutcome out;
                out.drc_violations_override = 0;
                return out;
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
                PlanStageOutcome out;
                out.drc_violations_override = 0;
                return out;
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
