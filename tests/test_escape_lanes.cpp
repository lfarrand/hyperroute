// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Step R6 (plan item 55): unit, stress, invariance, and determinism tests for
// directional escape lanes and ordered bus fan-outs (--escape-lanes).
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "clear_path_recovery.hpp"
#include "fixtures.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/escape_lanes.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "kr/via_spans.hpp"

using namespace kr;
using krtest::copper_connected;

namespace {

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream o;
    write_ses(o, b, r, "out.ses", "in.dsn");
    return o.str();
}

int total_vias(const RouteResult& r) {
    int v = 0;
    for (const auto& nr : r.nets) v += static_cast<int>(nr.vias.size());
    return v;
}

double total_track_um(const RouteResult& r) {
    double s = 0.0;
    for (const auto& nr : r.nets)
        for (const auto& w : nr.wires)
            for (std::size_t i = 0; i + 1 < w.pts.size(); ++i) s += norm(w.pts[i + 1] - w.pts[i]);
    return s;
}

void check_all_routed_connected(const Board& b, const RouteResult& r, bool existing = false) {
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (r.nets[ni].connections > 0 && r.nets[ni].complete()) {
            INFO("net " << b.nets[ni].name);
            CHECK(copper_connected(b, r, static_cast<int>(ni), existing));
        }
    }
}

// Build a synthetic DSN with a regular N x N SMD BGA at the center and 4 peripheral
// breakout rows around the perimeter. Supports optional power planes and custom pitch/via.
struct BgaFixtureSpec {
    int n = 6;
    double pitch_um = 1000.0;
    double pad_dia_um = 400.0;
    double via_dia_um = 450.0;
    double via_drill_um = 200.0;
    double width_um = 150.0;
    double clearance_um = 125.0;
    int layers = 4;
    std::vector<int> power_layers;
    double board_w = 34000.0;
    double board_h = 34000.0;
    bool with_via = true;
    std::string extra_structure;
    bool swap_bus_pairs = true;
    bool locked_net = false;
};

std::string make_bga_dsn(const BgaFixtureSpec& s) {
    std::ostringstream o;
    o << "(pcb bga_test.dsn\n"
      << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"test\"))\n"
      << "  (resolution um 10)\n  (unit um)\n  (structure\n";
    for (int l = 0; l < s.layers; ++l) {
        const bool is_pwr =
            std::find(s.power_layers.begin(), s.power_layers.end(), l) != s.power_layers.end();
        o << "    (layer " << krtest::layer_name(l, s.layers) << " (type " << (is_pwr ? "power" : "signal")
          << ") (property (index " << l << ")))\n";
    }
    o << "    (boundary (path pcb 0  0 0  " << s.board_w << " 0  " << s.board_w << " " << s.board_h << "  0 "
      << s.board_h << "  0 0))\n";
    const std::string via_name = "Via[0-" + std::to_string(s.layers - 1) + "]_" +
                                 std::to_string(static_cast<int>(s.via_dia_um)) + ":" +
                                 std::to_string(static_cast<int>(s.via_drill_um)) + "_um";
    if (s.with_via) o << "    (via \"" << via_name << "\")\n";
    o << "    (rule (width " << s.width_um << ") (clearance " << s.clearance_um << "))\n";
    o << s.extra_structure << "  )\n  (placement\n";

    const double cx = s.board_w * 0.5;
    const double cy = s.board_h * 0.5;
    if (s.locked_net) o << "    (component TP_IMG (place L1 2000 1400 front 0) (place L2 7000 1400 front 0))\n";
    o << "    (component BGA_IMG (place U1 " << cx << " " << cy << " front 0))\n";

    // Place peripheral single-pin breakout targets on all 4 sides matching each BGA ball's quadrant.
    struct TargetPin {
        std::string ref;
        std::string bga_pin;
        double x = 0.0, y = 0.0;
    };
    std::vector<TargetPin> targets;
    const double half = 0.5 * (s.n - 1) * s.pitch_um;

    std::vector<std::pair<int, int>> side_balls[4];
    for (int r = 0; r < s.n; ++r) {
        for (int c = 0; c < s.n; ++c) {
            const double dx = c * s.pitch_um - half;
            const double dy = r * s.pitch_um - half;
            int side = 0;
            if (std::abs(dx) >= std::abs(dy)) side = dx >= 0 ? 0 : 1;
            else side = dy >= 0 ? 2 : 3;
            side_balls[side].push_back({c, r});
        }
    }

    int tp_id = 1;
    for (int side = 0; side < 4; ++side) {
        auto& balls = side_balls[side];
        const bool horiz = (side == 0 || side == 1);
        std::stable_sort(balls.begin(), balls.end(), [&](const auto& a, const auto& b) {
            const int ka = horiz ? a.second : a.first;
            const int kb = horiz ? b.second : b.first;
            if (ka != kb) return ka < kb;
            return horiz ? (a.first < b.first) : (a.second < b.second);
        });
        // Optional pairwise inversion to exercise bus exit ordering on BGA quadrants too.
        if (s.swap_bus_pairs) {
            for (std::size_t i = 0; i + 1 < balls.size(); i += 2) std::swap(balls[i], balls[i + 1]);
        }
        const int m = static_cast<int>(balls.size());
        const double span = 22000.0;
        const double step = m > 1 ? span / static_cast<double>(m - 1) : 0.0;
        for (int i = 0; i < m; ++i) {
            const auto [c, r] = balls[static_cast<std::size_t>(i)];
            const double coord = (horiz ? cy : cx) - 0.5 * span + i * step;
            double tx = cx, ty = cy;
            if (side == 0) { tx = s.board_w - 2500.0; ty = coord; }
            else if (side == 1) { tx = 2500.0; ty = coord; }
            else if (side == 2) { tx = coord; ty = s.board_h - 2500.0; }
            else { tx = coord; ty = 2500.0; }
            const std::string ref = "TP" + std::to_string(tp_id++);
            const std::string pin = "R" + std::to_string(r) + "C" + std::to_string(c);
            targets.push_back({ref, pin, tx, ty});
            o << "    (component TP_IMG (place " << ref << " " << tx << " " << ty << " front 0))\n";
        }
    }

    o << "  )\n  (library\n    (image BGA_IMG";
    for (int r = 0; r < s.n; ++r)
        for (int c = 0; c < s.n; ++c) {
            const double px = c * s.pitch_um - half;
            const double py = r * s.pitch_um - half;
            o << " (pin BGAPad R" << r << "C" << c << " " << px << " " << py << ")";
        }
    o << ")\n    (image TP_IMG (pin TPPad 1 0 0))\n";
    o << "    (padstack BGAPad (shape (circle F.Cu " << s.pad_dia_um << ")) (attach off))\n";
    o << "    (padstack TPPad";
    for (int l = 0; l < s.layers; ++l) o << " (shape (circle " << krtest::layer_name(l, s.layers) << " 600))";
    o << " (attach off))\n";
    o << "    (padstack \"" << via_name << "\"";
    for (int l = 0; l < s.layers; ++l)
        o << " (shape (circle " << krtest::layer_name(l, s.layers) << " " << s.via_dia_um << "))";
    o << " (attach off))\n  )\n  (network\n";
    if (s.locked_net) o << "    (net LOCK (pins L1-1 L2-1))\n";
    for (std::size_t i = 0; i < targets.size(); ++i) {
        o << "    (net \"N" << i << "\" (pins U1-" << targets[i].bga_pin << " " << targets[i].ref << "-1))\n";
    }
    o << "  )\n  (wiring\n";
    if (s.locked_net) o << "    (wire (path F.Cu 300 2000 1400 7000 1400) (net LOCK))\n";
    o << "  )\n)\n";
    return o.str();
}

// Build a dual-connector multi-row bus header fixture: J1 on the left and J2 on the right,
// each with `cols` columns x `rows` rows, either SMD or THT, with configurable bus
// permutation (e.g., interleaved/swapped pairs or reversed rows) so bus exit inversions
// are measurable.
struct BusHeaderSpec {
    int rows = 8;
    int cols = 2;
    double pitch_x_um = 1270.0;
    double pitch_y_um = 1270.0;
    double pad_dia_um = 500.0;
    double via_dia_um = 450.0;
    double via_drill_um = 200.0;
    double width_um = 150.0;
    double clearance_um = 125.0;
    int layers = 4;
    std::vector<int> power_layers;
    bool tht = false;
    bool scramble_pairs = true;
    double span_x_um = 36000.0;
    std::string extra_structure;
};

std::string make_bus_header_dsn(const BusHeaderSpec& s) {
    const double conn_h = (s.rows - 1) * s.pitch_y_um;
    const double board_w = s.span_x_um + 16000.0;
    const double board_h = std::max(18000.0, conn_h + 10000.0);
    const double x_left = 7000.0;
    const double x_right = board_w - 7000.0;
    const double cy = board_h * 0.5;
    const double hx = 0.5 * (s.cols - 1) * s.pitch_x_um;
    const double hy = 0.5 * (s.rows - 1) * s.pitch_y_um;

    std::ostringstream o;
    o << "(pcb bus_header.dsn\n"
      << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"test\"))\n"
      << "  (resolution um 10)\n  (unit um)\n  (structure\n";
    for (int l = 0; l < s.layers; ++l) {
        const bool is_pwr =
            std::find(s.power_layers.begin(), s.power_layers.end(), l) != s.power_layers.end();
        o << "    (layer " << krtest::layer_name(l, s.layers) << " (type " << (is_pwr ? "power" : "signal")
          << ") (property (index " << l << ")))\n";
    }
    o << "    (boundary (path pcb 0  0 0  " << board_w << " 0  " << board_w << " " << board_h << "  0 " << board_h
      << "  0 0))\n";
    const std::string via_name = "Via[0-" + std::to_string(s.layers - 1) + "]_" +
                                 std::to_string(static_cast<int>(s.via_dia_um)) + ":" +
                                 std::to_string(static_cast<int>(s.via_drill_um)) + "_um";
    o << "    (via \"" << via_name << "\")\n";
    o << "    (rule (width " << s.width_um << ") (clearance " << s.clearance_um << "))\n";
    o << s.extra_structure << "  )\n  (placement\n"
      << "    (component CONN (place J1 " << x_left << " " << cy << " front 0))\n"
      << "    (component CONN (place J2 " << x_right << " " << cy << " front 0))\n"
      << "  )\n  (library\n    (image CONN";

    int pin_num = 1;
    for (int r = 0; r < s.rows; ++r)
        for (int c = 0; c < s.cols; ++c) {
            o << " (pin ConnPad " << pin_num++ << " " << (c * s.pitch_x_um - hx) << " " << (r * s.pitch_y_um - hy)
              << ")";
        }
    o << ")\n    (padstack ConnPad";
    if (s.tht) {
        for (int l = 0; l < s.layers; ++l)
            o << " (shape (circle " << krtest::layer_name(l, s.layers) << " " << s.pad_dia_um << "))";
    } else {
        o << " (shape (circle F.Cu " << s.pad_dia_um << "))";
    }
    o << " (attach off))\n    (padstack \"" << via_name << "\"";
    for (int l = 0; l < s.layers; ++l)
        o << " (shape (circle " << krtest::layer_name(l, s.layers) << " " << s.via_dia_um << "))";
    o << " (attach off))\n  )\n  (network\n";

    // Build pin pairs J1 -> J2. When scramble_pairs is true, reverse adjacent row pairs
    // and alternate columns so naive geometric fan-out incurs many bus inversions.
    int net_id = 0;
    for (int r = 0; r < s.rows; ++r) {
        const int r2 = (s.scramble_pairs && (r % 2 == 0) && (r + 1 < s.rows)) ? (r + 1)
                       : (s.scramble_pairs && (r % 2 == 1))                   ? (r - 1)
                                                                              : r;
        for (int c = 0; c < s.cols; ++c) {
            const int c2 = s.scramble_pairs ? (s.cols - 1 - c) : c;
            const int p1 = r * s.cols + c + 1;
            const int p2 = r2 * s.cols + c2 + 1;
            o << "    (net \"BUS_" << net_id++ << "\" (pins J1-" << p1 << " J2-" << p2 << "))\n";
        }
    }
    o << "  )\n  (wiring\n  )\n)\n";
    return o.str();
}

}  // namespace

TEST_CASE("escape lanes: helper inversions and preferred signal layers", "[escape_lanes]") {
    CHECK(std::string(escape_region_kind_name(EscapeRegionKind::BgaArray)) == "bga");
    CHECK(std::string(escape_region_kind_name(EscapeRegionKind::ConnectorBus)) == "connector");
    CHECK(std::string(escape_region_kind_name(EscapeRegionKind::IrregularSkipped)) == "irregular_skipped");

    CHECK(count_bus_inversions({}) == 0);
    CHECK(count_bus_inversions({100.0, 200.0, 300.0}) == 0);
    CHECK(count_bus_inversions({300.0, 200.0, 100.0}) == 3);
    CHECK(count_bus_inversions({200.0, 100.0, 400.0, 300.0}) == 2);
    CHECK(count_bus_inversions({100.0, 100.0005, 100.0}) == 0);  // within 1 nm tolerance

    Board b;
    CHECK(preferred_signal_layers(b, 1, 0).empty());

    // 6-layer stackup: F.Cu (sig), In1.Cu (pwr), In2.Cu (sig), In3.Cu (sig), In4.Cu (pwr), B.Cu (sig)
    b.layers = {
        {"F.Cu", false},   {"In1.Cu", true},  {"In2.Cu", false},
        {"In3.Cu", false}, {"In4.Cu", true},  {"B.Cu", false},
    };
    const auto horiz = preferred_signal_layers(b, 1, 0);
    const auto vert = preferred_signal_layers(b, 0, 1);
    REQUIRE(horiz.size() == 4);
    REQUIRE(vert.size() == 4);
    // Power layers 1 and 4 are never chosen as signal escape layers.
    CHECK(std::find(horiz.begin(), horiz.end(), 1) == horiz.end());
    CHECK(std::find(horiz.begin(), horiz.end(), 4) == horiz.end());
    // Horizontal prefers even absolute layer indices (0=F.Cu, 2=In2.Cu); vertical prefers odd (3=In3.Cu, 5=B.Cu).
    CHECK(horiz[0] == 0);
    CHECK(horiz[1] == 2);
    CHECK(vert[0] == 3);
    CHECK(vert[1] == 5);

    // Return-plane adjacency tie-break when a copper pour sits on layer 1 of an all-signal 4L board.
    Board b4;
    b4.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
    Plane p;
    p.layer = 3;  // plane on B.Cu makes In2.Cu (2, horizontal) adjacent to return plane
    b4.planes.push_back(p);
    const auto h4 = preferred_signal_layers(b4, 1, 0);
    REQUIRE(h4.size() == 4);
    CHECK(h4[0] == 2);  // In2.Cu: horizontal + adjacent to return plane on layer 3
    CHECK(h4[1] == 0);  // F.Cu: horizontal, not adjacent to layer 3

    // All-power fallback returns all layers deterministically.
    Board bp;
    bp.layers = {{"P0", true}, {"P1", true}};
    CHECK(preferred_signal_layers(bp, 1, 0) == std::vector<int>({0, 1}));
}

TEST_CASE("escape lanes: regular 6x6 BGA on 4L and 6L stackups", "[escape_lanes]") {
    BgaFixtureSpec spec;
    spec.n = 6;
    spec.layers = 4;
    const Board b4 = read_dsn(make_bga_dsn(spec));

    RouterOptions opt;
    opt.edge_clearance_um = 300.0;
    opt.grid_um = 100.0;
    opt.escape_lanes = true;
    opt.threads = 1;

    const EscapeLanePlan standalone = plan_directional_escape_lanes(b4, opt);
    REQUIRE(standalone.report.enabled);
    CHECK(standalone.report.regions_bga == 1);
    CHECK(standalone.report.regions_connector == 0);
    CHECK(standalone.report.pads_escaped >= 28);  // outer ring (20) + inner rings
    CHECK(standalone.report.escape_vias > 0);
    // Outer ring uses 0 vias, so vias < pads_escaped.
    CHECK(standalone.report.escape_vias < standalone.report.pads_escaped);

    const RouteResult r1 = route_board(b4, opt);
    CHECK(r1.escape_lanes.enabled);
    CHECK(r1.escape_lanes.regions_bga == 1);
    CHECK(r1.escape_lanes.pads_escaped >= 28);
    CHECK(r1.escape_lanes.pads_used > 0);
    CHECK(r1.connections_routed == r1.connections);
    CHECK(verify_routes(b4, r1, opt).empty());
    check_all_routed_connected(b4, r1);

    // Determinism: 1t == 8t byte-identical SES and identical counts/expansions.
    RouterOptions opt8 = opt;
    opt8.threads = 8;
    const RouteResult r8 = route_board(b4, opt8);
    CHECK(r1.expansions == r8.expansions);
    CHECK(r1.connections_routed == r8.connections_routed);
    CHECK(total_vias(r1) == total_vias(r8));
    CHECK(render_ses(b4, r1) == render_ses(b4, r8));

    // 6-layer stackup with dedicated power planes on In1.Cu (1) and In4.Cu (4):
    // escape lanes must skip power layers and route cleanly.
    BgaFixtureSpec spec6 = spec;
    spec6.layers = 6;
    spec6.power_layers = {1, 4};
    const Board b6 = read_dsn(make_bga_dsn(spec6));
    const RouteResult r6 = route_board(b6, opt);
    CHECK(r6.escape_lanes.regions_bga == 1);
    CHECK(r6.escape_lanes.pads_escaped >= 28);
    CHECK(std::find(r6.escape_lanes.layers_used.begin(), r6.escape_lanes.layers_used.end(), 1) ==
          r6.escape_lanes.layers_used.end());
    CHECK(std::find(r6.escape_lanes.layers_used.begin(), r6.escape_lanes.layers_used.end(), 4) ==
          r6.escape_lanes.layers_used.end());
    CHECK(r6.connections_routed == r6.connections);
    CHECK(verify_routes(b6, r6, opt).empty());
    check_all_routed_connected(b6, r6);
}

TEST_CASE("escape lanes: a later route stage can plan a previously skipped BGA", "[escape_lanes][routing_plan]") {
    BgaFixtureSpec spec;
    spec.n = 4;
    spec.pitch_um = 500;
    spec.pad_dia_um = 300;
    spec.width_um = 80;
    spec.clearance_um = 70;
    spec.via_dia_um = 500;
    spec.via_drill_um = 250;
    spec.locked_net = true;
    const Board b = read_dsn(make_bga_dsn(spec));
    RoutingPlanRunnerOptions options;
    auto& opt = options.base_options;
    opt.escape_lanes = true;
    opt.grid_um = 50;
    opt.repair_rounds = 0;
    opt.hole_clearance_um = 70;
    opt.hole_to_hole_um = 100;
    options.threads_override = 1;
    RoutingPlanRunner runner(options);
    RouteStageParams lock;
    lock.max_iterations = 1;
    lock.net_patterns = {"LOCK"};
    RouteStageParams balls;
    balls.max_iterations = 1;
    balls.net_patterns = {"N*"};
    RoutingPlan plan;
    plan.stages = {{"lock", PlanStageKind::Route, true, true, false, lock},
                   {"again", PlanStageKind::Route, true, true, false, lock}};
    const auto skipped = runner.run(b, plan);
    REQUIRE(skipped.stages_executed == 2);
    REQUIRE(skipped.result.escape_lanes.regions.size() == 1);
    CHECK(skipped.result.escape_lanes.regions_irregular_skipped == 1);
    CHECK(skipped.result.escape_lanes.regions.front().skip_reason == "too_few_routable");
    CHECK(verify_routes(b, skipped.result, opt).empty());
    check_all_routed_connected(b, skipped.result, true);

    plan.stages = {{"balls", PlanStageKind::Route, true, true, false, balls}};
    const auto one = runner.run(b, plan);
    REQUIRE(one.validation_errors.empty());
    REQUIRE(one.result.escape_lanes.regions_bga == 1);
    REQUIRE(one.result.escape_lanes.pads_escaped > 0);

    plan.stages.insert(plan.stages.begin(), {"lock", PlanStageKind::Route, true, true, false, lock});
    // Inspect U1 with no selected balls, then exclude all the nets.
    plan.stages.push_back({"again", PlanStageKind::Route, true, true, false, lock});
    lock.protect_nets = {"LOCK"};
    plan.stages.push_back({"empty", PlanStageKind::Route, true, true, false, lock});
    plan.stages.push_back({"rejected", PlanStageKind::Route, true, true, false, balls});
    runner.set_stage_id_handler("rejected", [](const PlanStage&, PlanStageContext& ctx) {
        ctx.result.escape_lanes = {};
        PlanStageOutcome outcome;
        outcome.ok = false;
        return outcome;
    });
    const auto split = runner.run(b, plan);
    REQUIRE(split.validation_errors.empty());
    REQUIRE(split.stages_executed == 5);
    REQUIRE(split.stages_rolled_back == 1);
    CHECK(split.stages[3].expansions == 0);
    CHECK(split.stages.back().rolled_back);
    CHECK(render_ses(b, split.result) == render_ses(b, one.result));
    CHECK(split.total_expansions == one.total_expansions);
    CHECK(verify_routes(b, split.result, opt).empty());
    check_all_routed_connected(b, split.result, true);
    const auto& lanes = split.result.escape_lanes;
    REQUIRE(lanes.regions.size() == 1);
    CHECK(lanes.regions_bga == 1);
    CHECK(lanes.regions_irregular_skipped == 0);
    CHECK(lanes.regions.front().negotiable);
    CHECK(lanes.regions.front().skip_reason.empty());
    CHECK(lanes.pads_escaped == one.result.escape_lanes.pads_escaped);
    CHECK(lanes.pads_used == 0);
    CHECK(lanes.layers_used == one.result.escape_lanes.layers_used);
    CHECK(lanes.bus_inversions_before == one.result.escape_lanes.bus_inversions_before);
    CHECK(lanes.bus_inversions_after == one.result.escape_lanes.bus_inversions_after);
}

TEST_CASE("escape lanes: disjoint route stages keep both connector pairs", "[escape_lanes][routing_plan]") {
    // Divide the bus header into two independent buses with eight nets each.
    Board b = read_dsn(make_bus_header_dsn(BusHeaderSpec{}));
    REQUIRE(b.nets.size() == 16);
    for (auto& pad : b.pads)
        if (pad.net >= 8) pad.ref += "B";
    RouteStageParams first, second;
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        (i < 8 ? first : second).net_patterns.push_back(b.nets[i].name);
    RoutingPlan plan;
    plan.stages = {{"first", PlanStageKind::Route, true, true, false, first},
                   {"second", PlanStageKind::Route, true, true, false, second}};
    RoutingPlanRunnerOptions options;
    options.base_options.grid_um = 100;
    options.base_options.escape_lanes = true;
    options.threads_override = 8;
    const auto run = RoutingPlanRunner(options).run(b, plan);
    REQUIRE(run.validation_errors.empty());
    REQUIRE(run.stages_executed == 2);
    REQUIRE(run.stages_rolled_back == 0);
    CHECK(verify_routes(b, run.result, options.base_options).empty());
    check_all_routed_connected(b, run.result);
    const auto& lanes = run.result.escape_lanes;
    REQUIRE(lanes.regions.size() == 4);
    CHECK(lanes.regions_connector == 4);
    CHECK(lanes.regions_irregular_skipped == 0);
    int escaped = 0, used = 0, vias = 0, vias_used = 0;
    std::set<int> layers;
    for (const auto& r : lanes.regions) {
        CHECK(r.kind == EscapeRegionKind::ConnectorBus);
        CHECK(r.pads_escaped > 0);
        escaped += r.pads_escaped;
        used += r.pads_used;
        vias += r.escape_vias;
        vias_used += r.escape_vias_used;
        layers.insert(r.layers_used.begin(), r.layers_used.end());
    }
    CHECK(lanes.pads_escaped == escaped);
    CHECK(lanes.pads_used == used);
    CHECK(lanes.escape_vias == vias);
    CHECK(lanes.escape_vias_used == vias_used);
    CHECK(lanes.layers_used == std::vector<int>(layers.begin(), layers.end()));
}

