// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "../tools/joint_pin_escape.hpp"
#include "kr/dsn_reader.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;
namespace study = kr::joint_pin_escape;

void check_trial(const study::Trial& trial, int threads) {
    RouterOptions options;
    options.threads = threads;
    REQUIRE(trial.report.certified);
    REQUIRE(trial.report.proved_optimal);
    CHECK(trial.report.max_decisions == study::decision_limit);
    CHECK(trial.report.decisions <= trial.report.max_decisions);
    CHECK(trial.route.expansions == 0);
    CHECK(verify_routes(trial.board, trial.route, options).empty());
    REQUIRE(trial.board.nets.size() == 16);
    REQUIRE(trial.route.nets.size() == 16);
    int connected = 0;
    std::int64_t length = 0;
    const auto permission = study::contract();
    const auto& group = permission.groups.front();
    const auto moves = pin_permutation::moves(group, trial.destinations);
    REQUIRE(verify_swap_permutation(study::fixture(group), permission, moves).accepted);
    for (int i = 0; i < 16; ++i) {
        const auto& net = trial.board.nets[i];
        REQUIRE(net.pads.size() == 2);
        CHECK(net.name == "N_" + group.units[i].name);
        for (int index : net.pads) {
            const auto& pad = trial.board.pads[index];
            CHECK(pad.pin == group.units[pad.ref == "J1" ? i : trial.destinations[i]].name);
        }
        const auto& route = trial.route.nets[i];
        const bool joined = krtest::copper_connected(trial.board, trial.route, i);
        CHECK(joined == route.complete());
        if (joined) ++connected;
        CHECK(route.vias.empty());
        for (const auto& wire : route.wires) {
            CHECK(wire.layer == 0);
            for (std::size_t j = 1; j < wire.pts.size(); ++j) {
                const auto d = wire.pts[j] - wire.pts[j - 1];
                REQUIRE((d.x == 0) != (d.y == 0));
                length += std::llround(std::abs(d.x) + std::abs(d.y));
            }
        }
    }
    CHECK(connected == trial.route.connections_routed);
    CHECK(connected == trial.report.routed_nets);
    CHECK(length == trial.report.total_track_um);
    CHECK(trial.report.total_vias == 0);
}

TEST_CASE("16 free pins reach the known optimum with joint selection but tie on escapes", "[item262]") {
    const auto result = study::compare(1);
    // Each quarter has three straight 2 mm exits and one 5 mm inner escape.
    // The four rotations of this construction attain the matching lower bound.
    const std::vector<std::size_t> optimum{0, 1, 5, 2, 3, 7, 6, 11, 15, 14, 10, 13, 12, 8, 9, 4};
    CHECK(result.joint.destinations == optimum);
    CHECK(result.lower_bound_um == 44'000);
    CHECK(result.joint.report.total_track_um == result.lower_bound_um);
    CHECK(result.two_stage.report.total_track_um == 48'000);
    CHECK(result.two_stage.route.connections_routed == 16);
    CHECK(result.joint.route.connections_routed == 16);
    CHECK(result.two_stage.report.total_candidates < result.joint.report.total_candidates);
    CHECK(result.two_stage.report.conflict_edges > 0);
    check_trial(result.two_stage, 1);
    check_trial(result.joint, 1);
}

TEST_CASE("Pin and escape comparison reproduces both sessions and the filed record", "[item262]") {
    const auto filed = read_file(std::string(KR_SOURCE_DIR) +
        "/bench/sweeps/2026-12-29_item262-joint-pin-escape/results.json");
    const auto first = study::compare(1);
    REQUIRE(study::results_json(first) == filed);
    for (int threads : {1, 4, 8, 4, 8}) {
        CAPTURE(threads);
        const auto repeat = study::compare(threads);
        CHECK(study::results_json(repeat) == filed);
        CHECK(repeat.two_stage.session == first.two_stage.session);
        CHECK(repeat.joint.session == first.joint.session);
        CHECK(repeat.two_stage.report == first.two_stage.report);
        CHECK(repeat.joint.report == first.joint.report);
        check_trial(repeat.two_stage, threads);
        check_trial(repeat.joint, threads);
    }
}

TEST_CASE("Every conflict in the escape window agrees with integer geometry", "[item262]") {
    const auto pcb = study::fixture(study::contract().groups.front());
    const auto board = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb));
    const auto window = study::make_window(board, 1);
    const auto graph = build_conflict_graph(board, {}, window.zone);
    REQUIRE_FALSE(graph.edge_budget_exceeded);
    REQUIRE(graph.total_vars == 340);
    // On this 1 mm lattice two disjoint orthogonal paths are at least 1 mm
    // apart. Only crossings, shared ends and overlaps violate the 451 um rule.
    auto intersects = [](const CandidateRoute& a, const CandidateRoute& b) {
        const auto& x = a.wires.front().pts;
        const auto& y = b.wires.front().pts;
        auto point = [](Vec2 p) { return exact::Point{std::llround(p.x), std::llround(p.y)}; };
        for (std::size_t i = 1; i < x.size(); ++i)
            for (std::size_t j = 1; j < y.size(); ++j)
                if (exact::crossing(point(x[i - 1]), point(x[i]), point(y[j - 1]), point(y[j])) !=
                    exact::Crossing::Apart) return true;
        return false;
    };
    for (int a = 0; a < 16; ++a) {
        const auto& left = window.zone.nets[a].candidates;
        for (int b = 0; b < a; ++b) {
            const auto& right = window.zone.nets[b].candidates;
            for (int i = 0; i < static_cast<int>(left.size()); ++i)
                for (int j = 0; j < static_cast<int>(right.size()); ++j)
                    if (graph.conflicts(a, i, b, j) != intersects(left[i], right[j])) {
                        CAPTURE(a, i, b, j);
                        FAIL("Window graph and integer clearance disagree");
                    }
        }
    }
}

TEST_CASE("The window excludes obstructed paths and counts only connected escapes", "[item262]") {
    const auto permission = study::contract();
    const auto pcb = study::fixture(permission.groups.front());
    const auto board = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb));
    REQUIRE_THROWS_AS(study::make_window(board, 0), std::invalid_argument);
    REQUIRE_THROWS_AS(study::make_window(board, 17), std::invalid_argument);
    auto window = study::make_window(board, 1);
    CHECK(window.paths_tested == 1360);
    // The straight inner escape crosses the outer pad. The detour clears it.
    const std::vector<exact::Point> pads{{6000, -6000}, {6000, -4000}, {6000, -2000}};
    CHECK_FALSE(study::clear({pads.front(), pads.back()}, pads));
    CHECK(study::clear({pads.front(), {5000, -6000}, {5000, -2000}, pads.back()}, pads));

    // Withhold every path to one exit. Its pin must still be assigned exactly once.
    window.zone.nets.front().candidates.clear();
    for (auto method : {study::Method::TwoStage, study::Method::Joint}) {
        const auto trial = study::solve(pcb, permission, board, window, method, {});
        CHECK(trial.report.partial_solution);
        CHECK(trial.route.connections_routed == 15);
        CHECK_FALSE(krtest::copper_connected(trial.board, trial.route, 0));
        check_trial(trial, 1);
    }
}
}  // namespace
