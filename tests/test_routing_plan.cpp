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

    SECTION("all 7 stage kinds with custom handlers for native-only stages, disabled stage skip, and in-place cleanup") {
        const Board board = make_4layer_plane_board();
        RoutingPlan plan;
        plan.name = "all-adapters";

        PlanStage ap{"auto_planes", PlanStageKind::AutoPlanes, true, true, false,
                     AutoPlanesStageParams{{}, 0.0, {}, true, true}};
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
        CHECK(has_error_at(bad.validation_errors, "stages[0].params.allow_split_planes"));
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
        // Full-height copper keepout on In1.Cu splitting the planned GND plane into left & right islands.
        s.extra_structure =
            "    (keepout \"plane_split\" (polygon In1.Cu 0  17500 -100  18500 -100  18500 20100  17500 20100))\n";
        const Board board = read_dsn(make_dsn(s));

        const RoutingPlan plan = make_power_plane_autoroute_plan({"GND:In1.Cu"}, 0.0, {}, true);
        const PlanExecutionReport rep = RoutingPlanRunner(opt).run(board, plan);
        CHECK_FALSE(rep.ok);
        CHECK(rep.verdict == PlanVerdict::Incomplete);
        CHECK(rep.final_metrics.unrouted_connections == 1);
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