TEST_CASE("escape lanes: an incomplete BGA pattern can guide the outer ring", "[escape_lanes]") {
    BgaFixtureSpec spec;
    spec.n = 8;
    spec.pitch_um = 500;
    spec.pad_dia_um = 300;
    spec.width_um = 80;
    spec.clearance_um = 70;
    spec.via_dia_um = 600;
    spec.via_drill_um = 300;
    spec.swap_bus_pairs = false;
    RouterOptions opt;
    opt.escape_lanes = true;
    opt.grid_um = 50;

    const auto plan = plan_directional_escape_lanes(read_dsn(make_bga_dsn(spec)), opt);
    REQUIRE(plan.report.regions.size() == 1);
    const auto& region = plan.report.regions.front();
    CHECK(region.negotiable);
    CHECK(region.pads_escaped >= 2);
    CHECK(2 * region.pads_escaped < region.pads_routable);
    CHECK(region.escape_vias == 0);

    // The same incomplete pattern must not reserve fixed lanes above the pitch limit.
    spec.pitch_um = 501;
    const auto coarse = plan_directional_escape_lanes(read_dsn(make_bga_dsn(spec)), opt);
    REQUIRE(coarse.report.regions.size() == 1);
    CHECK_FALSE(coarse.report.regions.front().negotiable);
    CHECK(coarse.report.regions.front().skip_reason == "partial_escape_rollback");
    CHECK(coarse.lanes.empty());
}

TEST_CASE("escape lanes: reject sparse BGA and connector plans together", "[escape_lanes][mixed_rollback]") {
    BgaFixtureSpec spec;
    spec.n = 8;
    spec.pitch_um = 500;
    spec.pad_dia_um = 300;
    spec.width_um = 80;
    spec.clearance_um = 70;
    spec.via_dia_um = 600;
    spec.via_drill_um = 300;
    spec.swap_bus_pairs = false;
    std::string connector = "J1";
    bool shared = true;
    bool protect_link = false;
    SECTION("A protected net cannot cancel guides") { protect_link = true; }
    SECTION("A protected net cannot cancel connector lanes after BGA rollback") {
        protect_link = true;
        spec.pitch_um = 501;
        connector = "Z1";
    }
    SECTION("The connector comes before a sparse set of guides") { connector = "A1"; }
    SECTION("The connector and BGA have separate nets") { shared = false; }
    SECTION("The connector comes after a rejected fixed pattern") {
        spec.pitch_um = 501;
        connector = "Z1";
    }

    Board b = read_dsn(make_bga_dsn(spec));
    std::set<int> connector_nets;
    for (auto& pad : b.pads) {
        if (pad.pos.x <= spec.board_w - 3000) continue;
        pad.pin = pad.ref;
        pad.ref = connector;
        connector_nets.insert(pad.net);
    }
    if (!shared) {
        for (auto& pad : b.pads)
            if (pad.ref == "U1" && connector_nets.count(pad.net)) pad.ref = "TP_" + pad.pin;
    }
    RouterOptions opt;
    CHECK_FALSE(opt.escape_lanes);
    opt.grid_um = 50;
    opt.threads = 1;
    opt.escape_lanes = true;
    if (protect_link) {
        // Keep N17 as the only common net. A protected net must not join the two regions.
        const auto link = std::find_if(connector_nets.begin(), connector_nets.end(),
                                       [&](int net) { return b.nets.at(net).name == "N17"; });
        REQUIRE(link != connector_nets.end());
        for (auto& pad : b.pads)
            if (pad.ref == "U1" && connector_nets.count(pad.net) && pad.net != *link) pad.ref = "TP_" + pad.pin;
        REQUIRE(plan_directional_escape_lanes(b, opt).lanes.empty());

        opt.protected_nets.push_back("N17");
        std::vector<uint8_t> mask(b.nets.size(), 1);
        mask.at(*link) = 0;
        const auto masked = detail::plan_directional_escape_lanes_raw(b, detail::with_margin(opt), {}, {}, &mask);
        const auto standalone = plan_directional_escape_lanes(b, opt);
        REQUIRE_FALSE(masked.lanes.empty());
        REQUIRE(standalone.lanes.size() == masked.lanes.size());
        for (std::size_t i = 0; i < standalone.lanes.size(); ++i) {
            CHECK(standalone.lanes[i].net != *link);
            CHECK(standalone.lanes[i].pad_index == masked.lanes[i].pad_index);
        }
        return;
    }
    const auto plan = plan_directional_escape_lanes(b, opt);
    REQUIRE(plan.report.regions_bga == 1);
    REQUIRE(plan.report.regions_connector == 1);
    if (!shared) {
        REQUIRE(plan.report.regions.size() == 2);
        for (const auto& region : plan.report.regions) {
            CHECK(region.pads_escaped > 0);
            CHECK(region.negotiable);
            if (region.kind == EscapeRegionKind::BgaArray) CHECK(2 * region.pads_escaped < region.pads_routable);
        }
        return;
    }
    REQUIRE(plan.lanes.empty());
    CHECK(plan.contested_guides.empty());
    CHECK(plan.report.pads_escaped == 0);
    CHECK(plan.report.escape_vias == 0);
    CHECK(plan.report.layers_used.empty());
    CHECK(plan.report.bus_inversions_after == plan.report.bus_inversions_before);
    for (const auto& region : plan.report.regions) {
        const bool fixed = region.kind == EscapeRegionKind::BgaArray && spec.pitch_um > 500;
        CHECK(region.skip_reason == (fixed ? "partial_escape_rollback" : "mixed_escape_rollback"));
        CHECK_FALSE(region.negotiable);
        CHECK(region.pads_escaped == 0);
        CHECK(region.escape_vias == 0);
        CHECK(region.layers_used.empty());
        CHECK(region.bus_inversions_after == region.bus_inversions_before);
    }

    // Compare the actual search with a lane-free control. One pass exercises
    // both the fixed terminals and the first-pass guide costs.
    opt.grid_um = 100;
    opt.max_iterations = 1;
    opt.repair_rounds = 0;
    opt.cleanup = false;
    opt.escape_lanes = false;
    const auto control = route_board(b, opt);
    REQUIRE(control.connections_routed > 0);
    opt.escape_lanes = true;
    opt.threads = 2;
    const auto routed = route_board(b, opt);
    REQUIRE(routed.escape_lanes.enabled);
    CHECK(std::any_of(routed.escape_lanes.regions.begin(), routed.escape_lanes.regions.end(),
                      [](const auto& region) { return region.skip_reason == "mixed_escape_rollback"; }));
    CHECK(routed.escape_lanes.pads_escaped == 0);
    CHECK(routed.escape_lanes.pads_used == 0);
    CHECK(routed.expansions == control.expansions);
    CHECK(routed.connections_routed == control.connections_routed);
    CHECK(render_ses(b, routed) == render_ses(b, control));
    CHECK(verify_routes(b, routed, opt).empty());
    check_all_routed_connected(b, routed);
}

TEST_CASE("escape lanes: fine-pitch BGA corridors can move and use a permitted partial via", "[escape_lanes][via_spans]") {
    BgaFixtureSpec spec;
    spec.n = 4;
    spec.pitch_um = 500;
    spec.pad_dia_um = 300;
    spec.width_um = 80;
    spec.clearance_um = 70;
    spec.via_dia_um = 500;  // A through via cannot fit between the four balls.
    spec.via_drill_um = 250;
    spec.swap_bus_pairs = false;
    Board b = read_dsn(make_bga_dsn(spec));
    REQUIRE(b.vias.size() == 1);
    ViaPadstack small;
    small.name = "Via[0-1]_150:75_um";
    small.kind = ViaKind::Micro;
    small.layer_from = small.top = 0;
    small.layer_to = small.bot = 1;
    small.diameter = 150;
    small.drill = 75;
    b.vias.push_back(small);

    RouterOptions opt;
    opt.escape_lanes = true;
    opt.grid_um = 50;
    opt.hole_clearance_um = 70;
    opt.hole_to_hole_um = 100;
    opt.threads = 1;
    CHECK(plan_directional_escape_lanes(b, opt).report.escape_vias == 0);
    SECTION("An assigned microvia still needs permission and a drill") {
        Board assigned = b;
        for (auto& net : assigned.nets) net.via = 1;
        CHECK(plan_directional_escape_lanes(assigned, opt).report.escape_vias == 0);
        opt.allow_partial_vias = true;
        CHECK(plan_directional_escape_lanes(assigned, opt).report.escape_vias > 0);
        assigned.vias.back().drill = 0;
        CHECK(plan_directional_escape_lanes(assigned, opt).report.escape_vias == 0);
    }
    opt.allow_partial_vias = true;
    SECTION("A microvia can reach the first inner layer") {
        // Only the assigned through via can supply a full span for this net.
        Board other = b;
        auto& via = other.vias.back();
        via.kind = ViaKind::Through;
        via.layer_to = via.bot = 3;
        CHECK(plan_directional_escape_lanes(other, opt).report.escape_vias == 0);

        // The small via fits the gap, but a microvia cannot span two layers here.
        via.kind = ViaKind::Micro;
        via.layer_to = via.bot = 2;
        CHECK(plan_directional_escape_lanes(other, opt).report.escape_vias == 0);
    }
    SECTION("A blind via can also reach the first inner layer") {
        b.vias.back().kind = ViaKind::Blind;
    }
    SECTION("A connector at the other end must not fix the BGA routes") {
        // Put the six targets on the right side in one connector.
        for (auto& pad : b.pads) {
            if (pad.pos.x <= spec.board_w - 3000) continue;
            pad.pin = pad.ref;
            pad.ref = "J1";
        }
        const auto mixed = plan_directional_escape_lanes(b, opt);
        REQUIRE(mixed.report.regions_connector == 1);
        for (const auto& region : mixed.report.regions) CHECK(region.negotiable);
        REQUIRE(std::any_of(mixed.lanes.begin(), mixed.lanes.end(),
                            [](const PlannedEscapeLane& lane) { return lane.part_ref == "J1"; }));
    }
    SECTION("The inner balls compete for the same drill clearance") {
        // Two adjacent exits can each clear the board but violate the
        // hole spacing if both become fixed copper.
        opt.hole_to_hole_um = 1100;
        opt.profile_nets = true;
        const auto contested = plan_directional_escape_lanes(b, opt);
        REQUIRE_FALSE(contested.contested_guides.empty());
        std::set<int> pads, nets;
        for (const auto& lane : contested.lanes) pads.insert(lane.pad_index);
        for (const auto& guide : contested.contested_guides) {
            REQUIRE(guide.ring > 0);
            CHECK(guide.via_padstack == 1);
            CHECK(guide.escape_layer == 1);
            CHECK(pads.insert(guide.pad_index).second);
            nets.insert(guide.net);
        }
        CHECK(contested.report.pads_escaped == static_cast<int>(contested.lanes.size()));
        const auto one = route_board(b, opt);
        CHECK(one.escape_lanes.pads_used == 0);
        CHECK(one.connections_routed > 0);
        CHECK(verify_routes(b, one, opt).empty());
        CHECK(validate_via_span_rules(b, one).empty());
        check_all_routed_connected(b, one);

        // Check a real conflict and a later search for the same guided net.
        std::set<int> conflicts;
        bool retried = false;
        for (const auto& pass : one.phases) {
            for (const auto& task : pass.nets)
                if (conflicts.count(task.net) && task.expansions + task.solo_expansions > 0) retried = true;
            for (const auto& conflict : pass.conflicts)
                if (nets.count(conflict.net) && conflict.vertices > 0) conflicts.insert(conflict.net);
        }
        CHECK(retried);
        opt.threads = 4;
        const auto many = route_board(b, opt);
        CHECK(verify_routes(b, many, opt).empty());
        check_all_routed_connected(b, many);
        CHECK(many.expansions == one.expansions);
        CHECK(render_ses(b, many) == render_ses(b, one));
        return;
    }
    Board blocked = b;
    DrillPairRule rule;
    rule.kind = b.vias.back().kind;
    rule.layer_from = 0;
    rule.layer_to = 1;
    rule.min_drill_um = 80;
    blocked.via_span_rules.enforce_drill_pairs = true;
    blocked.via_span_rules.drill_pairs.push_back(rule);
    const auto rejected = plan_directional_escape_lanes(blocked, opt);
    CHECK(rejected.report.escape_vias == 0);
    CHECK(rejected.contested_guides.empty());
    const auto denied = route_board(blocked, opt);
    CHECK(denied.partial_vias_placed == 0);
    CHECK(verify_routes(blocked, denied, opt).empty());
    check_all_routed_connected(blocked, denied);

    const auto plan = plan_directional_escape_lanes(b, opt);
    REQUIRE(plan.report.escape_vias > 0);
    for (const auto& lane : plan.lanes) {
        if (!lane.has_via) continue;
        CHECK(lane.via_padstack == 1);
        CHECK(lane.escape_layer == 1);
    }

    const RouteResult one = route_board(b, opt);
    CHECK(one.escape_lanes.pads_escaped > 0);
    CHECK(one.escape_lanes.pads_used == 0);  // No fixed stub can supply a terminal.
    CHECK(one.partial_vias_placed > 0);
    int used = 0;
    for (const auto& net : one.nets)
        for (const auto& via : net.vias)
            if (via.padstack == 1) ++used;
    CHECK(used > 0);
    CHECK(one.connections_routed == 16);
    CHECK(verify_routes(b, one, opt).empty());
    CHECK(validate_via_span_rules(b, one).empty());
    check_all_routed_connected(b, one);
    RouterOptions unguided = opt;
    unguided.escape_lanes = false;
    const RouteResult control = route_board(b, unguided);
    CHECK(one.expansions != control.expansions);
    opt.threads = 4;
    const RouteResult many = route_board(b, opt);
    CHECK(many.expansions == one.expansions);
    CHECK(many.searches == one.searches);
    CHECK(many.connections_routed == one.connections_routed);
    CHECK(verify_routes(b, many, opt).empty());
    CHECK(validate_via_span_rules(b, many).empty());
    check_all_routed_connected(b, many);
    CHECK(render_ses(b, many) == render_ses(b, one));
}

TEST_CASE("escape lanes: 16-bit multi-row connector ordered bus fan-out reduces inversions", "[escape_lanes]") {
    SECTION("SMD 2x8 scrambled bus connector") {
        BusHeaderSpec spec;
        spec.rows = 8;
        spec.cols = 2;
        spec.layers = 4;
        spec.tht = false;
        spec.scramble_pairs = true;
        const Board b = read_dsn(make_bus_header_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;
        opt.threads = 1;

        // Compare direct (unordered) vs topology-first ordered bus fan-out.
        RouterOptions opt_direct = opt;
        opt_direct.escape_lanes_topology_first = false;
        const RouteResult r_dir = route_board(b, opt_direct);
        const RouteResult r_topo = route_board(b, opt);

        REQUIRE(r_topo.escape_lanes.regions_connector == 2);
        CHECK(r_topo.escape_lanes.bus_inversions_before > 0);
        CHECK(r_topo.escape_lanes.bus_inversions_after < r_topo.escape_lanes.bus_inversions_before);
        CHECK(r_topo.escape_lanes.bus_inversions_after <= r_dir.escape_lanes.bus_inversions_after);
        CHECK(r_topo.connections_routed == r_topo.connections);
        CHECK(verify_routes(b, r_topo, opt).empty());
        check_all_routed_connected(b, r_topo);

        // 1t == 8t determinism
        RouterOptions opt8 = opt;
        opt8.threads = 8;
        const RouteResult r8 = route_board(b, opt8);
        CHECK(r_topo.expansions == r8.expansions);
        CHECK(render_ses(b, r_topo) == render_ses(b, r8));
    }

    SECTION("THT 2x8 connector achieves 0-via ordered multi-layer fan-out") {
        BusHeaderSpec spec;
        spec.rows = 8;
        spec.cols = 2;
        spec.layers = 4;
        spec.tht = true;
        spec.scramble_pairs = true;
        const Board b = read_dsn(make_bus_header_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.escape_lanes.regions_connector == 2);
        CHECK(r.escape_lanes.pads_escaped == 32);
        CHECK(r.escape_lanes.escape_vias == 0);  // THT pads launch directly on any signal layer
        CHECK(r.escape_lanes.bus_inversions_before > 0);
        CHECK(r.escape_lanes.bus_inversions_after < r.escape_lanes.bus_inversions_before);
        CHECK(r.connections_routed == r.connections);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }
}

TEST_CASE("escape lanes: irregular control and hollow QFP are cleanly skipped", "[escape_lanes]") {
    krtest::BoardSpec s;
    s.w = 34000;
    s.h = 24000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 150;
    // Irregular 10-pad cluster (non-uniform spacing + jitter) AND a 16-pin hollow 4-sided QFP.
    s.extra_library =
        "    (image IRR10"
        " (pin SmallSMD 1 -3100 -1800) (pin SmallSMD 2 -1400 -2100) (pin SmallSMD 3 200 -1300)"
        " (pin SmallSMD 4 1950 -2400) (pin SmallSMD 5 3400 -900) (pin SmallSMD 6 -2700 1100)"
        " (pin SmallSMD 7 -600 1650) (pin SmallSMD 8 900 400) (pin SmallSMD 9 2300 1900)"
        " (pin SmallSMD 10 3800 1200))\n"
        "    (image QFP16"
        " (pin SmallSMD 1 -3000 -1500) (pin SmallSMD 2 -3000 -500) (pin SmallSMD 3 -3000 500) (pin SmallSMD 4 -3000 1500)"
        " (pin SmallSMD 5 3000 -1500) (pin SmallSMD 6 3000 -500) (pin SmallSMD 7 3000 500) (pin SmallSMD 8 3000 1500)"
        " (pin SmallSMD 9 -1500 -3000) (pin SmallSMD 10 -500 -3000) (pin SmallSMD 11 500 -3000) (pin SmallSMD 12 1500 -3000)"
        " (pin SmallSMD 13 -1500 3000) (pin SmallSMD 14 -500 3000) (pin SmallSMD 15 500 3000) (pin SmallSMD 16 1500 3000))\n"
        "    (padstack SmallSMD (shape (circle F.Cu 400)) (attach off))\n";
    s.comps = {{"IRR10", "U_IRR", 10000, 12000}, {"QFP16", "U_QFP", 24000, 12000}};
    s.nets = {
        {"S0", {"U_IRR-1", "U_QFP-1"}}, {"S1", {"U_IRR-2", "U_QFP-2"}}, {"S2", {"U_IRR-3", "U_QFP-3"}},
        {"S3", {"U_IRR-4", "U_QFP-4"}}, {"S4", {"U_IRR-5", "U_QFP-9"}}, {"S5", {"U_IRR-6", "U_QFP-10"}},
        {"S6", {"U_IRR-7", "U_QFP-13"}}, {"S7", {"U_IRR-8", "U_QFP-14"}},
    };
    const Board b = read_dsn(krtest::make_dsn(s));

    RouterOptions opt;
    opt.edge_clearance_um = 300.0;
    opt.escape_lanes = true;

    const RouteResult r = route_board(b, opt);
    CHECK(r.escape_lanes.regions_bga == 0);
    CHECK(r.escape_lanes.regions_connector == 0);
    CHECK(r.escape_lanes.regions_irregular_skipped == 2);
    CHECK(r.escape_lanes.pads_escaped == 0);
    bool saw_irr = false, saw_qfp = false;
    for (const auto& reg : r.escape_lanes.regions) {
        if (reg.ref == "U_IRR") {
            saw_irr = true;
            CHECK(reg.kind == EscapeRegionKind::IrregularSkipped);
            CHECK_FALSE(reg.skip_reason.empty());
        } else if (reg.ref == "U_QFP") {
            saw_qfp = true;
            CHECK(reg.kind == EscapeRegionKind::IrregularSkipped);
            CHECK(reg.skip_reason == "hollow_package");
        }
    }
    CHECK(saw_irr);
    CHECK(saw_qfp);
    CHECK(r.connections_routed == r.connections);
    CHECK(verify_routes(b, r, opt).empty());
    check_all_routed_connected(b, r);
}

TEST_CASE("escape lanes: large parameterized 4x12 6-layer multi-row bus header fixture", "[escape_lanes]") {
    BusHeaderSpec spec;
    spec.rows = 12;
    spec.cols = 4;
    spec.pitch_x_um = 1270.0;
    spec.pitch_y_um = 1270.0;
    spec.layers = 6;
    spec.power_layers = {1, 4};  // 4 signal layers (F.Cu, In2.Cu, In3.Cu, B.Cu) + 2 return planes
    spec.tht = false;
    spec.scramble_pairs = true;
    spec.span_x_um = 32000.0;
    const Board b = read_dsn(make_bus_header_dsn(spec));

    RouterOptions base;
    base.edge_clearance_um = 300.0;
    base.grid_um = 125.0;
    base.threads = 1;
    base.escape_planner = false;

    RouterOptions opt_lanes = base;
    opt_lanes.escape_lanes = true;

    RouterOptions opt_planner = base;
    opt_planner.escape_planner = true;

    const RouteResult r_def = route_board(b, base);
    const RouteResult r_pln = route_board(b, opt_planner);
    const RouteResult r_lns = route_board(b, opt_lanes);

    REQUIRE(r_lns.escape_lanes.enabled);
    CHECK(r_lns.escape_lanes.regions_connector == 2);
    CHECK(r_lns.escape_lanes.pads_escaped >= 64);
    CHECK(r_lns.escape_lanes.bus_inversions_before > 0);
    CHECK(r_lns.escape_lanes.bus_inversions_after < r_lns.escape_lanes.bus_inversions_before);
    CHECK(r_lns.connections_routed == 48);
    CHECK(verify_routes(b, r_def, base).empty());
    CHECK(verify_routes(b, r_pln, opt_planner).empty());
    CHECK(verify_routes(b, r_lns, opt_lanes).empty());
    check_all_routed_connected(b, r_lns);

    // 1t == 8t determinism on the 48-net 6-layer multi-row bus header.
    RouterOptions opt_lanes8 = opt_lanes;
    opt_lanes8.threads = 8;
    const RouteResult r_lns8 = route_board(b, opt_lanes8);
    CHECK(r_lns.expansions == r_lns8.expansions);
    CHECK(total_vias(r_lns) == total_vias(r_lns8));
    CHECK(std::abs(total_track_um(r_lns) - total_track_um(r_lns8)) <= 1e-6);
    CHECK(render_ses(b, r_lns) == render_ses(b, r_lns8));
}

TEST_CASE("escape lanes: default OFF invariance and CLI --escape-lanes JSON report", "[escape_lanes]") {
    BgaFixtureSpec spec;
    spec.n = 4;
    spec.layers = 4;
    spec.board_w = 24000.0;
    spec.board_h = 24000.0;
    const std::string dsn = make_bga_dsn(spec);
    const Board b = read_dsn(dsn);

    RouterOptions opt_default;
    opt_default.edge_clearance_um = 300.0;
    opt_default.grid_um = 100.0;
    RouterOptions opt_explicit_off = opt_default;
    opt_explicit_off.escape_lanes = false;

    const RouteResult r0 = route_board(b, opt_default);
    const RouteResult r1 = route_board(b, opt_explicit_off);
    CHECK_FALSE(r0.escape_lanes.enabled);
    CHECK(r0.expansions == r1.expansions);
    CHECK(render_ses(b, r0) == render_ses(b, r1));

    // Exercise CLI flags (--escape-lanes, --no-escape-lanes) and additive JSON report block.
    const auto dir = std::filesystem::temp_directory_path() / "kr_test_escape_lanes_cli";
    std::filesystem::create_directories(dir);
    const auto in_p = dir / "bga4.dsn";
    const auto out_on = dir / "on.ses";
    const auto rep_on = dir / "on.json";
    const auto out_off = dir / "off.ses";
    const auto rep_off = dir / "off.json";
    {
        std::ofstream f(in_p);
        f << dsn;
        f.close();
    }

    std::ostringstream out_s, err_s;
    const int rc_on = run_cli(
        {"--input", in_p.string(), "--output", out_on.string(), "--report", rep_on.string(), "--grid-um", "100",
         "--edge-clearance-um", "300", "--escape-lanes"},
        out_s, err_s);
    CHECK(rc_on == 0);

    std::ostringstream out_s2, err_s2;
    const int rc_off = run_cli(
        {"--input", in_p.string(), "--output", out_off.string(), "--report", rep_off.string(), "--grid-um", "100",
         "--edge-clearance-um", "300", "--escape-lanes", "--no-escape-lanes"},
        out_s2, err_s2);
    CHECK(rc_off == 0);

    auto read_all = [](const std::filesystem::path& p) {
        std::ifstream f(p);
        std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        f.close();
        return data;
    };
    const std::string json_on = read_all(rep_on);
    const std::string json_off = read_all(rep_off);
    CHECK(json_on.find("\"escape_lanes\"") != std::string::npos);
    CHECK(json_on.find("\"regions_bga\": 1") != std::string::npos);
    CHECK(json_on.find("\"pads_escaped\"") != std::string::npos);
    CHECK(json_on.find("\"bus_inversions_before\"") != std::string::npos);
    CHECK(json_on.find("\"channel_pitch_um\"") != std::string::npos);
    CHECK(json_off.find("\"escape_lanes\"") == std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("escape lanes: impossible pitch, keepout, edge clearance, and via span rollback cleanly", "[escape_lanes]") {
    SECTION("impossible BGA pitch rolls back with zero DRC violations") {
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.pitch_um = 500.0;     // 0.5 mm pitch
        spec.pad_dia_um = 350.0;   // leaves only 150 um pad-to-pad gap
        spec.via_dia_um = 500.0;   // way too big to fit between balls
        spec.via_drill_um = 250.0;
        spec.width_um = 200.0;
        spec.clearance_um = 200.0;
        spec.board_w = 22000.0;
        spec.board_h = 22000.0;
        const Board b = read_dsn(make_bga_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_bga == 1);
        // Every interior ball (ring >= 1) has impossible via pitch and must roll back cleanly.
        for (const auto& lane : plan.lanes) CHECK(lane.ring == 0);
        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.regions_bga == 1);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);

        // And when via pitch is impossible even at the perimeter (huge drill + tight clearance),
        // zero vias are placed and rollback leaves zero illegal copper.
        BgaFixtureSpec spec_hard = spec;
        spec_hard.via_dia_um = 1200.0;
        spec_hard.via_drill_um = 800.0;
        const Board bh = read_dsn(make_bga_dsn(spec_hard));
        const RouteResult rh = route_board(bh, opt);
        CHECK(rh.escape_lanes.regions_bga == 1);
        CHECK(rh.escape_lanes.escape_vias == 0);
        CHECK(verify_routes(bh, rh, opt).empty());
        check_all_routed_connected(bh, rh);
    }

    SECTION("keepout and board cutout block only obstructed side") {
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.layers = 4;
        spec.board_w = 24000.0;
        spec.board_h = 24000.0;
        // Full-stack keepout wall immediately east of U1 (U1 center at 12000, east edge ~13700).
        spec.extra_structure =
            "    (keepout \"\" (polygon pcb 0  14100 8000  15000 8000  15000 16000  14100 16000))\n";
        const Board b = read_dsn(make_bga_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 400.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.regions_bga == 1);
        CHECK(r.escape_lanes.pads_escaped > 0);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("permitted via span restricts escape layers") {
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.layers = 4;
        spec.board_w = 24000.0;
        spec.board_h = 24000.0;
        Board b = read_dsn(make_bga_dsn(spec));
        REQUIRE_FALSE(b.vias.empty());
        // Restrict via padstack span to [0, 1] (top two layers only, blind via).
        b.vias[0].kind = ViaKind::Blind;
        b.vias[0].layer_from = 0;
        b.vias[0].layer_to = 1;
        b.vias[0].top = 0;
        b.vias[0].bot = 1;

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;
        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_bga == 1);
        CHECK(plan.report.pads_escaped > 0);
        for (const auto& lane : plan.lanes) {
            CHECK(lane.escape_layer >= 0);
            CHECK(lane.escape_layer <= 1);
        }
    }

    SECTION("combined --escape-lanes and --escape-planner on genuine mixed BGA + QFP board") {
        // Genuine mixed board with BOTH a regular 4x4 BGA (handled by --escape-lanes, producing
        // zero-via outer-ring stubs and inner dogbone lanes) AND a fine-pitch hollow 4-sided
        // 16-pin QFP (pad gap 120 um <= w_def 150 um, handled by --escape-planner) placed
        // close enough that QFP escape candidates exercise `escape_clear()` against directional
        // lanes (both zero-via stubs and inner-layer lane segments).
        krtest::BoardSpec s;
        s.w = 34000;
        s.h = 24000;
        s.layers = 4;
        s.width = 150;
        s.clearance = 125;
        s.with_via = false;  // supply custom 450:200 via matching BGA/QFP pitch
        s.extra_structure = "    (via \"Via[0-3]_450:200_um\")\n";
        std::ostringstream lib;
        lib << "    (image BGA4X4";
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                lib << " (pin BGAPad R" << r << "C" << c << " " << ((c - 1.5) * 1000.0) << " " << ((r - 1.5) * 1000.0)
                    << ")";
        lib << ")\n    (image QFP16";
        // 4 pads per side at 500 um pitch with 380x700 um pads -> 120 um pad-to-pad gap (<= 150 um w_def).
        int qp = 1;
        for (int i = 0; i < 4; ++i) lib << " (pin QfpV " << qp++ << " -3200 " << ((i - 1.5) * 500.0) << ")";
        for (int i = 0; i < 4; ++i) lib << " (pin QfpV " << qp++ << " 3200 " << ((i - 1.5) * 500.0) << ")";
        for (int i = 0; i < 4; ++i) lib << " (pin QfpH " << qp++ << " " << ((i - 1.5) * 500.0) << " -3200)";
        for (int i = 0; i < 4; ++i) lib << " (pin QfpH " << qp++ << " " << ((i - 1.5) * 500.0) << " 3200)";
        lib << ")\n"
            << "    (padstack BGAPad (shape (circle F.Cu 400)) (attach off))\n"
            << "    (padstack QfpV (shape (rect F.Cu -350 -190 350 190)) (attach off))\n"
            << "    (padstack QfpH (shape (rect F.Cu -190 -350 190 350)) (attach off))\n"
            << "    (padstack \"Via[0-3]_450:200_um\""
            << " (shape (circle F.Cu 450)) (shape (circle In1.Cu 450)) (shape (circle In2.Cu 450)) (shape (circle B.Cu 450)) (attach off))\n";
        s.extra_library = lib.str();
        // Place U_BGA (east edge ~12.7 mm) and U_QFP (west edge ~16.5 mm) face-to-face so BGA
        // eastbound escape lanes reach right into the corridor beside U_QFP's west pins.
        s.comps = {{"BGA4X4", "U_BGA", 11000, 12000}, {"QFP16", "U_QFP", 20000, 12000}};
        int nid = 0;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                s.nets.push_back({"M_" + std::to_string(nid),
                                  {"U_BGA-R" + std::to_string(r) + "C" + std::to_string(c),
                                   "U_QFP-" + std::to_string(++nid)}});
        const Board b = read_dsn(krtest::make_dsn(s));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;
        opt.escape_planner = true;
        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.regions_bga == 1);
        CHECK(r.escape_lanes.regions_irregular_skipped == 1);  // U_QFP skipped as hollow_package by escape_lanes
        CHECK(r.escape_lanes.pads_escaped > 0);
        // Confirm BOTH planners produced escapes on this mixed board, and that the legacy
        // escape-planner note counts ONLY legacy fine-pitch placements (excluding retained BGA
        // directional lanes, which report via `escape lanes:` telemetry).
        bool saw_lanes_note = false, saw_planner_note = false;
        int planner_placed = -1, planner_fine = -1;
        for (const auto& n : r.notes) {
            if (n.find("escape lanes:") != std::string::npos) saw_lanes_note = true;
            const std::string prefix = "escape planner: ";
            const std::string mid = " of ";
            const std::string suffix = " fine-pitch pins given an escape via";
            if (n.rfind(prefix, 0) == 0 && n.find(suffix) != std::string::npos) {
                saw_planner_note = true;
                const std::size_t mid_pos = n.find(mid, prefix.size());
                REQUIRE(mid_pos != std::string::npos);
                const std::size_t suf_pos = n.find(suffix, mid_pos + mid.size());
                REQUIRE(suf_pos != std::string::npos);
                planner_placed = std::stoi(n.substr(prefix.size(), mid_pos - prefix.size()));
                planner_fine = std::stoi(n.substr(mid_pos + mid.size(), suf_pos - (mid_pos + mid.size())));
            }
        }
        CHECK(saw_lanes_note);
        CHECK(saw_planner_note);
        CHECK(planner_fine == 16);
        CHECK(planner_placed > 0);
        CHECK(planner_placed <= planner_fine);
        // Retained BGA lanes must NOT have inflated planner_placed beyond the QFP's 16 fine pins.
        CHECK(planner_placed + r.escape_lanes.pads_escaped > planner_fine);
        CHECK(r.connections_routed == 16);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }
}

TEST_CASE("escape lanes: 8x8 BGA on 6L, horizontal/split/1L connectors, and classifier edge cases", "[escape_lanes]") {
    SECTION("8x8 BGA on 6L stackup routes cleanly with 1t == 8t determinism") {
        BgaFixtureSpec spec;
        spec.n = 8;
        spec.layers = 6;
        spec.power_layers = {1, 4};
        spec.board_w = 40000.0;
        spec.board_h = 40000.0;
        const Board b = read_dsn(make_bga_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;
        opt.threads = 1;

        const RouteResult r1 = route_board(b, opt);
        CHECK(r1.escape_lanes.regions_bga == 1);
        CHECK(r1.escape_lanes.pads_escaped >= 48);
        CHECK(r1.escape_lanes.escape_vias > 0);
        CHECK(r1.connections_routed == r1.connections);
        CHECK(verify_routes(b, r1, opt).empty());
        check_all_routed_connected(b, r1);

        RouterOptions opt8 = opt;
        opt8.threads = 8;
        const RouteResult r8 = route_board(b, opt8);
        CHECK(r1.expansions == r8.expansions);
        CHECK(render_ses(b, r1) == render_ses(b, r8));
    }

    SECTION("horizontal 2x8 connector (North/South) and split-side bus") {
        krtest::BoardSpec s;
        s.w = 30000;
        s.h = 30000;
        s.layers = 4;
        s.width = 150;
        s.clearance = 125;
        std::ostringstream lib;
        lib << "    (image HCONN";
        int p = 1;
        for (int r = 0; r < 2; ++r)
            for (int c = 0; c < 8; ++c)
                lib << " (pin HPad " << p++ << " " << ((c - 3.5) * 1270.0) << " " << ((r - 0.5) * 1270.0) << ")";
        lib << ")\n    (padstack HPad (shape (circle F.Cu 500)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"HCONN", "J_BOT", 15000, 6000}, {"HCONN", "J_MID", 15000, 15000}, {"HCONN", "J_TOP", 15000, 24000}};
        // Half of J_MID connects North to J_TOP, half connects South to J_BOT -> exercises split-side + N/S exits.
        for (int i = 0; i < 8; ++i) {
            const int sw = (i % 2 == 0) ? (i + 1) : (i - 1);
            s.nets.push_back({"HN_" + std::to_string(i), {"J_MID-" + std::to_string(9 + i), "J_TOP-" + std::to_string(1 + sw)}});
            s.nets.push_back({"HS_" + std::to_string(i), {"J_MID-" + std::to_string(1 + i), "J_BOT-" + std::to_string(9 + sw)}});
        }
        const Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 125.0;
        opt.escape_lanes = true;
        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.regions_connector == 3);
        CHECK(r.escape_lanes.pads_escaped > 0);
        CHECK(r.connections_routed == r.connections);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("single-layer 1x8 connector escapes with zero vias") {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 18000;
        s.layers = 1;
        s.with_via = false;
        s.width = 150;
        s.clearance = 125;
        std::ostringstream lib;
        lib << "    (image C1X8";
        for (int r = 0; r < 8; ++r) lib << " (pin Pad1 " << (r + 1) << " 0 " << ((r - 3.5) * 1270.0) << ")";
        lib << ")\n    (padstack Pad1 (shape (circle F.Cu 500)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"C1X8", "J1", 5000, 9000}, {"C1X8", "J2", 19000, 9000}};
        for (int r = 0; r < 8; ++r)
            s.nets.push_back({"L1_" + std::to_string(r), {"J1-" + std::to_string(r + 1), "J2-" + std::to_string(r + 1)}});
        const Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.escape_lanes = true;
        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.regions_connector == 2);
        CHECK(r.escape_lanes.pads_escaped == 16);
        CHECK(r.escape_lanes.escape_vias == 0);
        CHECK(r.connections_routed == 8);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("classifier edge cases and standalone option filters") {
        // Empty board produces empty enabled report.
        Board empty;
        const EscapeLanePlan ep = plan_directional_escape_lanes(empty, RouterOptions{});
        CHECK(ep.report.enabled);
        CHECK(ep.lanes.empty());

        krtest::BoardSpec s;
        s.w = 40000;
        s.h = 30000;
        s.layers = 2;
        s.width = 150;
        s.clearance = 125;
        std::ostringstream lib;
        // 1. Overlapping grid cells (duplicate pad coordinates)
        lib << "    (image DUP6 (pin SP 1 0 0) (pin SP 2 5 0) (pin SP 3 1000 0) (pin SP 4 2000 0) (pin SP 5 3000 0) (pin SP 6 4000 0))\n";
        // 2. Sparse axis-aligned 5x5 scatter with uniform 1000 um axis pitches but fill = 8/25 = 0.32 < 0.45 -> non_uniform_grid
        lib << "    (image DIAG6 (pin SP 1 0 0) (pin SP 2 1000 0) (pin SP 3 0 1000) (pin SP 4 2000 1000)"
            << " (pin SP 5 3000 2000) (pin SP 6 4000 2000) (pin SP 7 1000 3000) (pin SP 8 4000 4000))\n";
        // 3. Regular 1x6 connector with only 2 routable pads -> too_few_routable
        lib << "    (image FEW6";
        for (int i = 0; i < 6; ++i) lib << " (pin SP " << (i + 1) << " 0 " << (i * 1000) << ")";
        lib << ")\n";
        // 4. 4x4 BGA with mixed F.Cu and B.Cu pads -> mixed_pad_layers
        lib << "    (image MIX16";
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                lib << " (pin " << ((r + c) % 2 == 0 ? "SP" : "SPB") << " " << (r * 4 + c + 1) << " " << (c * 1000)
                    << " " << (r * 1000) << ")";
        lib << ")\n";
        lib << "    (padstack SP (shape (circle F.Cu 400)) (attach off))\n";
        lib << "    (padstack SPB (shape (circle B.Cu 400)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {
            {"DUP6", "U_DUP", 5000, 5000},
            {"DIAG6", "U_DIAG", 14000, 5000},
            {"FEW6", "U_FEW", 25000, 5000},
            {"MIX16", "U_MIX", 32000, 5000},
        };
        s.nets = {
            {"N0", {"U_FEW-1", "U_MIX-1"}},
            {"N1", {"U_FEW-2", "U_MIX-2"}},
        };
        const Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.only_parts = {"U_FEW"};
        opt.skip_nets = {"N1"};
        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_irregular_skipped == 4);
        std::map<std::string, std::string> reasons;
        for (const auto& reg : plan.report.regions) reasons[reg.ref] = reg.skip_reason;
        CHECK(reasons["U_DUP"] == "overlapping_grid_cells");
        CHECK(reasons["U_DIAG"] == "non_uniform_grid");
        CHECK(reasons["U_FEW"] == "too_few_routable");
        CHECK(reasons["U_MIX"] == "mixed_pad_layers");
    }
}

TEST_CASE("escape lanes: PR #223 review regression tests (findings #1-#8)", "[escape_lanes]") {
    SECTION("#1: mixed 4x4 BGA with 15 SMD pads and 1 THT perimeter pad commits valid copper layers only") {
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.layers = 4;
        spec.board_w = 24000.0;
        spec.board_h = 24000.0;
        std::string dsn = make_bga_dsn(spec);
        // Replace one perimeter ball padstack (R0C0) with a through-hole padstack (TPPad) so
        // 15/16 (93.75%) pads are F.Cu SMD and 1/16 is THT (pad_layer == -1).
        const std::string needle = "(pin BGAPad R0C0 ";
        const std::size_t pos = dsn.find(needle);
        REQUIRE(pos != std::string::npos);
        dsn.replace(pos, needle.size(), "(pin TPPad R0C0 ");
        const Board b = read_dsn(dsn);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_bga == 1);
        REQUIRE_FALSE(plan.lanes.empty());
        for (const auto& lane : plan.lanes) {
            CHECK(lane.pad_layer >= 0);
            CHECK(lane.pad_layer < static_cast<int>(b.layers.size()));
            CHECK(lane.escape_layer >= 0);
            CHECK(lane.escape_layer < static_cast<int>(b.layers.size()));
        }

        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == r.connections);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);

        // Verify SES writer serializes the resolved effective span (all 4 layers), not top..bot (0..0).
        const std::string ses_text = render_ses(b, r);
        const SNode ses = parse_sexpr(ses_text);
        const SNode* lib = ses.find("routes")->find("library_out");
        REQUIRE(lib != nullptr);
        const auto padstacks = lib->find_all("padstack");
        REQUIRE(!padstacks.empty());
        const auto shapes = padstacks[0]->find_all("shape");
        REQUIRE(shapes.size() == 4);
        CHECK(shapes[0]->find("circle")->atom_at(1) == "F.Cu");
        CHECK(shapes[1]->find("circle")->atom_at(1) == "In1.Cu");
        CHECK(shapes[2]->find("circle")->atom_at(1) == "In2.Cu");
        CHECK(shapes[3]->find("circle")->atom_at(1) == "B.Cu");
    }

    SECTION("#2: multilayer connector with offset per-layer copper launches each stub on that layer's copper") {
        krtest::BoardSpec s;
        s.w = 30000;
        s.h = 22000;
        s.layers = 2;
        s.width = 150;
        s.clearance = 125;
        // Padstack with disjoint copper per layer: F.Cu pad shifted left (-300, 0), B.Cu pad shifted right (+300, 0).
        std::ostringstream lib;
        lib << "    (image OFFCONN";
        for (int r = 0; r < 6; ++r)
            lib << " (pin OffsetTHT " << (r + 1) << " 0 " << ((r - 2.5) * 1500.0) << ")";
        lib << ")\n"
            << "    (padstack OffsetTHT (shape (rect F.Cu -450 -150 -150 150))"
            << " (shape (rect B.Cu 150 -150 450 150)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"OFFCONN", "J1", 6000, 11000}, {"OFFCONN", "J2", 24000, 11000}};
        // Scramble pairs so topology-first uses both F.Cu and B.Cu zero-via launches.
        for (int r = 0; r < 6; ++r) {
            const int r2 = (r % 2 == 0) ? (r + 1) : (r - 1);
            s.nets.push_back({"OFF_" + std::to_string(r),
                              {"J1-" + std::to_string(r + 1), "J2-" + std::to_string(r2 + 1)}});
        }
        const Board b = read_dsn(krtest::make_dsn(s));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        REQUIRE(plan.report.regions_connector == 2);
        REQUIRE_FALSE(plan.lanes.empty());
        for (const auto& lane : plan.lanes) {
            REQUIRE(lane.pad_index >= 0);
            REQUIRE_FALSE(lane.pad_stub.empty());
            const Pad& pad = b.pads[static_cast<std::size_t>(lane.pad_index)];
            bool on_launch_layer = false;
            for (const auto& cs : pad.copper)
                if ((cs.layer < 0 || cs.layer == lane.pad_layer) && point_in_shape(lane.pad_stub.front(), cs.shape))
                    on_launch_layer = true;
            CHECK(on_launch_layer);
        }

        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 6);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("#3: zero clearance and zero margin still reject touching or crossing foreign lanes") {
        BusHeaderSpec spec;
        spec.rows = 6;
        spec.cols = 2;
        spec.layers = 2;
        spec.pitch_x_um = 1000.0;
        spec.pitch_y_um = 1000.0;
        spec.pad_dia_um = 400.0;
        spec.width_um = 200.0;
        spec.clearance_um = 0.0;
        spec.tht = true;
        spec.scramble_pairs = true;
        const Board b = read_dsn(make_bus_header_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.clearance_margin_um = 0.0;
        opt.routed_margin_um = 0.0;
        opt.hole_clearance_um = 0.0;
        opt.hole_to_hole_um = 0.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        REQUIRE_FALSE(plan.lanes.empty());
        // Verify no two foreign lanes touch or intersect on the same layer (dist > kZeroGap).
        for (std::size_t i = 0; i < plan.lanes.size(); ++i) {
            for (std::size_t j = i + 1; j < plan.lanes.size(); ++j) {
                const auto& a = plan.lanes[i];
                const auto& c = plan.lanes[j];
                if (a.net == c.net) continue;
                if (a.pad_layer == c.pad_layer) {
                    for (std::size_t p = 0; p + 1 < a.pad_stub.size(); ++p)
                        for (std::size_t q = 0; q + 1 < c.pad_stub.size(); ++q) {
                            const Shape sa = Shape::capsule(a.pad_stub[p], a.pad_stub[p + 1], a.width * 0.5);
                            const Shape sc = Shape::capsule(c.pad_stub[q], c.pad_stub[q + 1], c.width * 0.5);
                            CHECK(dist_shape_shape(sa, sc) > kZeroGap);
                        }
                }
            }
        }
        const RouteResult r = route_board(b, opt);
        CHECK(verify_routes(b, r, opt).empty());
    }

    SECTION("#4: saturated channel pitch does not overflow signed-integer arithmetic") {
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.width_um = 1500000.0;  // 1.5 m track width on a 24 mm board
        spec.board_w = 24000.0;
        spec.board_h = 24000.0;
        const Board b = read_dsn(make_bga_dsn(spec));

        RouterOptions opt;
        opt.grid_um = 100.0;
        opt.edge_clearance_um = 300.0;
        const EscapeLanePlan standalone = plan_directional_escape_lanes(b, opt);
        CHECK(standalone.lanes.empty());
        REQUIRE(standalone.report.regions.size() == 1);
        CHECK(standalone.report.regions[0].skip_reason == "channel_pitch_exceeds_grid");

        // Also exercise raw entry point with tiny 0.001 um grid that would saturate ceil_to_cell to 1<<30.
        EscapeGridSpec tiny_grid;
        tiny_grid.g = 0.001;
        tiny_grid.origin = {0.0, 0.0};
        tiny_grid.nx = 1000;
        tiny_grid.ny = 1000;
        const EscapeLanePlan raw =
            detail::plan_directional_escape_lanes_raw(b, opt, tiny_grid, EscapeLaneConfig{}, nullptr);
        CHECK(raw.lanes.empty());
        REQUIRE(raw.report.regions.size() == 1);
        CHECK(raw.report.regions[0].skip_reason == "channel_pitch_exceeds_grid");
    }

    SECTION("#5: coarse grid with two-cell dimension returns cleanly without clamp UB") {
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.board_w = 20000.0;
        spec.board_h = 20000.0;
        const Board b = read_dsn(make_bga_dsn(spec));

        RouterOptions opt;
        opt.grid_um = 25000.0;  // >= board width and height -> resolve_grid yields nx == 2, ny == 2
        opt.edge_clearance_um = 300.0;
        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.enabled);
        CHECK(plan.grid.nx == 2);
        CHECK(plan.grid.ny == 2);
        CHECK(plan.lanes.empty());
    }

    SECTION("#6: quantized sort keys are strictly transitive on epsilon-chained coordinates") {
        // Construct a 1x6 vertical connector whose target coordinates form a 0.6 nm chain
        // (15000.0012, 15000.0006, 15000.0000) with reverse pad indices that previously violated
        // strict weak ordering under pairwise 1e-3 um epsilon comparisons. Set sub-um positions
        // directly on the Board (avoiding 6-sig-fig stream rounding in make_dsn) and assert
        // that the exact 0.6 nm differences are present before planning.
        krtest::BoardSpec s;
        s.w = 30000;
        s.h = 30000;
        s.layers = 2;
        s.width = 150;
        s.clearance = 125;
        std::ostringstream lib;
        lib << "    (image C6";
        for (int r = 0; r < 6; ++r) lib << " (pin P1 " << (r + 1) << " 0 " << ((r - 2.5) * 1270.0) << ")";
        lib << ")\n    (image T1 (pin P1 1 0 0))\n"
            << "    (padstack P1 (shape (circle F.Cu 400)) (shape (circle B.Cu 400)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {
            {"C6", "J1", 6000, 15000},
            {"T1", "TP0", 24000, 15000},
            {"T1", "TP1", 24000, 15000},
            {"T1", "TP2", 24000, 15000},
            {"T1", "TP3", 24000, 17500},
            {"T1", "TP4", 24000, 19000},
            {"T1", "TP5", 24000, 20500},
        };
        for (int r = 0; r < 6; ++r)
            s.nets.push_back({"E_" + std::to_string(r), {"J1-" + std::to_string(r + 1), "TP" + std::to_string(r) + "-1"}});
        Board b = read_dsn(krtest::make_dsn(s));
        auto shift_pad_y = [&](const std::string& ref, double y_exact) {
            for (auto& p : b.pads) {
                if (p.ref != ref) continue;
                const double dy = y_exact - p.pos.y;
                p.pos.y = y_exact;
                for (auto& cs : p.copper) {
                    cs.shape.a.y += dy;
                    cs.shape.b.y += dy;
                    for (auto& pt : cs.shape.pts) pt.y += dy;
                }
            }
        };
        shift_pad_y("TP0", 15000.0012);
        shift_pad_y("TP1", 15000.0006);
        shift_pad_y("TP2", 15000.0000);

        double y0 = 0.0, y1 = 0.0, y2 = 0.0;
        for (const auto& p : b.pads) {
            if (p.ref == "TP0") y0 = p.pos.y;
            if (p.ref == "TP1") y1 = p.pos.y;
            if (p.ref == "TP2") y2 = p.pos.y;
        }
        REQUIRE(std::abs((y0 - y1) - 0.0006) < 1e-9);
        REQUIRE(std::abs((y1 - y2) - 0.0006) < 1e-9);
        REQUIRE(std::abs((y0 - y2) - 0.0012) < 1e-9);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan p1 = plan_directional_escape_lanes(b, opt);
        const EscapeLanePlan p2 = plan_directional_escape_lanes(b, opt);
        CHECK(p1.report.regions_connector == 1);
        CHECK(p1.lanes.size() == p2.lanes.size());
        for (std::size_t i = 0; i < p1.lanes.size(); ++i) {
            CHECK(p1.lanes[i].pad_index == p2.lanes[i].pad_index);
            CHECK(p1.lanes[i].escape_layer == p2.lanes[i].escape_layer);
        }
    }

    SECTION("#7: bus_inversions_after preserves original count on unchanged/failed regions") {
        // Impossible pitch with scrambled targets: 0 lanes commit -> bus_inversions_after MUST
        // equal bus_inversions_before (never falsely drop to 0).
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.pitch_um = 500.0;
        spec.pad_dia_um = 350.0;
        spec.via_dia_um = 1200.0;
        spec.via_drill_um = 800.0;
        spec.width_um = 200.0;
        spec.clearance_um = 200.0;
        spec.board_w = 22000.0;
        spec.board_h = 22000.0;
        spec.swap_bus_pairs = true;
        const Board b = read_dsn(make_bga_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        REQUIRE(plan.report.regions.size() == 1);
        CHECK(plan.report.pads_escaped == 0);
        CHECK(plan.report.bus_inversions_before > 0);
        CHECK(plan.report.bus_inversions_after == plan.report.bus_inversions_before);
        CHECK(plan.report.regions[0].bus_inversions_after == plan.report.regions[0].bus_inversions_before);
    }

    SECTION("#8: incremental mode skips escape lanes for nets already joined by existing copper") {
        // 1x8 vertical connectors J1 (x=6000) and J2 (x=24000); first 4 nets (L_0..L_3) are
        // already joined by existing F.Cu wires in (wiring ...), while L_4..L_7 remain unrouted.
        krtest::BoardSpec s;
        s.w = 30000;
        s.h = 22000;
        s.layers = 2;
        s.width = 150;
        s.clearance = 125;
        std::ostringstream lib;
        lib << "    (image C8";
        for (int r = 0; r < 8; ++r) lib << " (pin P1 " << (r + 1) << " 0 " << ((r - 3.5) * 1500.0) << ")";
        lib << ")\n    (padstack P1 (shape (circle F.Cu 500)) (shape (circle B.Cu 500)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"C8", "J1", 6000, 11000}, {"C8", "J2", 24000, 11000}};
        std::ostringstream wiring;
        for (int r = 0; r < 8; ++r) {
            const std::string nname = "L_" + std::to_string(r);
            s.nets.push_back({nname, {"J1-" + std::to_string(r + 1), "J2-" + std::to_string(r + 1)}});
            if (r < 4) {
                const double y = 11000.0 + (r - 3.5) * 1500.0;
                wiring << "    (wire (path F.Cu 150 6000 " << y << " 24000 " << y << ") (net \"" << nname
                       << "\") (type route))\n";
            }
        }
        s.wiring = wiring.str();
        const Board b = read_dsn(krtest::make_dsn(s));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.incremental = 1;
        opt.escape_lanes = true;

        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_existing == 4);
        CHECK(r.connections_routed == 8);
        // Only the 4 open nets (8 pads across J1 and J2) should be considered routable/escaped.
        REQUIRE(r.escape_lanes.regions.size() == 2);
        CHECK(r.escape_lanes.regions[0].pads_routable == 4);
        CHECK(r.escape_lanes.regions[1].pads_routable == 4);
        CHECK(r.escape_lanes.pads_escaped == 8);
        CHECK(verify_routes(b, r, opt).empty());
        for (int ni = 0; ni < 8; ++ni) CHECK(copper_connected(b, r, ni, /*existing=*/true));
    }
}

TEST_CASE("escape lanes: PR #223 follow-up review regressions (cleanup, rect grid, dedup, verifier rollback)",
          "[escape_lanes]") {
    SECTION("follow-up #1: multi-pad net with cleanup/pull-tight stays physically copper_connected along trimmed lane") {
        // 3-pad nets spanning J1 (2x6 connector with directional escape lanes), mid taps offset
        // in Y to encourage pull-tight straightening along the reserved lanes, and J2 on the right.
        krtest::BoardSpec s;
        s.w = 40000;
        s.h = 26000;
        s.layers = 4;
        s.width = 150;
        s.clearance = 125;
        s.with_via = false;
        s.extra_structure = "    (via \"Via[0-3]_450:200_um\")\n";
        std::ostringstream lib;
        lib << "    (image C2X6";
        int p = 1;
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 2; ++c)
                lib << " (pin PadS " << p++ << " " << ((c - 0.5) * 1270.0) << " " << ((r - 2.5) * 1270.0) << ")";
        lib << ")\n    (image TAP (pin PadT 1 0 0))\n"
            << "    (padstack PadS (shape (circle F.Cu 500)) (attach off))\n"
            << "    (padstack PadT (shape (circle F.Cu 500)) (shape (circle In1.Cu 500)) (shape (circle In2.Cu 500)) (shape (circle B.Cu 500)) (attach off))\n"
            << "    (padstack \"Via[0-3]_450:200_um\" (shape (circle F.Cu 450)) (shape (circle In1.Cu 450)) (shape (circle In2.Cu 450)) (shape (circle B.Cu 450)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"C2X6", "J1", 7000, 13000}, {"C2X6", "J2", 33000, 13000}};
        for (int i = 0; i < 12; ++i) {
            const double ty = 5000.0 + (i % 6) * 3200.0;
            const double tx = 14000.0 + (i / 6) * 6000.0;
            s.comps.push_back({"TAP", "T" + std::to_string(i), tx, ty});
            const int r = i / 2, c = i % 2;
            const int r2 = (r % 2 == 0) ? (r + 1) : (r - 1);
            const int p1 = r * 2 + c + 1;
            const int p2 = r2 * 2 + (1 - c) + 1;
            s.nets.push_back({"MP_" + std::to_string(i),
                              {"J1-" + std::to_string(p1), "T" + std::to_string(i) + "-1", "J2-" + std::to_string(p2)}});
        }
        const Board b = read_dsn(krtest::make_dsn(s));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.cleanup = true;
        opt.escape_lanes = true;

        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.pads_escaped > 0);
        CHECK(r.escape_lanes.pads_used > 0);
        CHECK(r.connections_routed == r.connections);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("follow-up #2: rectangular grid skips sides where ch_steps exceeds transverse dimension") {
        // nx = 301, ny = 101, g = 100 um, width = 15100 um -> ch_steps = 152 (< max(301,101), > ny = 101).
        BusHeaderSpec spec;
        spec.rows = 6;
        spec.cols = 2;
        spec.width_um = 15100.0;
        spec.clearance_um = 100.0;
        spec.layers = 2;
        const Board b = read_dsn(make_bus_header_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        EscapeGridSpec rect_grid;
        rect_grid.g = 100.0;
        rect_grid.origin = {0.0, 0.0};
        rect_grid.nx = 301;
        rect_grid.ny = 101;
        const EscapeLanePlan plan =
            detail::plan_directional_escape_lanes_raw(b, opt, rect_grid, EscapeLaneConfig{}, nullptr);
        CHECK(plan.report.enabled);
        CHECK(plan.lanes.empty());

        // Same rectangular grid check on a BGA region.
        BgaFixtureSpec bspec;
        bspec.n = 4;
        bspec.width_um = 15100.0;
        bspec.clearance_um = 100.0;
        const Board bb = read_dsn(make_bga_dsn(bspec));
        const EscapeLanePlan bplan =
            detail::plan_directional_escape_lanes_raw(bb, opt, rect_grid, EscapeLaneConfig{}, nullptr);
        CHECK(bplan.report.enabled);
        CHECK(bplan.lanes.empty());
    }

    SECTION("follow-up #3: fine-grid long directional escape lanes deduplicate terminals in O(N)") {
        BusHeaderSpec spec;
        spec.rows = 6;
        spec.cols = 2;
        spec.layers = 4;
        spec.tht = false;
        spec.scramble_pairs = true;
        spec.span_x_um = 20000.0;
        const Board b = read_dsn(make_bus_header_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 50.0;  // fine grid -> long multi-hundred-cell lane terminal lists
        opt.escape_lanes = true;
        opt.threads = 1;

        const RouteResult r1 = route_board(b, opt);
        CHECK(r1.escape_lanes.pads_escaped > 0);
        CHECK(r1.connections_routed == r1.connections);
        CHECK(verify_routes(b, r1, opt).empty());
        check_all_routed_connected(b, r1);

        RouterOptions opt4 = opt;
        opt4.threads = 4;
        const RouteResult r4 = route_board(b, opt4);
        CHECK(r1.expansions == r4.expansions);
        CHECK(render_ses(b, r1) == render_ses(b, r4));
    }

    SECTION("follow-up #4: verifier rollback reconciles escape_lanes.pads_used and escape_vias_used") {
        // 1x6 vertical connectors J1 (x=5000) and J2 (x=25000) separated by a full-height
        // claimable solder-mask wall on F.Cu and a solid keepout wall on B.Cu. All 6 nets must
        // cross the single claimable aperture on F.Cu, so verifier rollback drops 5 of 6 nets
        // while keeping only 1 surviving net (2 used escape lanes total, 1 per connector).
        krtest::BoardSpec s;
        s.w = 30000;
        s.h = 18000;
        s.layers = 2;
        s.width = 150;
        s.clearance = 125;
        std::ostringstream lib;
        lib << "    (image C6";
        for (int r = 0; r < 6; ++r) lib << " (pin P1 " << (r + 1) << " 0 " << ((r - 2.5) * 1500.0) << ")";
        lib << ")\n    (padstack P1 (shape (circle F.Cu 500)) (attach off))\n";
        s.extra_library = lib.str();
        s.extra_structure =
            "    (keepout \"kr_graphic|mask|board|F.Cu|0|claim\" (polygon F.Cu 0  14500 -100  15500 -100  15500 18100  14500 18100))\n"
            "    (keepout \"\" (polygon B.Cu 0  14500 -100  15500 -100  15500 18100  14500 18100))\n";
        s.comps = {{"C6", "J1", 5000, 9000}, {"C6", "J2", 25000, 9000}};
        for (int r = 0; r < 6; ++r)
            s.nets.push_back({"M_" + std::to_string(r), {"J1-" + std::to_string(r + 1), "J2-" + std::to_string(r + 1)}});
        const Board b = read_dsn(krtest::make_dsn(s));
        REQUIRE(b.keepouts.size() == 2);
        REQUIRE(b.keepouts[0].claimable);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const RouteResult r = route_board(b, opt);
        REQUIRE(r.nets_dropped_by_verifier == 5);
        CHECK(r.connections_routed == 1);
        CHECK(r.escape_lanes.pads_escaped == 12);
        // Only the 1 surviving net's lanes (at most 2 pads across J1 and J2) may be counted as used.
        CHECK(r.escape_lanes.pads_used <= 2);
        CHECK(r.escape_lanes.pads_used > 0);
        int sum_reg_used = 0, sum_reg_vias = 0;
        for (const auto& reg : r.escape_lanes.regions) {
            sum_reg_used += reg.pads_used;
            sum_reg_vias += reg.escape_vias_used;
        }
        CHECK(sum_reg_used == r.escape_lanes.pads_used);
        CHECK(sum_reg_vias == r.escape_lanes.escape_vias_used);
        CHECK(verify_routes(b, r, opt).empty());
    }
}

TEST_CASE("escape lanes: effective via spans (explicit, backdrilled, default through)", "[escape_lanes]") {
    auto make_4l_bga_board = []() {
        BgaFixtureSpec spec;
        spec.n = 6;
        spec.layers = 4;
        spec.pitch_um = 1200.0;
        spec.pad_dia_um = 500.0;
        spec.width_um = 150.0;
        spec.clearance_um = 125.0;
        spec.via_dia_um = 400.0;
        spec.via_drill_um = 200.0;
        Board b = read_dsn(make_bga_dsn(spec));
        REQUIRE(b.layers.size() == 4);
        REQUIRE(!b.vias.empty());
        return b;
    };

    auto make_grid_for = [](const Board& b, double g) {
        const Box bb = b.outline_bbox();
        EscapeGridSpec gr;
        gr.g = g;
        gr.origin = {bb.x0, bb.y0};
        gr.nx = static_cast<int>(std::floor((bb.x1 - bb.x0) / g)) + 1;
        gr.ny = static_cast<int>(std::floor((bb.y1 - bb.y0) / g)) + 1;
        return gr;
    };

    SECTION("explicit partial span (0..1) overrides legacy top=0..bot=3 and blocks layers 2..3") {
        Board b = make_4l_bga_board();
        for (auto& vp : b.vias) {
            vp.top = 0;
            vp.bot = 3;
            vp.kind = ViaKind::Blind;
            vp.layer_from = 0;
            vp.layer_to = 1;
        }
        REQUIRE(effective_via_span(b, b.vias[0]) == LayerSpan{0, 1});

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan =
            detail::plan_directional_escape_lanes_raw(b, opt, make_grid_for(b, opt.grid_um), EscapeLaneConfig{}, nullptr);
        CHECK(plan.report.pads_escaped > 0);
        int via_lanes = 0;
        for (const auto& lane : plan.lanes) {
            if (!lane.has_via) continue;
            ++via_lanes;
            CHECK(lane.pad_layer >= 0);
            CHECK(lane.pad_layer <= 1);
            CHECK(lane.escape_layer >= 0);
            CHECK(lane.escape_layer <= 1);
        }
        CHECK(via_lanes > 0);

        // Place the remote pad on unreachable layer 2 directly over an escaped via's XY, and block
        // wires on layer 2 across the board (Kind::Wire does not block the 0..1 escape via or its
        // layer 0/1 copper). With legacy top=0..bot=3, add_escape_terms() would expose layer 2 at
        // the escape via and falsely connect the two pads with disconnected copper; with
        // effective_via_span() == {0, 1}, layer 2 is not exposed and target_net cannot connect.
        const PlannedEscapeLane* via_lane = nullptr;
        for (const auto& lane : plan.lanes) {
            if (lane.has_via) {
                via_lane = &lane;
                break;
            }
        }
        REQUIRE(via_lane != nullptr);
        Board b_unreach = b;
        const int target_net = via_lane->net;
        REQUIRE(target_net >= 0);
        REQUIRE(b_unreach.nets[static_cast<std::size_t>(target_net)].pads.size() == 2);
        const int remote_pi = (b_unreach.nets[static_cast<std::size_t>(target_net)].pads[0] == via_lane->pad_index)
                                  ? b_unreach.nets[static_cast<std::size_t>(target_net)].pads[1]
                                  : b_unreach.nets[static_cast<std::size_t>(target_net)].pads[0];
        Pad& rpad = b_unreach.pads[static_cast<std::size_t>(remote_pi)];
        rpad.pos = via_lane->via_pos;
        rpad.copper = {{2, Shape::circle(via_lane->via_pos, 140.0)}};
        Keepout no_wire_l2;
        no_wire_l2.kind = Keepout::Kind::Wire;
        no_wire_l2.layer = 2;
        const Box bb_unreach = b_unreach.outline_bbox();
        no_wire_l2.shape = Shape::rect(bb_unreach.x0, bb_unreach.y0, bb_unreach.x1, bb_unreach.y1);
        b_unreach.keepouts.push_back(no_wire_l2);

        const RouteResult r = route_board(b_unreach, opt);
        CHECK(r.escape_lanes.pads_escaped > 0);
        CHECK(verify_routes(b_unreach, r, opt).empty());
        // The net with one F.Cu pad and one In2.Cu pad cannot connect via a 0..1 blind via.
        CHECK_FALSE(copper_connected(b_unreach, r, target_net));
        CHECK(r.nets[static_cast<std::size_t>(target_net)].wires.empty());
        CHECK(r.nets[static_cast<std::size_t>(target_net)].vias.empty());
    }

    SECTION("backdrilled through via (top=0..bot=3, backdrill 2..3 -> effective 0..1) blocks layers 2..3") {
        Board b = make_4l_bga_board();
        b.via_span_rules.backdrill_allowed = true;
        for (auto& vp : b.vias) {
            vp.top = 0;
            vp.bot = 3;
            vp.kind = ViaKind::Through;
            vp.layer_from = 0;
            vp.layer_to = 3;
            vp.backdrill_from = 2;
            vp.backdrill_to = 3;
            vp.backdrill_diameter = vp.drill + 50;
        }
        REQUIRE(effective_via_span(b, b.vias[0]) == LayerSpan{0, 1});

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan =
            detail::plan_directional_escape_lanes_raw(b, opt, make_grid_for(b, opt.grid_um), EscapeLaneConfig{}, nullptr);
        CHECK(plan.report.pads_escaped > 0);
        int via_lanes = 0;
        for (const auto& lane : plan.lanes) {
            if (!lane.has_via) continue;
            ++via_lanes;
            CHECK(lane.pad_layer >= 0);
            CHECK(lane.pad_layer <= 1);
            CHECK(lane.escape_layer >= 0);
            CHECK(lane.escape_layer <= 1);
        }
        CHECK(via_lanes > 0);

        // Route the full board (remote pads are THT / reachable on layers 0..1) and verify
        // zero DRC errors and physical copper connectivity respecting the backdrilled span.
        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.pads_escaped > 0);
        CHECK(r.escape_lanes.pads_used > 0);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("default through via with uninitialized legacy top=0, bot=0 still admits all 4 layers") {
        Board b = make_4l_bga_board();
        for (auto& vp : b.vias) {
            vp.top = 0;
            vp.bot = 0;
            vp.kind = ViaKind::Through;
            vp.layer_from = -1;
            vp.layer_to = -1;
            vp.backdrill_from = -1;
            vp.backdrill_to = -1;
        }
        REQUIRE(effective_via_span(b, b.vias[0]) == LayerSpan{0, 3});

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan =
            detail::plan_directional_escape_lanes_raw(b, opt, make_grid_for(b, opt.grid_um), EscapeLaneConfig{}, nullptr);
        CHECK(plan.report.pads_escaped > 0);
        int inner_via_lanes = 0;
        int deep_via_lanes = 0;
        for (const auto& lane : plan.lanes) {
            if (!lane.has_via) continue;
            if (lane.escape_layer >= 1) ++inner_via_lanes;
            if (lane.escape_layer >= 2) ++deep_via_lanes;
        }
        CHECK(inner_via_lanes > 0);
        CHECK(deep_via_lanes > 0);

        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == r.connections);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);

        // Verify SES writer serializes the resolved effective span (all 4 layers), not top..bot (0..0).
        const std::string ses_text = render_ses(b, r);
        const SNode ses = parse_sexpr(ses_text);
        const SNode* lib = ses.find("routes")->find("library_out");
        REQUIRE(lib != nullptr);
        const auto padstacks = lib->find_all("padstack");
        REQUIRE(!padstacks.empty());
        const auto shapes = padstacks[0]->find_all("shape");
        REQUIRE(shapes.size() == 4);
        CHECK(shapes[0]->find("circle")->atom_at(1) == "F.Cu");
        CHECK(shapes[1]->find("circle")->atom_at(1) == "In1.Cu");
        CHECK(shapes[2]->find("circle")->atom_at(1) == "In2.Cu");
        CHECK(shapes[3]->find("circle")->atom_at(1) == "B.Cu");
    }

    SECTION("half-specified invalid via span is rejected even when legacy top=0..bot=3") {
        Board b = make_4l_bga_board();
        for (auto& vp : b.vias) {
            vp.top = 0;
            vp.bot = 3;
            vp.kind = ViaKind::Blind;
            vp.layer_from = 0;
            vp.layer_to = -1;  // invalid half-specified span
        }
        REQUIRE_FALSE(effective_via_span(b, b.vias[0]).valid(static_cast<int>(b.layers.size())));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan =
            detail::plan_directional_escape_lanes_raw(b, opt, make_grid_for(b, opt.grid_um), EscapeLaneConfig{}, nullptr);
        for (const auto& lane : plan.lanes) {
            CHECK_FALSE(lane.has_via);
        }
    }
}

TEST_CASE("escape lanes: PR #223 9-thread review regressions", "[escape_lanes]") {
    auto make_4l_bga = []() {
        BgaFixtureSpec spec;
        spec.n = 6;
        spec.layers = 4;
        spec.pitch_um = 1200.0;
        spec.pad_dia_um = 500.0;
        spec.width_um = 150.0;
        spec.clearance_um = 125.0;
        spec.via_dia_um = 400.0;
        spec.via_drill_um = 200.0;
        return read_dsn(make_bga_dsn(spec));
    };

    SECTION("thread #1: Board::via_span_rules rejects forbidden drill pairs, backdrills, and stub/size violations") {
        // 1a. 0..3 through via rejected when enforce_drill_pairs permits only 0..1 blind vias.
        Board b = make_4l_bga();
        b.via_span_rules.enforce_drill_pairs = true;
        DrillPairRule dp;
        dp.kind = ViaKind::Blind;
        dp.layer_from = 0;
        dp.layer_to = 1;
        b.via_span_rules.drill_pairs.push_back(dp);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;
        opt.verify = false;  // even with verify=false, planner must not emit forbidden vias

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        for (const auto& lane : plan.lanes) CHECK_FALSE(lane.has_via);

        // 1b. Backdrilled via rejected when backdrill_allowed is false.
        Board b_bd = make_4l_bga();
        b_bd.via_span_rules.backdrill_allowed = false;
        for (auto& vp : b_bd.vias) {
            vp.kind = ViaKind::Through;
            vp.layer_from = 0;
            vp.layer_to = 3;
            vp.backdrill_from = 2;
            vp.backdrill_to = 3;
        }
        const EscapeLanePlan plan_bd = plan_directional_escape_lanes(b_bd, opt);
        for (const auto& lane : plan_bd.lanes) CHECK_FALSE(lane.has_via);

        // 1c. Diameter floor and max_stub_layers rules enforced.
        Board b_sz = make_4l_bga();
        b_sz.via_span_rules.enforce_drill_pairs = true;
        DrillPairRule dp_big;
        dp_big.kind = ViaKind::Through;
        dp_big.layer_from = 0;
        dp_big.layer_to = 3;
        dp_big.min_diameter_um = 500.0;  // board via is 400 um < 500 um
        b_sz.via_span_rules.drill_pairs.push_back(dp_big);
        const EscapeLanePlan plan_sz = plan_directional_escape_lanes(b_sz, opt);
        for (const auto& lane : plan_sz.lanes) CHECK_FALSE(lane.has_via);

        Board b_stub = make_4l_bga();
        b_stub.via_span_rules.max_stub_layers = 0;  // 0..3 through via escaping 0->1 leaves 2-layer stub
        const EscapeLanePlan plan_stub = plan_directional_escape_lanes(b_stub, opt);
        for (const auto& lane : plan_stub.lanes) {
            if (lane.has_via) CHECK(lane.escape_layer == 3);  // only 0->3 has 0 stub layers
        }
    }

    SECTION("thread #2: active via-in-pad policy rejects illegal dogbones and falls back cleanly") {
        // 4x4 BGA at 1200 um pitch with 1000 um SMD pads (radius 500 um), 400 um / 180 um drill
        // vias, 150 um clearance (+10 um margin), and 200 um grid:
        // - The midpoint dogbone (+-600, +-600) is 848.5 um from adjacent pads (gap 348.5 < 360 um)
        //   and every outward/axis snap is closer still -> statically blocked by neighbor pads.
        // - Only the inward snap (+-400, +-400) clears neighbor pads (dist 894.4 um, gap 394.4 >= 360 um),
        //   and sits 565.7 um from its own pad center (edge distance 65.7 um < 90 um drill radius),
        //   putting the via drill directly inside its own SMD pad so the planner's via-in-pad
        //   policy is exercised without relying on verifier rollback.
        BgaFixtureSpec spec;
        spec.n = 4;
        spec.layers = 4;
        spec.pitch_um = 1200.0;
        spec.pad_dia_um = 1000.0;
        spec.width_um = 100.0;
        spec.clearance_um = 150.0;
        spec.via_dia_um = 400.0;
        spec.via_drill_um = 180.0;
        spec.swap_bus_pairs = false;  // keep outer-ring pads on 0-via straight F.Cu escapes

        auto count_via_lanes = [](const Board& board, const EscapeLanePlan& plan, int& in_pad_hits) {
            int n_via = 0;
            in_pad_hits = 0;
            for (const auto& lane : plan.lanes) {
                if (!lane.has_via) continue;
                ++n_via;
                const ViaPadstack& vp = board.vias[static_cast<std::size_t>(lane.via_padstack)];
                bool hits = false;
                for (int pi : board.nets[static_cast<std::size_t>(lane.net)].pads) {
                    const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                    for (const auto& cs : pad.copper) {
                        if (dist_point_shape(lane.via_pos, cs.shape) < vp.drill * 0.5 + 1e-3) {
                            hits = true;
                            break;
                        }
                    }
                    if (hits) break;
                }
                if (hits) ++in_pad_hits;
            }
            return n_via;
        };

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 200.0;
        opt.escape_lanes = true;

        RouterOptions opt_noverify = opt;
        opt_noverify.verify = false;

        // 1. Global via-in-pad disabled: planner refuses all in-pad dogbone candidates directly.
        Board b_forbid = read_dsn(make_bga_dsn(spec));
        b_forbid.via_span_rules.via_in_pad.enforce = true;
        b_forbid.via_span_rules.via_in_pad.allow_global = false;
        int forbid_in_pad = 0;
        const EscapeLanePlan plan_forbid = plan_directional_escape_lanes(b_forbid, opt_noverify);
        CHECK(count_via_lanes(b_forbid, plan_forbid, forbid_in_pad) == 0);
        CHECK(forbid_in_pad == 0);
        const RouteResult r_forbid_nv = route_board(b_forbid, opt_noverify);
        CHECK(r_forbid_nv.escape_lanes.escape_vias_used == 0);
        const RouteResult r_forbid = route_board(b_forbid, opt);
        CHECK(r_forbid.escape_lanes.escape_vias_used == 0);
        CHECK(verify_routes(b_forbid, r_forbid, opt).empty());
        check_all_routed_connected(b_forbid, r_forbid);

        // 2. RequirePluggedOrCapped with uncapped via (plugged_or_capped == false):
        //    refused directly by the planner even when verification is disabled.
        Board b_bare = read_dsn(make_bga_dsn(spec));
        b_bare.via_span_rules.via_in_pad.enforce = true;
        b_bare.via_span_rules.via_in_pad.allow_global = true;
        b_bare.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::RequirePluggedOrCapped;
        b_bare.vias[0].plugged_or_capped = false;
        int bare_in_pad = 0;
        const EscapeLanePlan plan_bare = plan_directional_escape_lanes(b_bare, opt_noverify);
        CHECK(count_via_lanes(b_bare, plan_bare, bare_in_pad) == 0);
        CHECK(bare_in_pad == 0);
        const RouteResult r_bare_nv = route_board(b_bare, opt_noverify);
        CHECK(r_bare_nv.escape_lanes.escape_vias_used == 0);
        const RouteResult r_bare = route_board(b_bare, opt);
        CHECK(r_bare.escape_lanes.escape_vias_used == 0);
        CHECK(verify_routes(b_bare, r_bare, opt).empty());
        check_all_routed_connected(b_bare, r_bare);

        // 3. RequirePluggedOrCapped with capped via (plugged_or_capped == true):
        //    all 4 interior in-pad dogbone lanes are retained (with and without verify=true).
        Board b_cap = b_bare;
        b_cap.vias[0].plugged_or_capped = true;
        int cap_in_pad = 0;
        const EscapeLanePlan plan_cap = plan_directional_escape_lanes(b_cap, opt_noverify);
        const int cap_vias = count_via_lanes(b_cap, plan_cap, cap_in_pad);
        CHECK(cap_vias == 4);
        CHECK(cap_in_pad == cap_vias);
        const RouteResult r_cap_nv = route_board(b_cap, opt_noverify);
        CHECK(r_cap_nv.escape_lanes.escape_vias_used == 4);
        CHECK(verify_routes(b_cap, r_cap_nv, opt).empty());
        check_all_routed_connected(b_cap, r_cap_nv);
        const RouteResult r_cap = route_board(b_cap, opt);
        CHECK(r_cap.escape_lanes.escape_vias_used == 4);
        CHECK(verify_routes(b_cap, r_cap, opt).empty());
        check_all_routed_connected(b_cap, r_cap);
    }

    SECTION("thread #3: blind 0..1 SES padstack emits strictly F.Cu and In1.Cu shapes") {
        Board b = make_4l_bga();
        for (auto& vp : b.vias) {
            vp.top = 0;
            vp.bot = 3;  // stale legacy bounds
            vp.kind = ViaKind::Blind;
            vp.layer_from = 0;
            vp.layer_to = 1;
        }
        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;
        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.escape_vias_used > 0);
        const SNode ses = parse_sexpr(render_ses(b, r));
        const auto padstacks = ses.find("routes")->find("library_out")->find_all("padstack");
        REQUIRE(!padstacks.empty());
        const auto shapes = padstacks[0]->find_all("shape");
        REQUIRE(shapes.size() == 2);
        CHECK(shapes[0]->find("circle")->atom_at(1) == "F.Cu");
        CHECK(shapes[1]->find("circle")->atom_at(1) == "In1.Cu");
    }

    SECTION("thread #5: span-aware via clearance allows F.Cu..In1.Cu blind escape over B.Cu-only keepout") {
        Board b = make_4l_bga();
        for (auto& vp : b.vias) {
            vp.top = 0;
            vp.bot = 1;
            vp.kind = ViaKind::Blind;
            vp.layer_from = 0;
            vp.layer_to = 1;
        }
        // Place a B.Cu-only (layer 3) keepout directly across the entire BGA footprint.
        // A full-stack layer=-1 check would reject every blind via; span-aware checking must allow them.
        Keepout bcu_ko;
        bcu_ko.kind = Keepout::Kind::All;
        bcu_ko.layer = 3;
        bcu_ko.shape = Shape::rect(11000.0, 11000.0, 21000.0, 21000.0);
        b.keepouts.push_back(bcu_ko);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_bga == 1);
        CHECK(plan.report.escape_vias > 0);
        for (const auto& lane : plan.lanes) {
            if (lane.has_via) CHECK(lane.escape_layer <= 1);
        }
        // Keep GridRouter's outer routing on layers 0..1 (the blind via's span) with wire keepouts
        // on layers 2..3 while retaining `bcu_ko` (Kind::All on B.Cu directly under the BGA).
        const Box bb_b = b.outline_bbox();
        for (int wl : {2, 3}) {
            Keepout wk;
            wk.kind = Keepout::Kind::Wire;
            wk.layer = wl;
            wk.shape = Shape::rect(bb_b.x0, bb_b.y0, bb_b.x1, bb_b.y1);
            b.keepouts.push_back(wk);
        }
        const RouteResult r = route_board(b, opt);
        CHECK(r.escape_lanes.escape_vias > 0);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("thread #6: 45-degree rotated 4x4 BGA and 2x6 connector are detected and escaped cleanly") {
        // 6a. 45-degree rotated 4x4 BGA on a 4-layer board.
        constexpr double kInvSqrt2 = 0.7071067811865475244;
        {
            krtest::BoardSpec s;
            s.w = 32000;
            s.h = 32000;
            s.layers = 4;
            s.width = 150;
            s.clearance = 125;
            s.with_via = false;
            s.extra_structure = "    (via \"Via[0-3]_400:200_um\")\n";
            std::ostringstream lib;
            lib << "    (image BGA45";
            const double pitch = 1400.0;
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    const double lu = (c - 1.5) * pitch;
                    const double lv = (r - 1.5) * pitch;
                    const double wx = (lu - lv) * kInvSqrt2;
                    const double wy = (lu + lv) * kInvSqrt2;
                    lib << " (pin BP R" << r << "C" << c << " " << wx << " " << wy << ")";
                }
            }
            lib << ")\n    (image Tgt (pin TP 1 0 0))\n"
                << "    (padstack BP (shape (circle F.Cu 450)) (attach off))\n"
                << "    (padstack TP (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) "
                << "(shape (circle In2.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
                << "    (padstack \"Via[0-3]_400:200_um\" (shape (circle F.Cu 400)) (shape (circle In1.Cu 400)) "
                << "(shape (circle In2.Cu 400)) (shape (circle B.Cu 400)) (attach off))\n";
            s.extra_library = lib.str();
            s.comps = {{"BGA45", "U_ROT", 16000, 16000}};
            int idx = 0;
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    const double ang = (2.0 * 3.14159265358979323846 * idx) / 16.0;
                    const double tx = 16000.0 + 12500.0 * std::cos(ang);
                    const double ty = 16000.0 + 12500.0 * std::sin(ang);
                    const std::string tref = "T" + std::to_string(idx);
                    s.comps.push_back({"Tgt", tref, tx, ty});
                    s.nets.push_back({"N" + std::to_string(idx),
                                      {"U_ROT-R" + std::to_string(r) + "C" + std::to_string(c), tref + "-1"}});
                    ++idx;
                }
            }
            const Board b = read_dsn(krtest::make_dsn(s));
            RouterOptions opt;
            opt.edge_clearance_um = 300.0;
            opt.grid_um = 100.0;
            opt.escape_lanes = true;

            const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
            CHECK(plan.report.regions_bga == 1);
            CHECK(plan.report.regions_irregular_skipped == 0);
            REQUIRE(plan.report.regions.size() == 1);
            CHECK(plan.report.regions[0].rows == 4);
            CHECK(plan.report.regions[0].cols == 4);
            CHECK(plan.report.pads_escaped >= 12);

            const RouteResult r = route_board(b, opt);
            CHECK(r.connections_routed == 16);
            CHECK(verify_routes(b, r, opt).empty());
            check_all_routed_connected(b, r);
        }

        // 6b. 45-degree rotated 2x6 connector.
        {
            krtest::BoardSpec s;
            s.w = 34000;
            s.h = 34000;
            s.layers = 4;
            s.width = 150;
            s.clearance = 125;
            s.with_via = false;
            s.extra_structure = "    (via \"Via[0-3]_400:200_um\")\n";
            std::ostringstream lib;
            lib << "    (image C45";
            int pid = 1;
            for (int r = 0; r < 6; ++r) {
                for (int c = 0; c < 2; ++c) {
                    const double lu = (c - 0.5) * 1600.0;
                    const double lv = (r - 2.5) * 1600.0;
                    const double wx = (lu - lv) * kInvSqrt2;
                    const double wy = (lu + lv) * kInvSqrt2;
                    lib << " (pin CP " << pid++ << " " << wx << " " << wy << ")";
                }
            }
            lib << ")\n    (image Tgt (pin TP 1 0 0))\n"
                << "    (padstack CP (shape (circle F.Cu 500)) (attach off))\n"
                << "    (padstack TP (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) "
                << "(shape (circle In2.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
                << "    (padstack \"Via[0-3]_400:200_um\" (shape (circle F.Cu 400)) (shape (circle In1.Cu 400)) "
                << "(shape (circle In2.Cu 400)) (shape (circle B.Cu 400)) (attach off))\n";
            s.extra_library = lib.str();
            s.comps = {{"C45", "J_ROT", 12000, 17000}};
            for (int i = 0; i < 12; ++i) {
                const std::string tref = "R" + std::to_string(i);
                s.comps.push_back({"Tgt", tref, 28000.0, 6000.0 + i * 2000.0});
                s.nets.push_back({"B" + std::to_string(i), {"J_ROT-" + std::to_string(i + 1), tref + "-1"}});
            }
            const Board b = read_dsn(krtest::make_dsn(s));
            RouterOptions opt;
            opt.edge_clearance_um = 300.0;
            opt.grid_um = 100.0;
            opt.escape_lanes = true;

            const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
            CHECK(plan.report.regions_connector == 1);
            CHECK(plan.report.pads_escaped > 0);
            const RouteResult r = route_board(b, opt);
            CHECK(r.connections_routed == 12);
            CHECK(verify_routes(b, r, opt).empty());
            check_all_routed_connected(b, r);
        }
    }

    SECTION("thread #7: 10x10 depopulated-centre BGA (4x4 hole, 84 balls) is BgaArray, not hollow_package") {
        krtest::BoardSpec s;
        s.w = 40000;
        s.h = 40000;
        s.layers = 6;
        s.width = 125;
        s.clearance = 100;
        s.with_via = false;
        s.extra_structure = "    (via \"Via[0-5]_350:180_um\")\n";
        std::ostringstream lib;
        lib << "    (image BGA10_DEPOP";
        std::vector<std::string> bga_pins;
        for (int r = 0; r < 10; ++r) {
            for (int c = 0; c < 10; ++c) {
                if (r >= 3 && r <= 6 && c >= 3 && c <= 6) continue;  // 4x4 central hole -> 84 balls, 48 interior
                const std::string pn = "R" + std::to_string(r) + "C" + std::to_string(c);
                bga_pins.push_back(pn);
                lib << " (pin BP " << pn << " " << ((c - 4.5) * 1000.0) << " " << ((r - 4.5) * 1000.0) << ")";
            }
        }
        lib << ")\n    (image Tgt (pin TP 1 0 0))\n"
            << "    (padstack BP (shape (circle F.Cu 400)) (attach off))\n"
            << "    (padstack TP (shape (circle F.Cu 500)) (shape (circle In1.Cu 500)) "
            << "(shape (circle In2.Cu 500)) (shape (circle In3.Cu 500)) (shape (circle In4.Cu 500)) "
            << "(shape (circle B.Cu 500)) (attach off))\n"
            << "    (padstack \"Via[0-5]_350:180_um\" (shape (circle F.Cu 350)) (shape (circle In1.Cu 350)) "
            << "(shape (circle In2.Cu 350)) (shape (circle In3.Cu 350)) (shape (circle In4.Cu 350)) "
            << "(shape (circle B.Cu 350)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"BGA10_DEPOP", "U_DEPOP", 20000, 20000}};
        REQUIRE(bga_pins.size() == 84);
        for (std::size_t i = 0; i < bga_pins.size(); ++i) {
            const double ang = (2.0 * 3.14159265358979323846 * static_cast<double>(i)) / 84.0;
            const double tx = 20000.0 + 17500.0 * std::cos(ang);
            const double ty = 20000.0 + 17500.0 * std::sin(ang);
            const std::string tref = "D" + std::to_string(i);
            s.comps.push_back({"Tgt", tref, tx, ty});
            s.nets.push_back({"DN" + std::to_string(i), {"U_DEPOP-" + bga_pins[i], tref + "-1"}});
        }
        const Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_bga == 1);
        CHECK(plan.report.regions_irregular_skipped == 0);
        REQUIRE(plan.report.regions.size() == 1);
        CHECK(plan.report.regions[0].kind == EscapeRegionKind::BgaArray);
        CHECK(plan.report.regions[0].rows == 10);
        CHECK(plan.report.regions[0].cols == 10);
        CHECK(plan.report.regions[0].pads_total == 84);
        CHECK(plan.report.pads_escaped > 0);
    }

    SECTION("thread #8: extreme 1e12 um connector row pitch saturates cleanly without UB") {
        // Construct a regular 1x6 vertical connector with 1e12 um row pitch directly on Board so
        // clear_gap / ch_um (~3.2e9) exceeds INT_MAX and exercises detail::floor_to_cell().
        Board b;
        b.layers = {{"F.Cu", false}, {"B.Cu", false}};
        b.boundaries = {{{-1e13, -1e13}, {1e13, -1e13}, {1e13, 1e13}, {-1e13, 1e13}}};
        b.default_width = 150.0;
        b.default_clearance = 125.0;
        ViaPadstack vp;
        vp.name = "V";
        vp.diameter = 400.0;
        vp.drill = 200.0;
        vp.top = 0;
        vp.bot = 1;
        b.vias.push_back(vp);
        for (int i = 0; i < 6; ++i) {
            const double y = static_cast<double>(i) * 1.0e12;
            Pad p1;
            p1.ref = "J_HUGE";
            p1.pin = std::to_string(i + 1);
            p1.net = i;
            p1.pos = {1000.0, y};
            p1.copper = {{0, Shape::circle(p1.pos, 250.0)}};
            Pad p2;
            p2.ref = "T" + std::to_string(i);
            p2.pin = "1";
            p2.net = i;
            p2.pos = {20000.0, y};
            p2.copper = {{0, Shape::circle(p2.pos, 250.0)}};
            const int i1 = static_cast<int>(b.pads.size());
            b.pads.push_back(p1);
            const int i2 = static_cast<int>(b.pads.size());
            b.pads.push_back(p2);
            Net n;
            n.name = "H" + std::to_string(i);
            n.pads = {i1, i2};
            n.width = 150.0;
            n.clearance = 125.0;
            n.via = 0;
            b.nets.push_back(n);
        }
        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        EscapeGridSpec gr;
        gr.g = 312.5;
        gr.origin = {0.0, 0.0};
        gr.nx = 500;
        gr.ny = 500;
        const EscapeLanePlan plan =
            detail::plan_directional_escape_lanes_raw(b, opt, gr, EscapeLaneConfig{true}, nullptr);
        CHECK(plan.report.enabled);
        CHECK(plan.report.regions_connector == 1);
    }

    SECTION("thread #9: cancellation polls inside component analysis/planning and rolls back interrupted region") {
        BusHeaderSpec spec;
        spec.rows = 8;
        spec.cols = 2;
        spec.layers = 4;
        spec.tht = false;
        spec.scramble_pairs = true;
        const Board b = read_dsn(make_bus_header_dsn(spec));

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        // 9a. Immediate cancellation stops before planning any region.
        int polls_imm = 0;
        opt.cancel = [&]() {
            ++polls_imm;
            return true;
        };
        const EscapeLanePlan p_imm = plan_directional_escape_lanes(b, opt);
        CHECK(polls_imm >= 1);
        CHECK(p_imm.lanes.empty());
        CHECK(p_imm.report.regions.empty());

        // 9b. Mid-run cancellation after J1 finishes and while J2 is in progress preserves J1
        // and rolls back J2 completely (zero partial lanes from J2).
        int total_polls = 0;
        opt.cancel = [&]() {
            ++total_polls;
            return false;
        };
        const EscapeLanePlan p_full = plan_directional_escape_lanes(b, opt);
        REQUIRE(p_full.report.regions_connector == 2);
        REQUIRE(total_polls > 20);

        int polls_mid = 0;
        const int stop_at = total_polls / 2;
        opt.cancel = [&]() { return ++polls_mid >= stop_at; };
        const EscapeLanePlan p_mid = plan_directional_escape_lanes(b, opt);
        CHECK(p_mid.report.regions.size() < p_full.report.regions.size());
        // Every lane in p_mid must belong strictly to completed regions (no partial rollback leftovers).
        std::set<std::string> completed_refs;
        for (const auto& reg : p_mid.report.regions) completed_refs.insert(reg.ref);
        for (const auto& lane : p_mid.lanes) CHECK(completed_refs.count(lane.part_ref) == 1);

        // 9c. Cancellation wired through route_board() sets stopped_early and exits cleanly.
        opt.cancel_poll_ms = 0;
        opt.cancel = []() { return true; };
        const RouteResult r_stop = route_board(b, opt);
        CHECK(r_stop.stopped_early);
        CHECK(r_stop.escape_lanes.pads_escaped == 0);
    }
}

TEST_CASE("escape lanes: PR #223 round-4 via-span regressions", "[escape_lanes][ses]") {
    SECTION("r4 #1: max_stub_layers=0 filters intermediate-layer escape terminals and revalidates retained vias") {
        BgaFixtureSpec spec;
        spec.n = 6;
        spec.layers = 4;
        spec.pitch_um = 1200.0;
        spec.pad_dia_um = 500.0;
        spec.width_um = 150.0;
        spec.clearance_um = 125.0;
        spec.via_dia_um = 400.0;
        spec.via_drill_um = 200.0;
        Board b = read_dsn(make_bga_dsn(spec));
        b.via_span_rules.max_stub_layers = 0;  // 0..3 through via may only transition 0 <-> 3

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        const PlannedEscapeLane* via_lane = nullptr;
        for (const auto& lane : plan.lanes) {
            if (lane.has_via) {
                CHECK(lane.escape_layer == 3);
                if (!via_lane) via_lane = &lane;
            }
        }
        REQUIRE(via_lane != nullptr);

        // Move the remote pad of `via_lane->net` onto intermediate layer 1 (In1.Cu) right at
        // `via_lane->via_pos` and block In1.Cu wires: add_escape_terms() must NOT expose layer 1
        // on the 0..3 via, so routing never joins layer 1 and drops the layer-3 lane into a
        // 2-layer barrel stub violating max_stub_layers = 0.
        Board b_int = b;
        const int target_net = via_lane->net;
        const int remote_pi = (b_int.nets[static_cast<std::size_t>(target_net)].pads[0] == via_lane->pad_index)
                                  ? b_int.nets[static_cast<std::size_t>(target_net)].pads[1]
                                  : b_int.nets[static_cast<std::size_t>(target_net)].pads[0];
        Pad& rpad = b_int.pads[static_cast<std::size_t>(remote_pi)];
        rpad.pos = via_lane->via_pos;
        rpad.copper = {{1, Shape::circle(via_lane->via_pos, 140.0)}};
        Keepout no_w1;
        no_w1.kind = Keepout::Kind::Wire;
        no_w1.layer = 1;
        const Box bb = b_int.outline_bbox();
        no_w1.shape = Shape::rect(bb.x0, bb.y0, bb.x1, bb.y1);
        b_int.keepouts.push_back(no_w1);

        RouterOptions opt_nv = opt;
        opt_nv.verify = false;  // even with verify=false, no stub-violating escape via may be emitted
        const RouteResult r_nv = route_board(b_int, opt_nv);
        CHECK(r_nv.nets[static_cast<std::size_t>(target_net)].vias.empty());
        // Verify no escape via of target_net violated stub limits.
        const auto issues = validate_via_span_rules(b_int, r_nv);
        for (const auto& iss : issues) {
            CHECK(iss.net != target_net);
        }

        const RouteResult r_v = route_board(b_int, opt);
        CHECK(verify_routes(b_int, r_v, opt).empty());
        CHECK(r_v.nets[static_cast<std::size_t>(target_net)].vias.empty());
    }

    SECTION("r4 #2: write_ses resolves kept FixedVia span overrides into distinct padstack definitions") {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 14000;
        s.layers = 4;
        s.width = 150;
        s.clearance = 125;
        s.with_via = false;
        s.extra_structure =
            "    (via \"Via[0-3]_400:200_um\")\n"
            "    (keepout \"\" (polygon F.Cu 0 11000 -100 13000 -100 13000 14100 11000 14100))\n";
        s.extra_library =
            "    (image P (pin Pad1 1 0 0))\n"
            "    (padstack Pad1 (shape (circle F.Cu 500)) (attach off))\n"
            "    (padstack \"Via[0-3]_400:200_um\" (shape (circle F.Cu 400)) (shape (circle In1.Cu 400)) "
            "(shape (circle In2.Cu 400)) (shape (circle B.Cu 400)) (attach off))\n";
        s.comps = {{"P", "U1", 4000, 7000}, {"P", "U2", 20000, 7000}};
        s.nets = {{"SIG", {"U1-1", "U2-1"}}, {"KEEP", {}}};
        Board b = read_dsn(krtest::make_dsn(s));
        REQUIRE(b.vias.size() == 1);
        // Base padstack has legacy top=0..bot=3 and explicit blind span 0..1.
        b.vias[0].kind = ViaKind::Blind;
        b.vias[0].layer_from = 0;
        b.vias[0].layer_to = 1;
        // Kept FixedVia overrides its instance span back to 0..3 (full through).
        FixedVia fv;
        fv.net = 1;
        fv.padstack = 0;
        fv.pos = {2000.0, 2000.0};
        fv.kind = ViaKind::Through;
        fv.layer_from = 0;
        fv.layer_to = 3;
        b.fixed_vias.push_back(fv);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.escape_lanes = false;  // verify fix holds even with --escape-lanes OFF
        const RouteResult r = route_board(b, opt);
        REQUIRE(r.nets[0].complete());

        const SNode ses = parse_sexpr(render_ses(b, r));
        const auto padstacks = ses.find("routes")->find("library_out")->find_all("padstack");
        std::map<std::string, std::size_t> ps_layers;
        for (const SNode* ps : padstacks) ps_layers[ps->atom_at(1)] = ps->find_all("shape").size();
        // Base padstack (used by routed vias) keeps 2 layers (0..1); override padstack emits 4 layers (0..3).
        CHECK(ps_layers["Via[0-3]_400:200_um"] == 2);
        CHECK(ps_layers["Via[0-3]_400:200_um__span_0_3"] == 4);

        // Kept FixedVia in network_out must reference the 4-layer override padstack.
        bool saw_keep_override = false;
        for (const SNode* net_n : ses.find("routes")->find("network_out")->find_all("net")) {
            if (net_n->atom_at(1) == "KEEP") {
                const auto vias = net_n->find_all("via");
                REQUIRE(vias.size() == 1);
                CHECK(vias[0]->atom_at(1) == "Via[0-3]_400:200_um__span_0_3");
                saw_keep_override = true;
            }
        }
        CHECK(saw_keep_override);
    }

    SECTION("r4 #3: write_ses preserves non-degenerate legacy DSN blind padstack top/bot bounds") {
        krtest::BoardSpec s;
        s.w = 20000;
        s.h = 12000;
        s.layers = 4;
        s.width = 150;
        s.clearance = 125;
        s.with_via = false;
        s.extra_structure = "    (via \"Via[0-3]_500:250_um\")\n    (via \"Via[0-1]_350:150_um\")\n";
        s.extra_library =
            "    (image P (pin Pad1 1 0 0))\n"
            "    (padstack Pad1 (shape (circle F.Cu 500)) (attach off))\n"
            "    (padstack \"Via[0-3]_500:250_um\" (shape (circle F.Cu 500)) (shape (circle In1.Cu 500)) "
            "(shape (circle In2.Cu 500)) (shape (circle B.Cu 500)) (attach off))\n"
            "    (padstack \"Via[0-1]_350:150_um\" (shape (circle F.Cu 350)) (shape (circle In1.Cu 350)) (attach off))\n";
        s.comps = {{"P", "U1", 4000, 6000}, {"P", "U2", 16000, 6000}};
        s.nets = {{"SIG", {"U1-1", "U2-1"}}, {"BLIND_KEEP", {}}};
        s.wiring = "    (via \"Via[0-1]_350:150_um\" 2000 2000 (net BLIND_KEEP))\n";
        const Board b = read_dsn(krtest::make_dsn(s));
        // Confirm DSN reader populated top=0, bot=1 with default kind==Through and layer_from==-1.
        const int bvi = b.fixed_vias.empty() ? -1 : b.fixed_vias[0].padstack;
        REQUIRE(bvi >= 0);
        REQUIRE(b.vias[static_cast<std::size_t>(bvi)].top == 0);
        REQUIRE(b.vias[static_cast<std::size_t>(bvi)].bot == 1);
        REQUIRE(b.vias[static_cast<std::size_t>(bvi)].kind == ViaKind::Through);
        REQUIRE(b.vias[static_cast<std::size_t>(bvi)].layer_from == -1);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.escape_lanes = false;
        const RouteResult r = route_board(b, opt);
        const SNode ses = parse_sexpr(render_ses(b, r));
        bool checked_blind = false;
        for (const SNode* ps : ses.find("routes")->find("library_out")->find_all("padstack")) {
            if (ps->atom_at(1) == "Via[0-1]_350:150_um") {
                const auto shapes = ps->find_all("shape");
                REQUIRE(shapes.size() == 2);
                CHECK(shapes[0]->find("circle")->atom_at(1) == "F.Cu");
                CHECK(shapes[1]->find("circle")->atom_at(1) == "In1.Cu");
                checked_blind = true;
            }
        }
        CHECK(checked_blind);
    }

    SECTION("r4 #4: backdrilled 0..3 via (effective 0..1) enforces annular diameter over raw span vs foreign B.Cu lane") {
        // Two closely spaced 2x6 connectors on a 4L board:
        // - J1 (SMD on F.Cu) uses a backdrilled 0..3 via (effective 0..1, diameter=600, drill=200).
        // - J2 (THT, 1800 um east of J1) escapes westbound on B.Cu right across J1's dogbone via zone.
        // With consistent raw_span annular clearance, no sibling B.Cu lane may violate verify_routes().
        krtest::BoardSpec s;
        s.w = 32000;
        s.h = 24000;
        s.layers = 4;
        s.width = 150;
        s.clearance = 150;
        s.with_via = false;
        s.extra_structure = "    (via \"Via[0-3]_600:200_um\")\n";
        std::ostringstream lib;
        lib << "    (image C_SMD";
        int p = 1;
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 2; ++c)
                lib << " (pin PS " << p++ << " " << ((c - 0.5) * 1600.0) << " " << ((r - 2.5) * 1600.0) << ")";
        lib << ")\n    (image C_THT";
        p = 1;
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 2; ++c)
                lib << " (pin PT " << p++ << " " << ((c - 0.5) * 1600.0) << " " << ((r - 2.5) * 1600.0) << ")";
        lib << ")\n    (image Tgt (pin PT 1 0 0))\n"
            << "    (padstack PS (shape (circle F.Cu 450)) (attach off))\n"
            << "    (padstack PT (shape (circle F.Cu 500)) (shape (circle In1.Cu 500)) "
            << "(shape (circle In2.Cu 500)) (shape (circle B.Cu 500)) (attach off))\n"
            << "    (padstack \"Via[0-3]_600:200_um\" (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) "
            << "(shape (circle In2.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"C_SMD", "J1", 11000, 12000}, {"C_THT", "J2", 15000, 12000}};
        for (int i = 0; i < 12; ++i) {
            const std::string t1 = "TA" + std::to_string(i);
            const std::string t2 = "TB" + std::to_string(i);
            s.comps.push_back({"Tgt", t1, 28000.0, 3000.0 + i * 1600.0});
            s.comps.push_back({"Tgt", t2, 4000.0, 3000.0 + i * 1600.0});
            s.nets.push_back({"NA" + std::to_string(i), {"J1-" + std::to_string(i + 1), t1 + "-1"}});
            s.nets.push_back({"NB" + std::to_string(i), {"J2-" + std::to_string(i + 1), t2 + "-1"}});
        }
        Board b = read_dsn(krtest::make_dsn(s));
        b.via_span_rules.backdrill_allowed = true;
        b.vias[0].kind = ViaKind::Through;
        b.vias[0].layer_from = 0;
        b.vias[0].layer_to = 3;
        b.vias[0].backdrill_from = 2;
        b.vias[0].backdrill_to = 3;
        b.vias[0].backdrill_diameter = b.vias[0].drill + 50;

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_connector == 2);
        CHECK(plan.report.escape_vias > 0);
        // Verify every committed escape lane pairwise satisfies verify_routes() directly.
        RouteResult raw_lanes_res;
        raw_lanes_res.nets.resize(b.nets.size());
        for (const auto& lane : plan.lanes) {
            auto& nr = raw_lanes_res.nets[static_cast<std::size_t>(lane.net)];
            nr.wires.push_back({lane.pad_layer, lane.width, lane.pad_stub});
            if (lane.has_via) {
                nr.vias.push_back({lane.via_padstack, lane.via_pos});
                if (!lane.lane_pts.empty()) nr.wires.push_back({lane.escape_layer, lane.width, lane.lane_pts});
            }
        }
        CHECK(verify_routes(b, raw_lanes_res, opt).empty());

        const RouteResult r = route_board(b, opt);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        check_all_routed_connected(b, r);
    }

    SECTION("r4 #5: span-aware build_static_items allows disjoint-span escapes over existing and newly frozen vias") {
        // 5a. Existing In2.Cu..B.Cu (2..3) blind FixedVia underneath an F.Cu..In1.Cu (0..1) blind BGA escape.
        BgaFixtureSpec spec;
        spec.n = 6;
        spec.layers = 4;
        spec.pitch_um = 1200.0;
        spec.pad_dia_um = 500.0;
        spec.width_um = 150.0;
        spec.clearance_um = 125.0;
        spec.via_dia_um = 400.0;
        spec.via_drill_um = 200.0;
        Board b = read_dsn(make_bga_dsn(spec));
        // Padstack 0: F.Cu..In1.Cu (0..1) blind via for BGA escapes.
        b.vias[0].kind = ViaKind::Blind;
        b.vias[0].layer_from = 0;
        b.vias[0].layer_to = 1;
        b.vias[0].top = 0;
        b.vias[0].bot = 1;
        // Padstack 1: In2.Cu..B.Cu (2..3) blind via for existing FixedVias directly under BGA dogbone sites.
        ViaPadstack vp_bot = b.vias[0];
        vp_bot.name = "Via[2-3]_400:200_um";
        vp_bot.layer_from = 2;
        vp_bot.layer_to = 3;
        vp_bot.top = 2;
        vp_bot.bot = 3;
        b.vias.push_back(vp_bot);
        Net bot_net;
        bot_net.name = "BOT_EXIST";
        bot_net.width = 150.0;
        bot_net.clearance = 125.0;
        bot_net.via = 1;
        const int bot_ni = static_cast<int>(b.nets.size());
        b.nets.push_back(bot_net);

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        // First plan without existing vias to obtain exact dogbone XY coordinates.
        const EscapeLanePlan base_plan = plan_directional_escape_lanes(b, opt);
        REQUIRE(base_plan.report.escape_vias > 0);
        // Place existing 2..3 blind FixedVias directly at EVERY planned 0..1 dogbone via position!
        for (const auto& lane : base_plan.lanes) {
            if (!lane.has_via) continue;
            FixedVia fv;
            fv.net = bot_ni;
            fv.padstack = 1;
            fv.pos = lane.via_pos;
            fv.kind = ViaKind::Blind;
            fv.layer_from = 2;
            fv.layer_to = 3;
            b.fixed_vias.push_back(fv);
        }
        // Disjoint 2..3 existing fixed vias must NOT block 0..1 blind escape vias!
        const EscapeLanePlan over_plan = plan_directional_escape_lanes(b, opt);
        CHECK(over_plan.report.escape_vias == base_plan.report.escape_vias);

        // 5b. Newly frozen 0..1 blind escape vias in work_.fixed_vias must NOT block a foreign
        // B.Cu-only net routing directly underneath them during route_board().
        Board b_under = read_dsn(make_bga_dsn(spec));
        b_under.vias[0].kind = ViaKind::Blind;
        b_under.vias[0].layer_from = 0;
        b_under.vias[0].layer_to = 1;
        b_under.vias[0].top = 0;
        b_under.vias[0].bot = 1;
        const PlannedEscapeLane* first_via = nullptr;
        for (const auto& lane : base_plan.lanes) {
            if (lane.has_via) {
                first_via = &lane;
                break;
            }
        }
        REQUIRE(first_via != nullptr);
        // Add a B.Cu-only net spanning straight through `first_via->via_pos` on layer 3.
        Pad bp1, bp2;
        bp1.ref = "UNDER1";
        bp1.pin = "1";
        bp1.pos = {first_via->via_pos.x - 4500.0, first_via->via_pos.y};
        bp1.copper = {{3, Shape::circle(bp1.pos, 250.0)}};
        bp2.ref = "UNDER2";
        bp2.pin = "1";
        bp2.pos = {first_via->via_pos.x + 4500.0, first_via->via_pos.y};
        bp2.copper = {{3, Shape::circle(bp2.pos, 250.0)}};
        const int under_ni = static_cast<int>(b_under.nets.size());
        bp1.net = under_ni;
        bp2.net = under_ni;
        const int pi1 = static_cast<int>(b_under.pads.size());
        b_under.pads.push_back(bp1);
        const int pi2 = static_cast<int>(b_under.pads.size());
        b_under.pads.push_back(bp2);
        Net under_net;
        under_net.name = "BCU_UNDER";
        under_net.pads = {pi1, pi2};
        under_net.width = 150.0;
        under_net.clearance = 125.0;
        under_net.via = 0;
        b_under.nets.push_back(under_net);
        // Restrict B.Cu_UNDER to a narrow horizontal corridor on B.Cu right through `first_via->via_pos`
        // (and block wires on layer 2 so outer routing stays on 0..1 for BGA and 3 for BCU_UNDER).
        const Box bb_u = b_under.outline_bbox();
        Keepout wk2;
        wk2.kind = Keepout::Kind::Wire;
        wk2.layer = 2;
        wk2.shape = Shape::rect(bb_u.x0, bb_u.y0, bb_u.x1, bb_u.y1);
        b_under.keepouts.push_back(wk2);
        Keepout wk3_hi, wk3_lo;
        wk3_hi.kind = wk3_lo.kind = Keepout::Kind::Wire;
        wk3_hi.layer = wk3_lo.layer = 3;
        wk3_hi.shape = Shape::rect(bb_u.x0, first_via->via_pos.y + 450.0, bb_u.x1, bb_u.y1);
        wk3_lo.shape = Shape::rect(bb_u.x0, bb_u.y0, bb_u.x1, first_via->via_pos.y - 450.0);
        b_under.keepouts.push_back(wk3_hi);
        b_under.keepouts.push_back(wk3_lo);

        const RouteResult r_u = route_board(b_under, opt);
        CHECK(r_u.escape_lanes.escape_vias > 0);
        CHECK(r_u.nets[static_cast<std::size_t>(under_ni)].complete());
        CHECK(verify_routes(b_under, r_u, opt).empty());
        CHECK(copper_connected(b_under, r_u, under_ni));
    }

    SECTION("r4 #7: backdrilled via checks copper on effective span and drill on raw span in agreement with verify.cpp") {
        BgaFixtureSpec spec;
        spec.n = 6;
        spec.layers = 4;
        spec.pitch_um = 1400.0;
        spec.pad_dia_um = 500.0;
        spec.width_um = 150.0;
        spec.clearance_um = 150.0;
        spec.via_dia_um = 700.0;    // r_annulus = 350 um -> annulus + clr = 500 um
        spec.via_drill_um = 200.0;  // r_drill = 100 um -> drill + hc(150) = 250 um
        Board b = read_dsn(make_bga_dsn(spec));
        b.via_span_rules.backdrill_allowed = true;
        b.vias[0].kind = ViaKind::Through;
        b.vias[0].layer_from = 0;
        b.vias[0].layer_to = 3;
        b.vias[0].backdrill_from = 2;
        b.vias[0].backdrill_to = 3;  // eff_span = 0..1, raw_span = 0..3
        b.vias[0].backdrill_diameter = 250;

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.hole_clearance_um = 150.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan base = plan_directional_escape_lanes(b, opt);
        const PlannedEscapeLane* probe_lane = nullptr;
        for (const auto& lane : base.lanes) {
            if (lane.has_via) {
                probe_lane = &lane;
                break;
            }
        }
        REQUIRE(probe_lane != nullptr);
        const Vec2 vpos = probe_lane->via_pos;

        // Add a foreign net owning a B.Cu-only fixed wire near `vpos`.
        Net fnet;
        fnet.name = "FOREIGN_BCU";
        fnet.width = 100.0;
        fnet.clearance = 150.0;
        fnet.via = 0;
        const int fni = static_cast<int>(b.nets.size());
        b.nets.push_back(fnet);

        // 7a. Legal B.Cu wire clear of drill (dist=310 um > 250 um) but inside removed annulus
        // (310 < 500 um): BOTH escape_lanes AND verify_routes must ACCEPT the via at `vpos`.
        Board b_legal = b;
        b_legal.fixed_wires.push_back({fni, 3, 100.0, {{vpos.x - 1000.0, vpos.y + 360.0}, {vpos.x + 1000.0, vpos.y + 360.0}}});
        const EscapeLanePlan plan_legal = plan_directional_escape_lanes(b_legal, opt);
        bool kept_vpos_legal = false;
        for (const auto& lane : plan_legal.lanes)
            if (lane.has_via && lane.pad_index == probe_lane->pad_index && norm(lane.via_pos - vpos) <= 1.0)
                kept_vpos_legal = true;
        CHECK(kept_vpos_legal);
        // Confirm verify_routes() agrees that the via at `vpos` is completely legal.
        RouteResult probe_res;
        probe_res.nets.resize(b_legal.nets.size());
        probe_res.nets[static_cast<std::size_t>(probe_lane->net)].wires.push_back(
            {probe_lane->pad_layer, probe_lane->width, probe_lane->pad_stub});
        probe_res.nets[static_cast<std::size_t>(probe_lane->net)].vias.push_back({probe_lane->via_padstack, vpos});
        probe_res.nets[static_cast<std::size_t>(probe_lane->net)].wires.push_back(
            {probe_lane->escape_layer, probe_lane->width, probe_lane->lane_pts});
        CHECK(verify_routes(b_legal, probe_res, opt).empty());

        // 7b. Illegal B.Cu wire inside drill clearance (dist=170 um < 250 um): BOTH escape_lanes
        // AND verify_routes must REJECT a via at `vpos`.
        Board b_illegal = b;
        b_illegal.fixed_wires.push_back(
            {fni, 3, 100.0, {{vpos.x - 1000.0, vpos.y + 220.0}, {vpos.x + 1000.0, vpos.y + 220.0}}});
        const EscapeLanePlan plan_illegal = plan_directional_escape_lanes(b_illegal, opt);
        bool kept_vpos_illegal = false;
        for (const auto& lane : plan_illegal.lanes)
            if (lane.has_via && lane.pad_index == probe_lane->pad_index && norm(lane.via_pos - vpos) <= 1.0)
                kept_vpos_illegal = true;
        CHECK_FALSE(kept_vpos_illegal);
        CHECK_FALSE(verify_routes(b_illegal, probe_res, opt).empty());
    }

    SECTION("r4 #9: single-layer no-via widely spaced 4x4 BGA gets interior zero-via same-layer escape lanes") {
        krtest::BoardSpec s;
        s.w = 34000;
        s.h = 34000;
        s.layers = 1;  // single-layer board -> no vias available
        s.width = 150;
        s.clearance = 125;
        s.with_via = false;
        std::ostringstream lib;
        lib << "    (image BGA1L";
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                lib << " (pin BP R" << r << "C" << c << " " << ((c - 1.5) * 2000.0) << " " << ((r - 1.5) * 2000.0)
                    << ")";
        lib << ")\n    (image Tgt (pin TP 1 0 0))\n"
            << "    (padstack BP (shape (circle F.Cu 400)) (attach off))\n"
            << "    (padstack TP (shape (circle F.Cu 500)) (attach off))\n";
        s.extra_library = lib.str();
        s.comps = {{"BGA1L", "U_1L", 17000, 17000}};
        int idx = 0;
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                const double ang = (2.0 * 3.14159265358979323846 * idx) / 16.0;
                const double tx = 17000.0 + 13500.0 * std::cos(ang);
                const double ty = 17000.0 + 13500.0 * std::sin(ang);
                const std::string tref = "S" + std::to_string(idx);
                s.comps.push_back({"Tgt", tref, tx, ty});
                s.nets.push_back(
                    {"L1_" + std::to_string(idx), {"U_1L-R" + std::to_string(r) + "C" + std::to_string(c), tref + "-1"}});
                ++idx;
            }
        }
        const Board b = read_dsn(krtest::make_dsn(s));
        REQUIRE(b.layers.size() == 1);
        REQUIRE(b.vias.empty());

        RouterOptions opt;
        opt.edge_clearance_um = 300.0;
        opt.grid_um = 100.0;
        opt.escape_lanes = true;

        const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
        CHECK(plan.report.regions_bga == 1);
        CHECK(plan.report.escape_vias == 0);
        int interior_zero_via = 0;
        for (const auto& lane : plan.lanes) {
            CHECK_FALSE(lane.has_via);
            CHECK(lane.escape_layer == 0);
            if (lane.ring >= 1) ++interior_zero_via;
        }
        CHECK(interior_zero_via == 4);  // all 4 interior balls escaped with zero-via same-layer corridors!
        CHECK(plan.report.pads_escaped == 16);

        const RouteResult r = route_board(b, opt);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
    }
}

TEST_CASE("escape lanes: outer-ring BGA pads use their own layer or a preferred layer without a via",
          "[escape_lanes][item220]") {
    BgaFixtureSpec spec;
    spec.n = 4;
    spec.layers = 4;
    spec.board_w = 24000.0;
    spec.board_h = 24000.0;
    std::string dsn = make_bga_dsn(spec);
    // One perimeter ball is a through-hole pad. The other balls are F.Cu pads.
    const std::string needle = "(pin BGAPad R0C0 ";
    const std::size_t pos = dsn.find(needle);
    REQUIRE(pos != std::string::npos);
    dsn.replace(pos, needle.size(), "(pin TPPad R0C0 ");
    const Board b = read_dsn(dsn);

    RouterOptions opt;
    opt.edge_clearance_um = 300.0;
    opt.grid_um = 100.0;
    opt.escape_lanes = true;
    const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);

    int smd = 0;
    int tht = 0;
    for (const auto& lane : plan.lanes) {
        if (lane.ring != 0 || lane.has_via) continue;
        CHECK(lane.escape_layer == lane.pad_layer);
        std::set<int> copper;
        for (const auto& cs : b.pads[static_cast<std::size_t>(lane.pad_index)].copper) copper.insert(cs.layer);
        if (copper == std::set<int>{0}) {
            ++smd;
            CHECK(lane.pad_layer == 0);
        } else {
            ++tht;
            const int dx = lane.side == 0 ? 1 : lane.side == 1 ? -1 : 0;
            const int dy = lane.side == 2 ? 1 : lane.side == 3 ? -1 : 0;
            const std::vector<int> preferred = preferred_signal_layers(b, dx, dy);
            REQUIRE_FALSE(preferred.empty());
            CHECK(lane.pad_layer == preferred.front());
        }
    }
    CHECK(smd > 0);
    CHECK(tht == 1);
}

namespace {

// Net names with a dangling track end (KiCad's rule), each named once per end.
std::vector<std::string> nets_with_dangling_ends(const Board& b, const RouteResult& r) {
    std::vector<std::string> out;
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
        for (const Vec2& p : krtest::dangling_track_ends(b, r, static_cast<int>(ni)))
            out.push_back(b.nets[ni].name + " at " + std::to_string(p.x) + "," + std::to_string(p.y));
    return out;
}

// Lanes, with or without a via, whose routed copper stops before the planned exit.
int shortened_lanes(const RouteResult& r, const EscapeLanePlan& plan, bool with_via) {
    int n = 0;
    for (const auto& lane : plan.lanes) {
        const auto& pts = lane.has_via ? lane.lane_pts : lane.pad_stub;
        if (lane.has_via != with_via || pts.size() < 2) continue;
        for (const auto& w : r.nets[static_cast<std::size_t>(lane.net)].wires)
            if (w.layer == lane.escape_layer && w.pts.size() >= 2 && norm(w.pts.front() - pts.front()) < 1e-6 &&
                norm(w.pts.back() - pts.back()) > w.width)
                ++n;
    }
    return n;
}

// A part with 1-pin taps near its lanes, so that the routes join the lanes in their middle.
std::string make_tap_dsn(const std::string& part_pins, double pad_um, const std::vector<std::pair<int, Vec2>>& taps,
                         int tap_layer) {
    krtest::BoardSpec s;
    s.w = s.h = 34000;
    s.layers = 4;
    s.width = 150;
    s.clearance = 125;
    s.with_via = false;
    s.extra_structure = "    (via \"Via[0-3]_450:200_um\")\n";
    auto stack = [](double dia, int only) {
        std::ostringstream o;
        for (int l = 0; l < 4; ++l)
            if (only < 0 || l == only) o << " (shape (circle " << krtest::layer_name(l, 4) << " " << dia << "))";
        return o.str() + " (attach off))\n";
    };
    s.extra_library = "    (image PART" + part_pins + ")\n    (image TAP (pin PadT 1 0 0))\n" +
                      "    (padstack PadS" + stack(pad_um, 0) + "    (padstack PadT" + stack(500, tap_layer) +
                      "    (padstack \"Via[0-3]_450:200_um\"" + stack(450, -1);
    s.comps = {{"PART", "U1", 17000, 17000}};
    for (std::size_t i = 0; i < taps.size(); ++i) {
        const std::string id = std::to_string(i);
        s.comps.push_back({"TAP", "T" + id, 17000 + taps[i].second.x, 17000 + taps[i].second.y});
        s.nets.push_back({"N" + id, {"U1-" + std::to_string(taps[i].first), "T" + id + "-1"}});
    }
    return krtest::make_dsn(s);
}

// A 2 x 6 connector with a tap beside the end of each lane.
std::string connector_with_taps() {
    std::ostringstream pins;
    std::vector<std::pair<int, Vec2>> taps;
    for (int i = 0; i < 12; ++i) {
        const int row = i / 2, col = i % 2;
        pins << " (pin PadS " << i + 1 << " " << (col - 0.5) * 1270.0 << " " << (row - 2.5) * 1270.0 << ")";
        taps.push_back({i + 1, {(col ? 1 : -1) * (2200.0 + (row % 2) * 900.0), (row - 2.5) * 2200.0 + 450.0}});
    }
    return make_tap_dsn(pins.str(), 500, taps, -1);
}

// An n x n BGA with a square of taps round it. The balls in order of angle go to the taps, `turn` places on.
std::string bga_with_taps(int n, int turn, int tap_layer) {
    const double d = 3600.0;
    std::ostringstream pins;
    std::vector<std::pair<double, int>> balls;
    for (int i = 0; i < n * n; ++i) {
        const double x = (i % n - (n - 1) / 2.0) * 1000.0, y = (i / n - (n - 1) / 2.0) * 1000.0;
        pins << " (pin PadS " << i + 1 << " " << x << " " << y << ")";
        balls.push_back({std::atan2(y, x + 1e-3 * (i / n)), i + 1});
    }
    std::sort(balls.begin(), balls.end());
    const int m = n * n;
    std::vector<std::pair<int, Vec2>> taps;
    for (int i = 0; i < m; ++i) {
        const double t = 8.0 * i / m;
        const int side = static_cast<int>(t / 2);
        const double u = std::round((t - 2 * side - 1) * d / 50.0) * 50.0;
        const Vec2 at[4] = {{-d, -u}, {u, -d}, {d, u}, {-u, d}};
        taps.push_back({balls[static_cast<std::size_t>((i + turn) % m)].second, at[side]});
    }
    return make_tap_dsn(pins.str(), 400, taps, tap_layer);
}

RouterOptions lane_options() {
    RouterOptions opt;
    opt.edge_clearance_um = 300.0;
    opt.grid_um = 100.0;
    opt.escape_lanes = true;
    return opt;
}

}  // namespace

TEST_CASE("escape lanes: a lane that the route joins in its middle ends at the join", "[escape_lanes][item361]") {
    auto check = [&](const std::string& dsn, bool with_via) {
        const Board b = read_dsn(dsn);
        RouterOptions opt = lane_options();
        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == r.connections);
        CHECK(verify_routes(b, r, opt).empty());
        check_all_routed_connected(b, r);
        CHECK(shortened_lanes(r, plan_directional_escape_lanes(b, opt), with_via) > 0);
        CHECK(nets_with_dangling_ends(b, r) == std::vector<std::string>{});
        opt.threads = 4;
        CHECK(render_ses(b, route_board(b, opt)) == render_ses(b, r));
        opt.cleanup = false;  // the copper before pull-tight
        const RouteResult raw = route_board(b, opt);
        CHECK(raw.connections_routed == raw.connections);
        check_all_routed_connected(b, raw);
        CHECK(nets_with_dangling_ends(b, raw) == std::vector<std::string>{});
    };
    SECTION("connector lanes without a via") { check(connector_with_taps(), false); }
    SECTION("5 x 5 BGA, plated taps") { check(bga_with_taps(5, 0, -1), true); }
    SECTION("5 x 5 BGA, other order") { check(bga_with_taps(5, 3, -1), true); }
    SECTION("6 x 6 BGA, taps on B.Cu") { check(bga_with_taps(6, 3, 3), true); }
}

TEST_CASE("escape lanes: a lane whose net did not route leaves no copper", "[escape_lanes][item361]") {
    // A keepout on each layer closes the area round pad 1 of J2, so BUS_x of that pad cannot route.
    BusHeaderSpec s;
    s.scramble_pairs = false;
    const double cy = std::max(18000.0, (s.rows - 1) * s.pitch_y_um + 10000.0) / 2;
    const double px = s.span_x_um + 9000.0 - s.pitch_x_um / 2, py = cy - (s.rows - 1) * s.pitch_y_um / 2;
    std::ostringstream wall;
    for (int l = 0; l < s.layers; ++l) {
        const std::string name = krtest::layer_name(l, s.layers);
        auto rect = [&](double x0, double y0, double x1, double y1) {
            wall << "    (keepout \"\" (rect " << name << " " << px + x0 << " " << py + y0 << " " << px + x1 << " "
                 << py + y1 << "))\n";
        };
        rect(-560, -560, 560, -460);
        rect(-560, 460, 560, 560);
        rect(-560, -560, -460, 560);
        rect(460, -560, 560, 560);
    }
    s.extra_structure = wall.str();
    const Board b = read_dsn(make_bus_header_dsn(s));
    const RouterOptions opt = lane_options();
    const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
    const RouteResult r = route_board(b, opt);

    int open_with_lane = 0;
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (r.nets[ni].complete()) continue;
        const bool lane = std::any_of(plan.lanes.begin(), plan.lanes.end(),
                                      [&](const auto& l) { return l.net == static_cast<int>(ni); });
        if (!lane) continue;
        ++open_with_lane;
        INFO("net " << b.nets[ni].name);
        CHECK(r.nets[ni].wires.empty());
        CHECK(r.nets[ni].vias.empty());
    }
    CHECK(open_with_lane == 1);
    CHECK(r.connections_routed == r.connections - 1);
    CHECK(verify_routes(b, r, opt).empty());
    check_all_routed_connected(b, r);
    CHECK(nets_with_dangling_ends(b, r) == std::vector<std::string>{});
}

TEST_CASE("escape lanes: a lane of kept copper is not changed", "[escape_lanes][item361]") {
    Board b = read_dsn(make_bus_header_dsn({}));
    const RouterOptions opt = lane_options();
    const EscapeLanePlan plan = plan_directional_escape_lanes(b, opt);
    // The whole lane of one net, with its unused end, is copper of the board before the route.
    const auto lane = std::find_if(plan.lanes.begin(), plan.lanes.end(),
                                   [](const auto& l) { return l.has_via && l.lane_pts.size() >= 2; });
    REQUIRE(lane != plan.lanes.end());
    const std::size_t ni = static_cast<std::size_t>(lane->net);
    b.fixed_wires.push_back({lane->net, lane->pad_layer, lane->width, lane->pad_stub});
    b.fixed_wires.push_back({lane->net, lane->escape_layer, lane->width, lane->lane_pts});
    b.fixed_vias.push_back({lane->net, b.nets[ni].via, lane->via_pos});
    const Board before = b;

    const RouteResult r = route_board(b, opt);
    CHECK(r.escape_lanes.pads_used > 0);
    CHECK(std::count(r.fixed_wire_removed.begin(), r.fixed_wire_removed.end(), 1) == 0);
    CHECK(std::count(r.fixed_via_removed.begin(), r.fixed_via_removed.end(), 1) == 0);
    CHECK(r.fixed_wire_kept_parts.empty());
    REQUIRE(b.fixed_wires.size() == before.fixed_wires.size());
    for (std::size_t i = 0; i < before.fixed_wires.size(); ++i) {
        REQUIRE(b.fixed_wires[i].pts.size() == before.fixed_wires[i].pts.size());
        for (std::size_t k = 0; k < before.fixed_wires[i].pts.size(); ++k)
            CHECK(norm(b.fixed_wires[i].pts[k] - before.fixed_wires[i].pts[k]) == 0.0);
    }
    CHECK(r.connections_routed == r.connections);
    CHECK(verify_routes(b, r, opt).empty());
    check_all_routed_connected(b, r, true);
    CHECK(nets_with_dangling_ends(b, r) == std::vector<std::string>{});
}

TEST_CASE("escape lanes: a lane that joins only copper that was there before stays joined", "[escape_lanes][item361]") {
    // For each lane with a via in turn, other copper of its net meets the lane and goes to the
    // tap. The net then needs no new track but the lane.
    const Board base = read_dsn(bga_with_taps(5, 3, -1));
    const RouterOptions opt = lane_options();
    const EscapeLanePlan plan = plan_directional_escape_lanes(base, opt);
    enum class Kind { Track, Via, Pad, Pour };
    const Kind kind = GENERATE(Kind::Track, Kind::Via, Kind::Pad, Kind::Pour);
    int joined = 0;
    for (const auto& lane : plan.lanes) {
        if (!lane.has_via || lane.lane_pts.size() < 2) continue;
        Board b = base;
        Net& net = b.nets[static_cast<std::size_t>(lane.net)];
        const int tap = net.pads[lane.net_pad_k == 0 ? 1 : 0];
        Pad& pad = b.pads[static_cast<std::size_t>(tap)];
        // The planner makes no lane with a via or a pad of the net in its middle: put these at its end.
        const Vec2 mid = kind == Kind::Via || kind == Kind::Pad ? lane.lane_pts.back()
                                                                : (lane.lane_pts[0] + lane.lane_pts[1]) * 0.5;
        const int other = lane.escape_layer == 2 ? 1 : 2;
        if (kind == Kind::Track) b.fixed_wires.push_back({lane.net, lane.escape_layer, 150, {pad.pos, mid}});
        if (kind == Kind::Via) {
            b.fixed_wires.push_back({lane.net, other, 150, {pad.pos, mid}});
            b.fixed_vias.push_back({lane.net, net.via, mid});
        }
        if (kind == Kind::Pad) {
            pad.pos = mid;
            for (auto& cs : pad.copper) cs.shape = Shape::circle(mid, 250);
        }
        if (kind == Kind::Pour) {
            const Vec2 along = pad.pos - mid, side = Vec2{-along.y, along.x} * (300.0 / norm(along));
            b.planes.push_back({lane.net, lane.escape_layer, {mid - side, pad.pos - side, pad.pos + side, mid + side}, {}});
        }
        const RouteResult r = route_board(b, opt);
        const auto& nr = r.nets[static_cast<std::size_t>(lane.net)];
        const bool kept_lane = std::any_of(nr.wires.begin(), nr.wires.end(), [&](const auto& w) {
            return w.layer == lane.escape_layer && norm(w.pts.front() - lane.via_pos) < 1e-6;
        });
        if (!nr.complete() || !kept_lane) continue;
        ++joined;
        INFO("net " << net.name);
        if (kind != Kind::Pour) {
            CHECK(copper_connected(b, r, lane.net, true));
            CHECK(krtest::dangling_track_ends(b, r, lane.net).empty());
        }
        // The lane reaches the other copper and does not pass it.
        for (const auto& w : nr.wires)
            if (w.layer == lane.escape_layer && norm(w.pts.front() - lane.via_pos) < 1e-6)
                CHECK(norm(w.pts.back() - lane.via_pos) >= norm(mid - lane.via_pos) - 350);
    }
    CHECK(joined > 0);
}

TEST_CASE("escape lanes: the cut of a lane at the last copper that it joins", "[escape_lanes][item361]") {
    // A lane 200 um wide: 10 mm to the right, then 10 mm up.
    const std::vector<Vec2> lane = {{0, 0}, {10000, 0}, {10000, 10000}};
    using Contact = detail::LaneContact;
    auto track = [](std::vector<Vec2> pts) { return Contact{std::move(pts), 100, {}}; };
    auto shape = [](Shape s) { return Contact{{}, 0, std::move(s)}; };
    auto cut = [&](const std::vector<Contact>& contacts) { return detail::trim_lane_tail(lane, 200.0, contacts); };
    auto ends_at = [&](const std::vector<Vec2>& got, std::size_t points, Vec2 end) {
        REQUIRE(got.size() == points);
        CHECK(norm(got.back() - end) < 1e-3);
    };
    // A track that ends on the lane, one that crosses it, and one that ends beside its centre line.
    ends_at(cut({track({{4000, 0}, {4000, 5000}})}), 2, {4000, 0});
    ends_at(cut({track({{4000, -3000}, {5000, 1000}})}), 2, {4750, 0});
    ends_at(cut({track({{4000, 150}, {4000, 5000}})}), 2, {4000, 0});
    // The last contact decides, also past the bend. A contact away from the lane does not count.
    ends_at(cut({track({{10000, 6000}, {15000, 6000}}), shape(Shape::circle({3000, 0}, 300)),
                 track({{0, 9000}, {5000, 9000}})}), 3, {10000, 6000});
    ends_at(cut({track({{10000, 10000}, {12000, 12000}})}), 3, {10000, 10000});
    // Exactly at the bend: no segment of no length.
    ends_at(cut({track({{10000, 0}, {15000, 0}})}), 2, {10000, 0});
    // A track along the lane keeps it to the far end of the track, with a corner at the near end.
    ends_at(cut({track({{4000, 0}, {6000, 0}})}), 3, {6000, 0});
    // A via, and a pad: its far side, or the nearest point of a pad beside the lane.
    ends_at(cut({shape(Shape::circle({7000, 50}, 300))}), 2, {7000, 0});
    ends_at(cut({shape(Shape::rect(5000, -500, 6000, 500))}), 2, {6000, 0});
    ends_at(cut({shape(Shape::polygon({{5000, 50}, {4000, 900}, {6000, 900}}))}), 2, {5000, 0});
    // A pour with a window over the lane: the lane ends at the last edge of the copper.
    ends_at(cut({shape(Shape::polygon({{-500, -500}, {8000, -500}, {8000, 500}, {-500, 500}},
                                {{{6000, -400}, {9000, -400}, {9000, 400}, {6000, 400}}}))}), 2, {6000, 0});
    // The next segment of a joined track runs beside the lane's end. It is no reason for a longer lane.
    ends_at(cut({track({{4000, 0}, {4100, 100}, {4100, 5000}})}), 2, {4000, 0});
    // A track with both its ends on the lane keeps both, also if one is not exactly on the centre line.
    ends_at(cut({track({{2000, 0}, {2000, 3000}, {7000, 3000}, {7000, 5}})}), 2, {7000, 0});
    // A short end segment in the middle of the lane gets a corner there. A long one does not.
    const auto corner = cut({track({{4000, 0}, {4080, 80}, {4080, 5000}}), track({{8000, 0}, {8000, 5000}})});
    ends_at(corner, 3, {8000, 0});
    CHECK(norm(corner[1] - Vec2{4000, 0}) < 1e-3);
    ends_at(cut({track({{4000, 0}, {4000, 5000}}), track({{8000, 0}, {8000, 5000}})}), 2, {8000, 0});
    // No corner if other copper is at that end. Here the short track lies on the lane.
    ends_at(cut({track({{4070, 0}, {4000, 0}}), track({{4000, 0}, {4000, 5000}})}), 2, {4070, 0});
    // Past the bend, in the order of the lane.
    const auto corners = cut({track({{10000, 7000}, {10080, 7080}, {15000, 7080}}), track({{10000, 5000}, {10080, 5080}, {15000, 5080}})});
    ends_at(corners, 4, {10000, 7000});
    CHECK(norm(corners[2] - Vec2{10000, 5000}) < 1e-3);
    // No contact, or none past the start.
    CHECK(cut({}).empty());
    CHECK(cut({track({{0, 0}, {-5000, 0}})}).empty());
    CHECK(detail::trim_lane_tail({{0, 0}}, 200.0, {shape(Shape::circle({0, 0}, 300))}).empty());
}

TEST_CASE("escape lanes: the pieces of a lane that nothing joins are removed", "[escape_lanes][item361]") {
    // One lane by hand: a pad on F.Cu at (0, 0), a stub to a via at (1000, 0), and a lane on In2.Cu to (9000, 0).
    Board b;
    b.layers.resize(4);
    b.vias.push_back({"V", 450, 200, 0, 3});
    b.nets.resize(1);
    b.nets[0].via = 0;
    b.nets[0].pads = {0};
    b.pads.resize(1);
    b.pads[0].net = 0;
    b.pads[0].copper = {{0, Shape::circle({0, 0}, 250)}};
    // A planned lane of the net that is not used. It is no copper of the board.
    b.fixed_wires.push_back({0, 2, 150, {{5000, 0}, {5000, 5000}}});
    b.fixed_vias.push_back({0, 0, {7000, 0}});

    RouteResult r;
    r.nets.resize(1);
    detail::LaneCopper lc;
    auto cut = [&](std::vector<RoutedWire> route, std::size_t own_vias = 0) {
        r.nets[0].wires = std::move(route);
        const int n = static_cast<int>(r.nets[0].wires.size());
        r.nets[0].wires.push_back({0, 150, {{0, 0}, {1000, 0}}});
        r.nets[0].wires.push_back({2, 150, {{1000, 0}, {9000, 0}}});
        r.nets[0].vias = {{0, {1000, 0}}};
        lc = {};
        lc.net = lc.pad = lc.layer = lc.via = 0;
        lc.stub = n;
        lc.lane = n + 1;
        std::vector<detail::LaneCopper> lanes = {lc};
        detail::trim_lane_copper(b, 0, own_vias, r, lanes);
        lc = lanes[0];
        return r.nets[0].wires.size() - static_cast<std::size_t>(n);
    };
    SECTION("nothing joins it") {
        CHECK(cut({}) == 0);
        CHECK(r.nets[0].vias.empty());
        CHECK_FALSE(lc.used);
        CHECK_FALSE(lc.via_used);
        // Copper on the pad alone needs no lane.
        CHECK(cut({{0, 150, {{0, 0}, {-3000, 0}}}}) == 0);
        CHECK_FALSE(lc.used);
    }
    SECTION("the lane is joined") {
        CHECK(cut({{2, 150, {{4000, 0}, {4000, 3000}}}}) == 2);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{4000, 0}) < 1e-6);
        CHECK(r.nets[0].vias.size() == 1);
        CHECK(lc.via_used);
        // A pour also counts.
        b.planes.push_back({0, 2, {{2000, -500}, {3000, -500}, {3000, 500}, {2000, 500}}, {}});
        CHECK(cut({}) == 2);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{3000, 0}) < 1e-6);
        b.planes.clear();
        // A via of the board on the lane counts, and a planned one does not.
        CHECK(cut({}, 1) == 2);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{7000, 0}) < 1e-6);
    }
    SECTION("a via at the edge of the lane") {
        // The edges of the via and the lane meet at (8000, 75) without an overlap.
        b.fixed_vias[0].pos = {8000, 300};
        // It has no other way to the lane: it keeps the lane.
        CHECK(cut({{2, 150, {{4000, 0}, {4000, 3000}}}}, 1) == 2);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{8000, 0}) < 1e-6);
        // A track joins it to the lane in another place: the lane ends there.
        CHECK(cut({{2, 150, {{4000, 0}, {4000, 3000}, {8000, 3000}, {8000, 300}}}}, 1) == 2);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{4000, 0}) < 1e-6);
        // The same through a track on another layer to the lane's own via.
        CHECK(cut({{2, 150, {{4000, 0}, {4000, 3000}}}, {3, 150, {{1000, 0}, {8000, 300}}}}, 1) == 2);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{4000, 0}) < 1e-6);
        // The other end of that track is not at the lane.
        CHECK(cut({{2, 150, {{4000, 0}, {4000, 3000}}}, {3, 150, {{1000, 2000}, {8000, 300}}}}, 1) == 2);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{8000, 0}) < 1e-6);
    }
    SECTION("an alternate path needs more than an edge touch") {
        // One track grazes the stub at x = 600. The other grazes the pad at y = 325.
        CHECK(cut({{0, 150, {{600, 150}, {600, 325}}}, {0, 150, {{600, 325}, {0, 325}}}}) == 1);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{600, 0}) < 1e-6);
        // Two parallel tracks meet edge to edge. Only the first overlaps the stub.
        CHECK(cut({{0, 150, {{450, 0}, {450, 1000}}}, {0, 150, {{600, 150}, {600, 1000}}}}) == 1);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{600, 0}) < 1e-6);
        // A via on the other track is tangent to the first track, not a bridge.
        b.fixed_vias[0].pos = {600, 450};
        CHECK(cut({{0, 150, {{500, 150}, {600, 150}}}, {0, 150, {{0, 0}, {0, 450}, {600, 450}}}}, 1) == 1);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{600, 0}) < 1e-6);
        // Move the track 1 um into the rectangular pad. Now it has another way.
        b.pads[0].copper[0].shape = Shape::rect(-250, -250, 250, 250);
        CHECK(cut({{0, 150, {{600, 150}, {600, 324}}}, {0, 150, {{600, 324}, {0, 324}}}}) == 0);
        // A board via at the start of the stub also overlaps the rectangular pad.
        b.fixed_vias[0].pos = {-290, 0};
        CHECK(cut({}, 1) == 0);
        // A pad that meets only the edge of the pad at the start cannot replace the stub.
        b.pads[0].copper[0].shape = Shape::rect(-50, -50, 50, 50);
        b.nets[0].pads.push_back(1);
        b.pads.resize(2);
        b.pads[1].net = 0;
        b.pads[1].copper = {{0, Shape::rect(-150, -50, -50, 50)}};
        CHECK(cut({}) == 1);
    }
    SECTION("only the via is joined, on another layer") {
        CHECK(cut({{3, 150, {{1000, 0}, {1000, 3000}}}}) == 1);
        CHECK(r.nets[0].vias.size() == 1);
        CHECK(lc.used);
        CHECK(lc.via_used);
        // If the rules permit no stub, the lane stays: the via then ends nearer to its last layer.
        b.via_span_rules.max_stub_layers = 0;
        CHECK(cut({{1, 150, {{1000, 0}, {1000, 3000}}}}) == 2);
    }
    SECTION("only the stub is joined") {
        CHECK(cut({{0, 150, {{600, 0}, {600, 3000}}}}) == 1);
        CHECK(norm(r.nets[0].wires.back().pts.back() - Vec2{600, 0}) < 1e-6);
        CHECK(r.nets[0].vias.empty());
        CHECK(lc.used);
        CHECK_FALSE(lc.via_used);
        // A track that meets the start of the stub, but not the small pad there, keeps the stub.
        b.pads[0].copper[0].shape = Shape::circle({0, 0}, 50);
        CHECK(cut({{0, 150, {{0, 140}, {0, 3000}}}}) == 1);
        CHECK(lc.used);
        // Copper on the rim of the via, beside the stub, needs the via.
        CHECK(cut({{0, 150, {{1000, 260}, {1000, 3000}}}}) == 1);
        CHECK(r.nets[0].vias.size() == 1);
    }
}

TEST_CASE("escape lanes: edge contact cannot replace overlapping copper", "[escape_lanes][item361][lane_overlap]") {
    Board b;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.vias.push_back({"Via[0-1]_450:200_um", 450, 200, 0, 1});
    b.nets.resize(1);
    b.nets[0].name = "N";
    b.nets[0].pads = {0, 1};
    b.pads.resize(2);
    for (auto& pad : b.pads) pad.net = 0;
    RouteResult r;
    r.nets.resize(1);
    NetRoute& net = r.nets[0];
    detail::LaneCopper lane;
    lane.net = lane.pad = lane.stub = 0;

    const bool via = GENERATE(true, false);
    CAPTURE(via);
    if (via) {
        // The second pad is 75 um from the end of the stub. Only the via overlaps it.
        b.pads[0].copper = {{0, Shape::rect(3700, -2275, 4100, -2025)}};
        b.pads[1].copper = {{0, Shape::rect(3175, -2575, 3575, -2325)}};
        net.wires = {{0, 150, {{3900, -2150}, {3650, -2400}}}};
        net.vias = {{0, {3650, -2400}}};
        lane.via = 0;
    } else {
        // The track touches the small pad but overlaps the round start of the wider stub.
        b.pads[0].copper = {{0, Shape::circle({2000, -2000}, 50)}};
        b.pads[1].copper = {{0, Shape::circle({2000, -4000}, 200)}};
        net.wires = {{0, 150, {{2000, -2000}, {3000, -2000}}},
                     {0, 150, {{2000, -2125}, {2000, -4000}}}};
    }
    std::vector<detail::LaneCopper> lanes = {lane};
    detail::trim_lane_copper(b, 0, 0, r, lanes);
    CHECK(copper_connected(b, r, 0));
    CHECK(lanes[0].used);
    CHECK(lanes[0].via_used == via);
    CHECK(net.vias.size() == (via ? 1 : 0));
    CHECK(net.wires.size() == (via ? 1 : 2));

    // Give the live KiCad test the actual trimmed session.
    std::string dir;
#ifdef _MSC_VER
    char* buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, "KR_LANE_SESSIONS") == 0 && buf) {
        dir = buf;
        std::free(buf);
    }
#else
    if (const char* path = std::getenv("KR_LANE_SESSIONS")) dir = path;
#endif
    if (!dir.empty()) {
        std::ofstream out(std::filesystem::path(dir) / (via ? "via.ses" : "stub.ses"));
        out << render_ses(b, r);
        REQUIRE(out.good());
    }
}

TEST_CASE("escape lanes: removing two lane vias preserves the route via", "[escape_lanes][item361][lane_erase]") {
    Board b;
    b.layers.resize(2);
    b.vias.push_back({"V", 450, 200, 0, 1});
    b.nets.resize(1);
    b.nets[0].pads = {0, 1};
    b.pads.resize(2);
    b.pads[0].net = b.pads[1].net = 0;
    b.pads[0].copper = {{0, Shape::circle({0, 0}, 250)}};
    b.pads[1].copper = {{1, Shape::circle({0, 4000}, 250)}};
    RouteResult r;
    r.nets.resize(1);
    NetRoute& net = r.nets[0];
    net.wires = {{0, 150, {{0, 0}, {1000, 0}}}, {1, 150, {{0, 4000}, {1000, 4000}}},
                 {0, 150, {{0, 0}, {0, 2000}}}, {1, 150, {{0, 2000}, {0, 4000}}}};
    net.vias = {{0, {1000, 0}}, {0, {1000, 4000}}, {0, {0, 2000}}};
    std::vector<detail::LaneCopper> lanes(2);
    for (int i : {0, 1}) {
        auto& lane = lanes[static_cast<std::size_t>(i)];
        lane.net = 0;
        lane.pad = lane.layer = lane.stub = lane.via = i;
    }
    detail::trim_lane_copper(b, 0, 0, r, lanes);
    CHECK_FALSE(lanes[0].via_used);
    CHECK_FALSE(lanes[1].via_used);
    REQUIRE(net.vias.size() == 1);
    CHECK(norm(net.vias[0].pos - Vec2{0, 2000}) < 1e-6);
    CHECK(copper_connected(b, r, 0));
}

TEST_CASE("Item 94: post-smoothing clear-path recovery closes direct, slot, and via-bridge opens",
          "[escape_lanes][clear_path][clear_path_recovery]") {
    auto make_two_layer_board = []() {
        krtest::BoardSpec s;
        s.w = 20000;
        s.h = 16000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.with_via = true;
        s.extra_library =
            "    (image SmdF (pin PF 1 0 0))\n"
            "    (image SmdB (pin PB 1 0 0))\n"
            "    (padstack PF (shape (circle F.Cu 500)) (attach off))\n"
            "    (padstack PB (shape (circle B.Cu 500)) (attach off))\n";
        s.comps = {
            {"SmdF", "U1", 4000, 8000},
            {"SmdF", "U2", 12000, 8000},
            {"SmdF", "U3", 4000, 4000},
            {"SmdB", "U4", 12000, 4000},
        };
        s.nets = {
            {"SIG_DIRECT", {"U1-1", "U2-1"}},
            {"SIG_VIA", {"U3-1", "U4-1"}},
        };
        return read_dsn(krtest::make_dsn(s));
    };

    SECTION("Recovery respects net protection and the stop request") {
        Board b = make_two_layer_board();
        RouteResult res;
        res.nets.resize(b.nets.size());
        for (auto& net : res.nets) net.connections = 1;
        RouterOptions opt;
        opt.protected_nets = {"SIG_DIRECT"};
        opt.skip_nets = {"SIG_VIA"};
        CHECK(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(opt)) == 0);
        CHECK(res.clear_path_recovery.nets_checked == 0);
        opt.protected_nets.clear();
        CHECK(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(opt),
                                                       detail::RecoveryCopper::Original, [] { return true; }) == 0);
        CHECK(res.clear_path_recovery.nets_checked == 0);
        CHECK(res.nets[0].wires.empty());
    }

    SECTION("Recovery cannot substitute a via from another net class") {
        Board b = make_two_layer_board();
        b.nets[1].via = -1;
        RouteResult res;
        res.nets.resize(b.nets.size());
        res.nets[1].connections = 1;
        CHECK(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(RouterOptions{})) == 0);
        CHECK(res.nets[1].vias.empty());
        CHECK_FALSE(copper_connected(b, res, 1));
    }

    SECTION("Recovery joins two tracks that touch only at their edges") {
        const Board b = make_two_layer_board();
        RouteResult res;
        res.nets.resize(b.nets.size());
        res.nets[0].connections = 1;
        res.nets[0].wires = {{0, 200, {{4000, 8000}, {7900, 8000}}},
                             {0, 200, {{8100, 8000}, {12000, 8000}}}};
        REQUIRE_FALSE(copper_connected(b, res, 0));
        const RouterOptions opt;
        REQUIRE(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(opt)) == 1);
        CHECK(res.nets[0].complete());
        CHECK(copper_connected(b, res, 0));
        CHECK(verify_routes(b, res, opt).empty());
    }

    SECTION("A track that stops in the recess of a pad does not connect the pad") {
        Board b = make_two_layer_board();
        // The center of the box is in the gap of this C-shaped pad.
        auto& pad = b.pads.at(static_cast<std::size_t>(b.nets[0].pads[0]));
        pad.copper[0].shape = Shape::polygon({{3500, 7500}, {4500, 7500}, {4500, 7700}, {3700, 7700},
                                              {3700, 8300}, {4500, 8300}, {4500, 8500}, {3500, 8500}});
        RouteResult res;
        res.nets.resize(b.nets.size());
        res.nets[0].connections = 1;
        res.nets[0].issues = {"open pad"};
        const RouterOptions opt;
        CHECK(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(opt)) == 0);
        CHECK(res.clear_path_recovery.gate_rejected == 1);
        CHECK(res.nets[0].connections_routed == 0);
        CHECK(res.nets[0].issues == std::vector<std::string>{"open pad"});
        CHECK(res.nets[0].wires.empty());
        CHECK_FALSE(copper_connected(b, res, 0));
        CHECK(verify_routes(b, res, opt).empty());
    }

    SECTION("Incremental recovery uses only the fixed copper that the session keeps") {
        Board b = make_two_layer_board();
        RouteResult res;
        res.nets.resize(b.nets.size());
        const RouterOptions opt;
        SECTION("Use the end of the kept part and cross the removed wire and via") {
            b.fixed_wires = {{0, 0, 200, {{4000, 8000}, {6000, 8000}, {12000, 8000}}},
                             {1, 0, 200, {{8000, 1000}, {8000, 15000}}}};
            b.fixed_vias = {{1, 0, {10000, 8000}}};
            res.fixed_wire_removed = {1, 1};
            res.fixed_wire_kept_parts = {{0, {0, 0, 200, {{4000, 8000}, {6000, 8000}}}}};
            res.fixed_via_removed = {1};
            res.nets[0].connections = 1;
            REQUIRE_FALSE(copper_connected(b, res, 0, true));
            REQUIRE(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(opt)) == 1);
            CHECK(total_track_um(res) == 6000.0);
            CHECK_FALSE(copper_connected(b, res, 0));
            CHECK(copper_connected(b, res, 0, true));
        }
        SECTION("Do not remove the first survivor from the work board") {
            // GridRouter removed wire 0. Wire 1 now has index 0 on the work board.
            b.fixed_wires = {{0, 0, 200, {{4000, 8000}, {6000, 8000}}}};
            res.fixed_wire_removed = {1, 0};
            res.nets[0].connections = 1;
            REQUIRE(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(opt),
                                                           detail::RecoveryCopper::AsWritten) == 1);
            CHECK(total_track_um(res) == 6000.0);
            res.fixed_wire_removed.clear();
            CHECK(copper_connected(b, res, 0, true));
        }
        SECTION("Replace a removed via between two fixed wires") {
            b.fixed_wires = {{1, 0, 200, {{4000, 4000}, {8000, 4000}}},
                             {1, 1, 200, {{8000, 4000}, {12000, 4000}}}};
            b.fixed_vias = {{1, 0, {8000, 4000}}};
            res.fixed_via_removed = {1};
            res.nets[1].connections = 1;
            REQUIRE_FALSE(copper_connected(b, res, 1, true));
            REQUIRE(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(opt)) == 1);
            CHECK(total_vias(res) == 1);
            CHECK(copper_connected(b, res, 1, true));
        }
        CHECK(verify_routes(b, res, opt).empty());
    }

    SECTION("direct U-jog and cross-layer via-bridge recovery pass ImprovementGate") {
        Board b = make_two_layer_board();
        // A small F.Cu keepout blocks the straight route between U1 and U2. A U-shaped path fits.
        Keepout ko;
        ko.layer = 0;
        ko.kind = Keepout::Kind::All;
        ko.shape = Shape::polygon({{7700, 7700}, {8300, 7700}, {8300, 8300}, {7700, 8300}});
        b.keepouts.push_back(ko);

        RouterOptions raw_opt;
        raw_opt.edge_clearance_um = 300.0;
        raw_opt.hole_clearance_um = 200.0;
        raw_opt.hole_to_hole_um = 250.0;
        raw_opt.grid_um = 100.0;
        raw_opt.post_smooth_recovery = true;

        RouteResult res;
        res.grid_um = 100.0;
        res.nets.resize(b.nets.size());
        res.nets[0].connections = 1;
        res.nets[0].connections_routed = 0;
        res.nets[0].issues = {"no room left by other nets' routing: U2-1"};
        res.nets[1].connections = 1;
        res.nets[1].connections_routed = 0;
        res.nets[1].issues = {"no room left by other nets' routing: U4-1"};

        const int gained = detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(raw_opt));
        CHECK(gained == 2);
        CHECK(res.clear_path_recovery.nets_checked == 2);
        CHECK(res.clear_path_recovery.direct_hits == 1);
        CHECK(res.clear_path_recovery.search_hits == 1);
        CHECK(res.clear_path_recovery.vias_added >= 1);
        CHECK(res.clear_path_recovery.gate_accepted == 2);
        CHECK(res.clear_path_recovery.gate_rejected == 0);
        CHECK(res.nets[0].complete());
        CHECK(res.nets[0].issues.empty());
        CHECK(res.nets[1].complete());
        CHECK(res.nets[1].issues.empty());
        CHECK(verify_routes(b, res, raw_opt).empty());
        CHECK(copper_connected(b, res, 0));
        CHECK(copper_connected(b, res, 1));
    }

    SECTION("slot A* finds multi-bend same-layer corridor through staggered obstacles") {
        krtest::BoardSpec s;
        s.w = 20000;
        s.h = 16000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.with_via = true;
        s.extra_library =
            "    (image SmdF (pin PF 1 0 0))\n"
            "    (padstack PF (shape (circle F.Cu 500)) (attach off))\n";
        s.comps = {{"SmdF", "U1", 3000, 8000}, {"SmdF", "U2", 14000, 8000}};
        s.nets = {{"SIG_MAZE", {"U1-1", "U2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        // Two offset walls force an S-bend. Only the local search can find this path.
        Keepout w1;
        w1.layer = 0;
        w1.kind = Keepout::Kind::Wire;
        w1.shape = Shape::polygon({{6500, 1000}, {7200, 1000}, {7200, 10200}, {6500, 10200}});
        Keepout w2;
        w2.layer = 0;
        w2.kind = Keepout::Kind::Wire;
        w2.shape = Shape::polygon({{10200, 5800}, {10900, 5800}, {10900, 15000}, {10200, 15000}});
        b.keepouts.push_back(w1);
        b.keepouts.push_back(w2);

        RouterOptions raw_opt;
        raw_opt.edge_clearance_um = 300.0;
        raw_opt.grid_um = 100.0;
        raw_opt.post_smooth_recovery = true;

        RouteResult res;
        res.grid_um = 100.0;
        res.nets.resize(b.nets.size());
        res.nets[0].connections = 1;
        res.nets[0].connections_routed = 0;

        const int gained = detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(raw_opt));
        CHECK(gained == 1);
        CHECK(res.clear_path_recovery.search_hits == 1);
        CHECK(res.clear_path_recovery.vias_added == 0);
        CHECK(res.clear_path_recovery.expansions > 0);
        CHECK(res.nets[0].complete());
        CHECK(verify_routes(b, res, raw_opt).empty());
        CHECK(copper_connected(b, res, 0));
    }
}

TEST_CASE("Item 94: bounded B.Cu GND co-negotiation reroutes blocking GND without losing GND connectivity",
          "[escape_lanes][clear_path][clear_path_recovery]") {
    SECTION("single B.Cu GND segment detours on B.Cu so trapped signal completes") {
        krtest::BoardSpec s;
        s.w = 22000;
        s.h = 18000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.with_via = true;
        s.extra_library =
            "    (image SmdB (pin PB 1 0 0))\n"
            "    (padstack PB (shape (circle B.Cu 500)) (attach off))\n";
        s.comps = {
            {"SmdB", "G1", 11000, 4000},
            {"SmdB", "G2", 11000, 14000},
            {"SmdB", "S1", 7000, 9000},
            {"SmdB", "S2", 13200, 9000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"SIG", {"S1-1", "S2-1"}},
        };
        Board b = read_dsn(krtest::make_dsn(s));
        // Block F.Cu. The B.Cu corridor forces SIG to cross GND at x=11000.
        // GND can go around S1 or S2 on B.Cu.
        Keepout top_block;
        top_block.layer = 0;
        top_block.kind = Keepout::Kind::All;
        top_block.shape = Shape::polygon({{1000, 1000}, {21000, 1000}, {21000, 17000}, {1000, 17000}});
        b.keepouts.push_back(top_block);

        // Box S1 and S2 above and below with B.Cu keepouts that leave GND room to pass outside x=5000..17000.
        Keepout upper_bar;
        upper_bar.layer = 1;
        upper_bar.kind = Keepout::Kind::Wire;
        upper_bar.shape = Shape::polygon({{6200, 10600}, {10200, 10600}, {10200, 11400}, {6200, 11400}});
        Keepout lower_bar;
        lower_bar.layer = 1;
        lower_bar.kind = Keepout::Kind::Wire;
        lower_bar.shape = Shape::polygon({{6200, 6600}, {10200, 6600}, {10200, 7400}, {6200, 7400}});
        Keepout left_bar;
        left_bar.layer = 1;
        left_bar.kind = Keepout::Kind::Wire;
        left_bar.shape = Shape::polygon({{5400, 6600}, {6200, 6600}, {6200, 11400}, {5400, 11400}});
        b.keepouts.push_back(upper_bar);
        b.keepouts.push_back(lower_bar);
        b.keepouts.push_back(left_bar);

        RouterOptions raw_opt;
        raw_opt.edge_clearance_um = 300.0;
        raw_opt.grid_um = 100.0;
        raw_opt.gnd_conegotiate = true;

        RouteResult res;
        res.grid_um = 100.0;
        res.nets.resize(b.nets.size());
        // GND runs along x=11000 on B.Cu and blocks the exit from S1.
        res.nets[0].connections = 1;
        res.nets[0].connections_routed = 1;
        res.nets[0].wires.push_back({1, 200.0, {{11000, 4000}, {11000, 14000}}});
        // SIG is open.
        res.nets[1].connections = 1;
        res.nets[1].connections_routed = 0;

        REQUIRE(copper_connected(b, res, 0));
        REQUIRE_FALSE(copper_connected(b, res, 1));

        SECTION("The GND pass cannot move protected copper or fanout stubs") {
            if (GENERATE(true, false)) raw_opt.protected_nets = {"GND"};
            else res.nets[0].fanout = true;
            CHECK(detail::gnd_conegotiate_bcu(b, res, detail::with_margin(raw_opt)) == 0);
            CHECK(res.gnd_conegotiate.gnd_segments_tested == 0);
            CHECK(copper_connected(b, res, 0));
            CHECK_FALSE(copper_connected(b, res, 1));
            CHECK(verify_routes(b, res, raw_opt).empty());
        }

        SECTION("Neither pass counts a signal stub with no pad") {
            // Close the pocket. The stub on the left of GND needs a GND detour.
            Keepout wall = left_bar;
            wall.shape = Shape::polygon({{8000, 7000}, {8400, 7000}, {8400, 11000}, {8000, 11000}});
            b.keepouts.push_back(wall);
            res.nets[1].issues = {"open pad"};
            SECTION("Post-smooth recovery can reach a stub on the right") {
                res.nets[1].wires.push_back({1, 200, {{11800, 9000}, {12000, 9000}}});
                CHECK(detail::post_smooth_clear_path_recovery(b, res, detail::with_margin(raw_opt)) == 0);
                CHECK(res.clear_path_recovery.gate_rejected == 0);
            }
            SECTION("GND co-negotiation can expose a stub on the left") {
                res.nets[1].wires.push_back({1, 200, {{9200, 9000}, {9600, 9000}}});
                CHECK(detail::gnd_conegotiate_bcu(b, res, detail::with_margin(raw_opt)) == 0);
                CHECK(res.gnd_conegotiate.gate_rejected == 0);
            }
            CHECK(res.nets[1].connections_routed == 0);
            CHECK(res.nets[1].issues == std::vector<std::string>{"open pad"});
            CHECK(res.nets[1].wires.size() == 1);
            CHECK_FALSE(copper_connected(b, res, 1));
            CHECK(copper_connected(b, res, 0));
            CHECK(verify_routes(b, res, raw_opt).empty());
        }

        SECTION("The nearest GND segment comes first for distances less than 0.001 um apart") {
            // The three distances are 0, 0.0008 and 0.0016 um. Only the first segment seals the pocket.
            res.nets[0].wires.push_back({1, 200, {{8300, 9000.0008}, {8300, 9300}}});
            res.nets[0].wires.push_back({1, 200, {{9600, 9000.0016}, {9600, 9300}}});
            do {
                RouteResult trial = res;
                REQUIRE(detail::gnd_conegotiate_bcu(b, trial, detail::with_margin(raw_opt)) == 1);
                CHECK(trial.gnd_conegotiate.gnd_segments_tested == 1);
                CHECK(copper_connected(b, trial, 0));
                CHECK(copper_connected(b, trial, 1));
                CHECK(verify_routes(b, trial, raw_opt).empty());
            } while (std::next_permutation(res.nets[0].wires.begin(), res.nets[0].wires.end(),
                                           [](const auto& a, const auto& c) { return a.pts[0].y < c.pts[0].y; }));
        }

        SECTION("Only the GND pass can close the original open connection") {
            RouteResult psr_copy = res;
            CHECK(detail::post_smooth_clear_path_recovery(b, psr_copy, detail::with_margin(raw_opt)) == 0);

            const int gained = detail::gnd_conegotiate_bcu(b, res, detail::with_margin(raw_opt));
            CHECK(gained == 1);
            CHECK(res.gnd_conegotiate.nets_checked == 1);
            CHECK(res.gnd_conegotiate.gnd_segments_tested >= 1);
            CHECK(res.gnd_conegotiate.signal_routes_found == 1);
            CHECK(res.gnd_conegotiate.gnd_reroutes_found == 1);
            CHECK(res.gnd_conegotiate.gate_accepted == 1);
            CHECK(res.gnd_conegotiate.gate_rejected == 0);
            CHECK(res.nets[1].complete());
            CHECK(verify_routes(b, res, raw_opt).empty());
            CHECK(copper_connected(b, res, 0));
            CHECK(copper_connected(b, res, 1));
        }
    }

    SECTION("bottom_copper GND multi-segment wire splits and uses a 2-via bridge over top_copper") {
        krtest::BoardSpec s;
        s.w = 22000;
        s.h = 18000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.with_via = true;
        s.extra_library =
            "    (image SmdB (pin PB 1 0 0))\n"
            "    (padstack PB (shape (circle B.Cu 500)) (attach off))\n";
        s.comps = {
            {"SmdB", "G1", 11000, 3000},
            {"SmdB", "G2", 11000, 15000},
            {"SmdB", "S1", 6000, 9000},
            {"SmdB", "S2", 16000, 9000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"SIG", {"S1-1", "S2-1"}},
        };
        Board b = read_dsn(krtest::make_dsn(s));
        // Use the layer names from interf_u.
        b.layers[0].name = "top_copper";
        b.layers[1].name = "bottom_copper";

        // Keep SIG on bottom_copper. Leave via sites for GND at y=6000 and y=12000.
        Keepout upper_bar;
        upper_bar.layer = 1;
        upper_bar.kind = Keepout::Kind::Wire;
        upper_bar.shape = Shape::polygon({{1000, 10800}, {10000, 10800}, {10000, 11400}, {1000, 11400}});
        Keepout lower_bar;
        lower_bar.layer = 1;
        lower_bar.kind = Keepout::Kind::Wire;
        lower_bar.shape = Shape::polygon({{1000, 6600}, {10000, 6600}, {10000, 7200}, {1000, 7200}});
        Keepout top_s1;
        top_s1.layer = 0;
        top_s1.kind = Keepout::Kind::All;
        top_s1.shape = Shape::polygon({{1000, 6600}, {9800, 6600}, {9800, 11400}, {1000, 11400}});
        Keepout right_wall;
        right_wall.layer = 1;
        right_wall.kind = Keepout::Kind::Wire;
        right_wall.shape = Shape::polygon({{17200, 1000}, {18000, 1000}, {18000, 17000}, {17200, 17000}});
        b.keepouts.push_back(upper_bar);
        b.keepouts.push_back(lower_bar);
        b.keepouts.push_back(top_s1);
        b.keepouts.push_back(right_wall);

        RouterOptions raw_opt;
        raw_opt.edge_clearance_um = 300.0;
        raw_opt.grid_um = 100.0;
        raw_opt.gnd_conegotiate = true;

        RouteResult res;
        res.grid_um = 100.0;
        res.nets.resize(b.nets.size());
        res.nets[0].connections = 1;
        res.nets[0].connections_routed = 1;
        // The middle GND segment from (11000,6000) to (11000,12000) blocks SIG.
        res.nets[0].wires.push_back({1, 200.0, {{11000, 3000}, {11000, 6000}, {11000, 12000}, {11000, 15000}}});
        res.nets[1].connections = 1;
        res.nets[1].connections_routed = 0;

        const int gained = detail::gnd_conegotiate_bcu(b, res, detail::with_margin(raw_opt));
        CHECK(gained == 1);
        CHECK(res.gnd_conegotiate.gate_accepted == 1);
        CHECK(res.nets[1].complete());
        CHECK(verify_routes(b, res, raw_opt).empty());
        CHECK(copper_connected(b, res, 0));
        CHECK(copper_connected(b, res, 1));
    }

    SECTION("does not alter GND when signal already has a clear path without lifting GND") {
        krtest::BoardSpec s;
        s.w = 20000;
        s.h = 16000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.with_via = true;
        s.extra_library =
            "    (image SmdB (pin PB 1 0 0))\n"
            "    (padstack PB (shape (circle B.Cu 500)) (attach off))\n";
        s.comps = {
            {"SmdB", "G1", 4000, 4000},
            {"SmdB", "G2", 14000, 4000},
            {"SmdB", "S1", 4000, 11000},
            {"SmdB", "S2", 14000, 11000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"SIG", {"S1-1", "S2-1"}},
        };
        Board b = read_dsn(krtest::make_dsn(s));

        RouterOptions raw_opt;
        raw_opt.edge_clearance_um = 300.0;
        raw_opt.grid_um = 100.0;
        raw_opt.gnd_conegotiate = true;

        RouteResult res;
        res.grid_um = 100.0;
        res.nets.resize(b.nets.size());
        res.nets[0].connections = 1;
        res.nets[0].connections_routed = 1;
        res.nets[0].wires.push_back({1, 200.0, {{4000, 4000}, {14000, 4000}}});
        res.nets[1].connections = 1;
        res.nets[1].connections_routed = 0;

        const int gained = detail::gnd_conegotiate_bcu(b, res, detail::with_margin(raw_opt));
        CHECK(gained == 0);
        CHECK(res.gnd_conegotiate.signal_routes_found == 0);
        CHECK(res.nets[0].wires.size() == 1);
    }

    SECTION("Both recovery passes give identical sessions with one and four threads") {
        krtest::BoardSpec s;
        s.w = 18000;
        s.h = 14000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.with_via = true;
        s.extra_library =
            "    (image Dip2 (pin Pth 1 0 -1000) (pin Pth 2 0 1000))\n"
            "    (padstack Pth (shape (circle F.Cu 700)) (shape (circle B.Cu 700)) (attach off))\n";
        s.comps = {
            {"Dip2", "U1", 4000, 7000},
            {"Dip2", "U2", 14000, 7000},
        };
        s.nets = {
            {"GND", {"U1-1", "U2-1"}},
            {"N1", {"U1-2", "U2-2"}},
        };
        const std::string dsn_text = krtest::make_dsn(s);
        const Board b = read_dsn(dsn_text);

        RouterOptions opt;
        opt.grid_um = 100.0;
        CHECK_FALSE(opt.escape_lanes);
        CHECK_FALSE(opt.post_smooth_recovery);
        CHECK_FALSE(opt.gnd_conegotiate);
        opt.post_smooth_recovery = true;
        opt.gnd_conegotiate = true;
        opt.threads = 1;
        const RouteResult r1 = route_board(b, opt);
        opt.threads = 4;
        const RouteResult r4 = route_board(b, opt);

        CHECK(render_ses(b, r1) == render_ses(b, r4));
        CHECK(verify_routes(b, r1, opt).empty());
        check_all_routed_connected(b, r1);

        CHECK(r1.clear_path_recovery == r4.clear_path_recovery);
        CHECK(r1.gnd_conegotiate == r4.gnd_conegotiate);
        CHECK(r1.expansions == r4.expansions);
    }
}
