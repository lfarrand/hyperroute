// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/router.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

// Build a clean 2-layer rectangular synthetic PCB with `num_nets` empty nets and 1 through-via padstack.
Board make_synthetic_board(int num_nets,
                           double width_um = 40000.0,
                           double height_um = 30000.0,
                           double track_w = 200.0,
                           double clear_um = 200.0) {
    Board b;
    b.name = "conflict_sat_test";
    b.resolution_unit = "um";
    b.resolution_value = 10.0;  // 0.1 um resolution
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {width_um, 0.0}, {width_um, height_um}, {0.0, height_um}}};
    b.default_width = track_w;
    b.default_clearance = clear_um;
    b.vias.push_back(ViaPadstack{"Via[0-1]_600:300_um", 600.0, 300.0, 0, 1});
    b.nets.resize(static_cast<std::size_t>(num_nets));
    for (int i = 0; i < num_nets; ++i) {
        b.nets[static_cast<std::size_t>(i)].name = "N" + std::to_string(i);
        b.nets[static_cast<std::size_t>(i)].width = track_w;
        b.nets[static_cast<std::size_t>(i)].clearance = clear_um;
        b.nets[static_cast<std::size_t>(i)].via = 0;
    }
    return b;
}

RouterOptions test_router_options() {
    RouterOptions opt;
    opt.edge_clearance_um = 500.0;
    opt.hole_clearance_um = 200.0;
    opt.hole_to_hole_um = 200.0;
    opt.clearance_margin_um = 10.0;
    opt.routed_margin_um = 1.0;
    return opt;
}

int add_smd_pad(Board& b, int net_id, const std::string& ref, const std::string& pin, int layer, Vec2 pos,
                double radius = 250.0) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net_id;
    p.pos = pos;
    p.copper.push_back({layer, Shape::circle(pos, radius)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    b.nets[static_cast<std::size_t>(net_id)].pads.push_back(idx);
    return idx;
}

CandidateRoute make_fcu_route(int cand_id, std::vector<Vec2> pts, double width = 200.0) {
    CandidateRoute c;
    c.candidate_id = cand_id;
    c.wires.push_back(RoutedWire{0, width, std::move(pts)});
    return c;
}

// 2-layer detour: F.Cu from p0 -> via0 -> B.Cu polyline -> via1 -> F.Cu to p1.
CandidateRoute make_bcu_detour(int cand_id,
                               Vec2 p0,
                               Vec2 via0,
                               std::vector<Vec2> bcu_mid,
                               Vec2 via1,
                               Vec2 p1,
                               double width = 200.0,
                               int via_padstack = 0) {
    CandidateRoute c;
    c.candidate_id = cand_id;
    c.wires.push_back(RoutedWire{0, width, {p0, via0}});
    std::vector<Vec2> bpts;
    bpts.push_back(via0);
    for (const auto& pt : bcu_mid) bpts.push_back(pt);
    bpts.push_back(via1);
    c.wires.push_back(RoutedWire{1, width, std::move(bpts)});
    c.wires.push_back(RoutedWire{0, width, {via1, p1}});
    c.vias.push_back(RoutedVia{via_padstack, via0});
    c.vias.push_back(RoutedVia{via_padstack, via1});
    return c;
}

// Simulate greedy net-by-net routing in a given `order` of normalized net indices, always
// picking each net's cheapest candidate (ascending vias, track_um, candidate_id) that does
// not conflict with previously routed nets. Returns number of nets successfully routed.
int greedy_route_count(const ConflictGraph& graph, const std::vector<int>& order) {
    std::vector<int> chosen_vars;
    chosen_vars.reserve(order.size());
    int routed = 0;
    for (const int ni : order) {
        const auto& cands = graph.nets[static_cast<std::size_t>(ni)].candidates;
        std::vector<int> idx(cands.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::sort(idx.begin(), idx.end(), [&](int a, int b) {
            const auto& ca = cands[static_cast<std::size_t>(a)];
            const auto& cb = cands[static_cast<std::size_t>(b)];
            if (ca.via_count != cb.via_count) return ca.via_count < cb.via_count;
            if (ca.track_um != cb.track_um) return ca.track_um < cb.track_um;
            return ca.candidate_id < cb.candidate_id;
        });
        const int base = graph.var_offset[static_cast<std::size_t>(ni)];
        for (const int p : idx) {
            const int v = base + p;
            bool ok = true;
            for (const int prev : chosen_vars) {
                const auto& row = graph.adj[static_cast<std::size_t>(v)];
                if (std::binary_search(row.begin(), row.end(), prev)) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                chosen_vars.push_back(v);
                ++routed;
                break;
            }
        }
    }
    return routed;
}

// Construct an N-net greedy-defeating crossing/corridor conflict zone on a 2-layer PCB:
// Every net i has:
//   - Candidate 0 (strictly cheapest, 0 vias, straight F.Cu shortcut across the central
//     via column x = 10000): whichever net is routed FIRST in ANY greedy net ordering picks
//     Candidate 0, blocking the shared F.Cu corridor AND colliding with another net's via
//     landing zone, leaving at least 1 net unroutable!
//   - Candidate 1 (legal coordinated slot): routes via dedicated non-overlapping parallel
//     corridor lanes (half on F.Cu outer lanes, half on B.Cu with staggered vias), so ALL
//     N nets route simultaneously with 0 verify_routes() violations and copper_connected()!
//   - Candidate 2 (decoy shared lane): shares a single central lane with its neighbour,
//     giving realistic multi-candidate branching.
struct GreedyTrapFixture {
    Board board;
    RouterOptions opt;
    ConflictZone zone;
};

GreedyTrapFixture make_greedy_defeating_puzzle(int num_nets) {
    GreedyTrapFixture f;
    const double pitch = 2000.0;
    const double col_pitch = 1200.0;
    const double y_base = 3000.0;
    const double board_h = y_base + pitch * static_cast<double>(num_nets) + 4000.0;
    const double x_left = 2000.0;
    const double x_col0 = 5000.0;
    const double x_right = x_col0 + col_pitch * static_cast<double>(num_nets) + 3000.0;
    const double board_w = x_right + 2000.0;
    f.board = make_synthetic_board(num_nets, board_w, board_h, 200.0, 200.0);
    f.opt = test_router_options();

    // Classic 2-layer Manhattan bus twist:
    //   Left pads at (x_left, y_base + 2000*i), right pads staggered by +1000 um at
    //   (x_right, y_base + 1000 + 2000*(N-1-i)). Every F.Cu horizontal lane has a unique y
    //   spaced >= 1000 um apart, and every B.Cu vertical jog has a unique x spaced 1200 um apart.
    const double center_x = 0.5 * (x_left + x_right);
    const double center_y = y_base + 0.5 * pitch * static_cast<double>(num_nets);

    for (int i = 0; i < num_nets; ++i) {
        const double y_l = y_base + pitch * static_cast<double>(i);
        const double y_r = y_base + 1000.0 + pitch * static_cast<double>(num_nets - 1 - i);
        const Vec2 p0{x_left, y_l};
        const Vec2 p1{x_right, y_r};
        add_smd_pad(f.board, i, "U1", std::to_string(i + 1), 0, p0);
        add_smd_pad(f.board, i, "U2", std::to_string(i + 1), 0, p1);

        ConflictZoneNet zn;
        zn.net_id = i;

        // Candidate 0 (GREEDY TRAP: 0 vias on F.Cu):
        // Sweeps through the central crossing AND directly over victim=(i+1)%N's via site.
        // Because 0 vias strictly beats 2 vias, whichever net greedy routes first picks Cand 0,
        // knocking out victim's Candidate 0 (central crossing), Candidate 1 (via site), and
        // Candidate 2 (shared B.Cu center), leaving victim with ZERO legal routes!
        const int victim = (i + 1) % num_nets;
        const double victim_x = x_col0 + col_pitch * static_cast<double>(victim);
        const double victim_y = y_base + pitch * static_cast<double>(victim);
        zn.candidates.push_back(
            make_fcu_route(0, {p0, {victim_x, victim_y}, {center_x, center_y}, p1}));

        // Candidate 1 (COORDINATED LEGAL SOLUTION):
        // F.Cu horizontal -> via_l at (jog_x, y_l) -> B.Cu vertical -> via_r at (jog_x, y_r) -> F.Cu horizontal.
        const double jog_x = x_col0 + col_pitch * static_cast<double>(i);
        const Vec2 via_l{jog_x, y_l};
        const Vec2 via_r{jog_x, y_r};
        zn.candidates.push_back(make_bcu_detour(1, p0, via_l, {}, via_r, p1));

        // Candidate 2 (DECOY 2-via detour): shares center_x on B.Cu with every other net's Cand 2
        // AND still lands its left via on victim's F.Cu via site.
        zn.candidates.push_back(
            make_bcu_detour(2, p0, {victim_x, victim_y}, {{center_x, victim_y}, {center_x, y_r}}, via_r, p1));

        f.zone.nets.push_back(std::move(zn));
    }
    return f;
}

}  // namespace

TEST_CASE("conflict_sat: greedy-defeating 6-net coupled puzzle solved & certified", "[conflict_sat]") {
    auto f = make_greedy_defeating_puzzle(6);
    const ConflictGraph graph = build_conflict_graph(f.board, f.opt, f.zone);
    REQUIRE(graph.nets.size() == 6);
    REQUIRE(graph.conflict_edges > 0);

    // Exhaustively prove greedy cheapest-first fails in EVERY single permutation (all 6! = 720)!
    std::vector<int> perm(6);
    std::iota(perm.begin(), perm.end(), 0);
    int best_greedy = 0;
    do {
        best_greedy = std::max(best_greedy, greedy_route_count(graph, perm));
    } while (std::next_permutation(perm.begin(), perm.end()));
    REQUIRE(best_greedy < 6);  // Greedy leaves at least 1 net unrouted in EVERY order!

    // Conflict-zone CDCL + weighted B&B finds the exact joint 6/6 legal solution!
    ConflictSatOptions sat_opt;
    sat_opt.max_decisions = 20000;
    sat_opt.optimize_objective = true;
    const ConflictSatResult sol = solve_conflict_zone(f.board, f.opt, f.zone, sat_opt);
    REQUIRE(sol.status == ConflictSatStatus::Sat);
    REQUIRE(sol.report.routed_nets == 6);
    REQUIRE(sol.report.total_nets == 6);
    REQUIRE(sol.report.proved_optimal);
    REQUIRE(sol.minimal_unsat_core_net_ids.empty());
    REQUIRE(sol.report.conflicts > 0);
    REQUIRE(sol.report.learned_clauses > 0);

    // Certify and commit via verify_routes() AND verify copper_connected() for every net!
    RouteResult rr;
    const auto cert = certify_and_apply_conflict_solution(f.board, f.opt, f.zone, sol, rr);
    REQUIRE(cert.committed);
    REQUIRE(cert.violations.empty());
    REQUIRE(cert.report.certified);
    REQUIRE(cert.objective_delta.routed_nets_delta == 6);

    const auto drc = verify_routes(f.board, rr, f.opt);
    REQUIRE(drc.empty());
    for (int i = 0; i < 6; ++i) {
        CHECK(rr.nets[static_cast<std::size_t>(i)].complete());
        CHECK(krtest::copper_connected(f.board, rr, i));
    }
}

TEST_CASE("conflict_sat: greedy-defeating 12-net coupled puzzle solved & certified", "[conflict_sat]") {
    auto f = make_greedy_defeating_puzzle(12);
    const ConflictGraph graph = build_conflict_graph(f.board, f.opt, f.zone);
    REQUIRE(graph.nets.size() == 12);

    // Verify greedy cheapest-first fails across forward, reverse, interleaved, and rotated orders.
    std::vector<int> fwd(12), rev(12), rot(12), inter(12);
    std::iota(fwd.begin(), fwd.end(), 0);
    rev = fwd;
    std::reverse(rev.begin(), rev.end());
    rot = fwd;
    std::rotate(rot.begin(), rot.begin() + 5, rot.end());
    for (int i = 0; i < 6; ++i) {
        inter[static_cast<std::size_t>(2 * i)] = i;
        inter[static_cast<std::size_t>(2 * i + 1)] = 11 - i;
    }
    REQUIRE(greedy_route_count(graph, fwd) < 12);
    REQUIRE(greedy_route_count(graph, rev) < 12);
    REQUIRE(greedy_route_count(graph, rot) < 12);
    REQUIRE(greedy_route_count(graph, inter) < 12);

    const ConflictSatResult sol = solve_conflict_zone(f.board, f.opt, f.zone);
    REQUIRE(sol.status == ConflictSatStatus::Sat);
    REQUIRE(sol.report.routed_nets == 12);
    REQUIRE(sol.report.proved_optimal);
    REQUIRE(sol.minimal_unsat_core_net_ids.empty());

    RouteResult rr;
    const auto cert = certify_and_apply_conflict_solution(f.board, f.opt, f.zone, sol, rr);
    REQUIRE(cert.committed);
    REQUIRE(cert.violations.empty());
    REQUIRE(verify_routes(f.board, rr, f.opt).empty());
    for (int i = 0; i < 12; ++i) {
        CHECK(rr.nets[static_cast<std::size_t>(i)].complete());
        CHECK(krtest::copper_connected(f.board, rr, i));
    }
}

TEST_CASE("conflict_sat: minimal UNSAT-core extraction and SATRoute iterative expansion on 12-net board",
          "[conflict_sat]") {
    // 12-net board:
    //   - 9 independently routable nets (0,1,2, 4,5,6, 8,9,11) on well-separated F.Cu lanes
    //   - 3 hidden bottleneck nets (3, 7, 10) competing for ONLY 2 non-crossing F.Cu channels
    //     through a tight horizontal gap (y = 14000 and y = 15200).
    Board board = make_synthetic_board(12, 36000.0, 32000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();
    ConflictZone zone;

    const std::vector<int> bottleneck = {3, 7, 10};
    auto is_bottleneck = [&](int ni) {
        return std::find(bottleneck.begin(), bottleneck.end(), ni) != bottleneck.end();
    };

    // Two shared F.Cu channels for the 3 bottleneck nets:
    const double chan_y[2] = {14000.0, 15200.0};
    int indep_slot = 0;
    int bot_slot = 0;

    for (int ni = 0; ni < 12; ++ni) {
        ConflictZoneNet zn;
        zn.net_id = ni;
        if (!is_bottleneck(ni)) {
            // Place well outside the central bottleneck band (y in 2000..11000 or 20000..29000).
            const double y = (indep_slot < 5) ? (2000.0 + 1800.0 * static_cast<double>(indep_slot))
                                              : (21000.0 + 1800.0 * static_cast<double>(indep_slot - 5));
            ++indep_slot;
            const Vec2 p0{2000.0, y};
            const Vec2 p1{32000.0, y};
            add_smd_pad(board, ni, "P" + std::to_string(ni), "1", 0, p0);
            add_smd_pad(board, ni, "P" + std::to_string(ni), "2", 0, p1);
            zn.candidates.push_back(make_fcu_route(0, {p0, p1}));
            zn.candidates.push_back(make_fcu_route(1, {p0, {17000.0, y + 300.0}, p1}));
        } else {
            // Bottleneck pads sit at x = 2000 and x = 32000 at y = 13000, 14600, 16200.
            // Both candidate routes for each bottleneck net pass through shared channel 0 or 1
            // between x = 10000 and x = 24000, so any two nets picking the same channel collide!
            const double y_pad = 13000.0 + 1600.0 * static_cast<double>(bot_slot);
            // Offset entry/exit x slightly per bottleneck net so their own vertical stubs stay clear!
            const double x_in = 6000.0 + 1200.0 * static_cast<double>(bot_slot);
            const double x_out = 28000.0 - 1200.0 * static_cast<double>(bot_slot);
            ++bot_slot;
            const Vec2 p0{2000.0, y_pad};
            const Vec2 p1{32000.0, y_pad};
            add_smd_pad(board, ni, "B" + std::to_string(ni), "1", 0, p0);
            add_smd_pad(board, ni, "B" + std::to_string(ni), "2", 0, p1);
            for (int ch = 0; ch < 2; ++ch) {
                zn.candidates.push_back(
                    make_fcu_route(ch, {p0, {x_in, y_pad}, {x_in, chan_y[ch]}, {x_out, chan_y[ch]}, {x_out, y_pad}, p1}));
            }
        }
        zone.nets.push_back(std::move(zn));
    }

    // 1. Solve must prove UNSAT and isolate EXACTLY {3, 7, 10}.
    ConflictSatOptions sat_opt;
    sat_opt.allow_partial = false;
    sat_opt.extract_unsat_core = true;
    const ConflictSatResult unsat_res = solve_conflict_zone(board, opt, zone, sat_opt);
    REQUIRE(unsat_res.status == ConflictSatStatus::Unsat);
    REQUIRE(unsat_res.minimal_unsat_core_net_ids == bottleneck);
    REQUIRE(unsat_res.report.minimal_unsat_core_net_ids == bottleneck);
    REQUIRE(unsat_res.report.routed_nets == 0);

    // 2. Standalone extract_minimal_unsat_core() must match and prove minimality.
    const UnsatCoreResult core_res = extract_minimal_unsat_core(board, opt, zone);
    REQUIRE(core_res.status == ConflictSatStatus::Unsat);
    REQUIRE(core_res.proved_minimal);
    REQUIRE(core_res.core_net_ids == bottleneck);

    // 3. Prove minimality: removing ANY 1 of the 3 core nets makes the remaining core SAT!
    for (const int drop_net : bottleneck) {
        ConflictZone sub_zone;
        for (const auto& zn : zone.nets) {
            if (zn.net_id != drop_net) sub_zone.nets.push_back(zn);
        }
        const ConflictSatResult sub_res = solve_conflict_zone(board, opt, sub_zone);
        REQUIRE(sub_res.status == ConflictSatStatus::Sat);
        REQUIRE(sub_res.report.routed_nets == 11);
    }

    // 4. MaxSAT partial recovery on the UNSAT 12-net board routes 11/12 nets cleanly!
    ConflictSatOptions partial_opt;
    partial_opt.allow_partial = true;
    partial_opt.extract_unsat_core = true;
    const ConflictSatResult partial_res = solve_conflict_zone(board, opt, zone, partial_opt);
    REQUIRE(partial_res.status == ConflictSatStatus::Unsat);
    REQUIRE(partial_res.report.partial_solution);
    REQUIRE(partial_res.report.proved_optimal);
    REQUIRE(partial_res.report.routed_nets == 11);
    REQUIRE(partial_res.minimal_unsat_core_net_ids == bottleneck);

    // Reject partial commit when allow_partial_commit == false.
    RouteResult rr_partial;
    const auto rejected_partial =
        certify_and_apply_conflict_solution(board, opt, zone, partial_res, rr_partial, /*allow_partial_commit=*/false);
    REQUIRE_FALSE(rejected_partial.committed);
    REQUIRE(rr_partial.nets.empty());

    // Commit partial solution when allow_partial_commit == true and verify 0 DRC violations.
    const auto committed_partial =
        certify_and_apply_conflict_solution(board, opt, zone, partial_res, rr_partial, /*allow_partial_commit=*/true);
    REQUIRE(committed_partial.committed);
    REQUIRE(committed_partial.violations.empty());
    REQUIRE(verify_routes(board, rr_partial, opt).empty());
    int connected_count = 0;
    for (int ni = 0; ni < 12; ++ni) {
        if (krtest::copper_connected(board, rr_partial, ni)) ++connected_count;
    }
    REQUIRE(connected_count == 11);

    // 5. SATRoute iterative loop: add a B.Cu detour candidate ONLY for core net 7!
    // Net 7 pads are at (2000, 14600) and (32000, 14600). Place vias at x = 4200 and x = 29800
    // (well away from bottleneck vertical stubs at x >= 6000 and x <= 28000!).
    for (auto& zn : zone.nets) {
        if (zn.net_id == 7) {
            const Vec2 p0{2000.0, 14600.0};
            const Vec2 p1{32000.0, 14600.0};
            const Vec2 v0{4200.0, 14600.0};
            const Vec2 v1{29800.0, 14600.0};
            zn.candidates.push_back(make_bcu_detour(2, p0, v0, {{4200.0, 17800.0}, {29800.0, 17800.0}}, v1, p1));
        }
    }

    const ConflictSatResult repaired_res = solve_conflict_zone(board, opt, zone);
    REQUIRE(repaired_res.status == ConflictSatStatus::Sat);
    REQUIRE(repaired_res.report.routed_nets == 12);
    REQUIRE(repaired_res.report.proved_optimal);
    REQUIRE(repaired_res.minimal_unsat_core_net_ids.empty());

    // Extract minimal core on SAT board returns Sat + empty core.
    const UnsatCoreResult sat_core = extract_minimal_unsat_core(board, opt, zone);
    REQUIRE(sat_core.status == ConflictSatStatus::Sat);
    REQUIRE(sat_core.core_net_ids.empty());
    REQUIRE(sat_core.proved_minimal);

    // Certify and verify full 12/12 connectivity + 0 DRC violations!
    RouteResult rr_full;
    const auto cert_full = certify_and_apply_conflict_solution(board, opt, zone, repaired_res, rr_full);
    REQUIRE(cert_full.committed);
    REQUIRE(cert_full.violations.empty());
    REQUIRE(verify_routes(board, rr_full, opt).empty());
    for (int ni = 0; ni < 12; ++ni) {
        CHECK(rr_full.nets[static_cast<std::size_t>(ni)].complete());
        CHECK(krtest::copper_connected(board, rr_full, ni));
    }
}

TEST_CASE("conflict_sat: certification rollback guard on external obstacle clash", "[conflict_sat]") {
    Board board = make_synthetic_board(4, 24000.0, 16000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();

    // Net 0..2 are in the conflict zone; net 3 is an external already-routed net.
    for (int ni = 0; ni < 4; ++ni) {
        const double y = 3000.0 + 2500.0 * static_cast<double>(ni);
        add_smd_pad(board, ni, "R" + std::to_string(ni), "1", 0, {2000.0, y});
        add_smd_pad(board, ni, "R" + std::to_string(ni), "2", 0, {20000.0, y});
    }

    // Add an external fixed keepout right across net 1's candidate track at (11000, 5500)!
    Keepout ko;
    ko.kind = Keepout::Kind::All;
    ko.layer = 0;
    ko.shape = Shape::rect(10500.0, 5000.0, 11500.0, 6000.0);
    board.keepouts.push_back(ko);

    ConflictZone zone;
    for (int ni = 0; ni < 3; ++ni) {
        const double y = 3000.0 + 2500.0 * static_cast<double>(ni);
        ConflictZoneNet zn;
        zn.net_id = ni;
        zn.candidates.push_back(make_fcu_route(0, {{2000.0, y}, {20000.0, y}}));
        zone.nets.push_back(std::move(zn));
    }

    // The 3 zone candidates don't conflict with each other, so solve_conflict_zone returns SAT.
    const ConflictSatResult sol = solve_conflict_zone(board, opt, zone);
    REQUIRE(sol.status == ConflictSatStatus::Sat);
    REQUIRE(sol.report.routed_nets == 3);

    // Pre-populate RouteResult with external net 3 already routed cleanly.
    RouteResult rr;
    rr.nets.resize(4);
    rr.nets[3].connections = 1;
    rr.nets[3].connections_routed = 1;
    rr.nets[3].wires.push_back(RoutedWire{0, 200.0, {{2000.0, 10500.0}, {20000.0, 10500.0}}});
    rr.connections = 1;
    rr.connections_routed = 1;
    rr.nets_to_route = 1;
    rr.nets_complete = 1;
    REQUIRE(verify_routes(board, rr, opt).empty());

    // Certification MUST catch the external keepout clash, reject, and roll back cleanly!
    const auto cert = certify_and_apply_conflict_solution(board, opt, zone, sol, rr);
    REQUIRE_FALSE(cert.committed);
    REQUIRE_FALSE(cert.violations.empty());
    REQUIRE_FALSE(cert.report.certified);
    REQUIRE(cert.report.certification_violations == static_cast<int>(cert.violations.size()));
    REQUIRE_THAT(cert.reject_reason, ContainsSubstring("rolled back"));

    // Verify RouteResult was left completely untouched (clean rollback!).
    REQUIRE(rr.nets[0].wires.empty());
    REQUIRE(rr.nets[1].wires.empty());
    REQUIRE(rr.nets[2].wires.empty());
    REQUIRE(rr.nets[3].wires.size() == 1);
    REQUIRE(rr.connections_routed == 1);
    REQUIRE(verify_routes(board, rr, opt).empty());
}

TEST_CASE("conflict_sat: CDCL learning, Luby restarts, decision budget cutoff, and determinism",
          "[conflict_sat]") {
    // Pigeonhole PHP(7, 6): 7 nets competing for 6 shared F.Cu channels.
    // Forces non-trivial CDCL conflicts, 1-UIP learned clauses, backjumps, and Luby restarts!
    Board board = make_synthetic_board(7, 26000.0, 24000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();
    ConflictZone zone;
    for (int ni = 0; ni < 7; ++ni) {
        const double y_pad = 3000.0 + 2500.0 * static_cast<double>(ni);
        const Vec2 p0{2000.0, y_pad};
        const Vec2 p1{24000.0, y_pad};
        add_smd_pad(board, ni, "P" + std::to_string(ni), "1", 0, p0);
        add_smd_pad(board, ni, "P" + std::to_string(ni), "2", 0, p1);
        ConflictZoneNet zn;
        zn.net_id = ni;
        for (int ch = 0; ch < 6; ++ch) {
            const double yc = 5000.0 + 2000.0 * static_cast<double>(ch);
            // Shared horizontal segment on [8000, 18000] forces exact pairwise incompatibility per channel.
            zn.candidates.push_back(make_fcu_route(ch, {p0, {8000.0, yc}, {18000.0, yc}, p1}));
        }
        zone.nets.push_back(std::move(zn));
    }

    // 1. Generous budget with small restart_base exercises Luby restarts + backjumps + UNSAT core.
    ConflictSatOptions full_opt;
    full_opt.max_decisions = 200000;
    full_opt.restart_base = 4;
    full_opt.extract_unsat_core = true;
    const ConflictSatResult r1 = solve_conflict_zone(board, opt, zone, full_opt);
    const ConflictSatResult r2 = solve_conflict_zone(board, opt, zone, full_opt);
    REQUIRE(r1.status == ConflictSatStatus::Unsat);
    REQUIRE(r1 == r2);
    REQUIRE(r1.report.to_json() == r2.report.to_json());
    REQUIRE(r1.report.conflicts > 4);
    REQUIRE(r1.report.learned_clauses > 0);
    REQUIRE(r1.report.restarts > 0);
    REQUIRE(r1.report.backjumps > 0);
    REQUIRE(r1.minimal_unsat_core_net_ids == std::vector<int>({0, 1, 2, 3, 4, 5, 6}));

    // 2. Permuting input zone.nets and candidate order gives BIT-IDENTICAL result and JSON!
    ConflictZone shuffled = zone;
    std::reverse(shuffled.nets.begin(), shuffled.nets.end());
    for (auto& zn : shuffled.nets) std::reverse(zn.candidates.begin(), zn.candidates.end());
    const ConflictSatResult r_shuf = solve_conflict_zone(board, opt, shuffled, full_opt);
    REQUIRE(r_shuf.status == r1.status);
    REQUIRE(r_shuf.assignment == r1.assignment);
    REQUIRE(r_shuf.minimal_unsat_core_net_ids == r1.minimal_unsat_core_net_ids);
    REQUIRE(r_shuf.report.decisions == r1.report.decisions);
    REQUIRE(r_shuf.report.conflicts == r1.report.conflicts);
    REQUIRE(r_shuf.report.learned_clauses == r1.report.learned_clauses);
    REQUIRE(r_shuf.report.restarts == r1.report.restarts);

    // 3. Hard deterministic decision budget cutoff!
    ConflictSatOptions tight_opt = full_opt;
    tight_opt.max_decisions = 2;
    const ConflictSatResult b1 = solve_conflict_zone(board, opt, zone, tight_opt);
    const ConflictSatResult b2 = solve_conflict_zone(board, opt, zone, tight_opt);
    REQUIRE(b1.status == ConflictSatStatus::BudgetExceeded);
    REQUIRE(b1.report.decisions == 2);
    REQUIRE_FALSE(b1.report.proved_optimal);
    REQUIRE(b1 == b2);
    REQUIRE(b1.report.to_json() == b2.report.to_json());

    // Standalone UNSAT core extractor also respects tight decision budget deterministically.
    const UnsatCoreResult core_budget = extract_minimal_unsat_core(board, opt, zone, 2);
    REQUIRE(core_budget.status == ConflictSatStatus::BudgetExceeded);
    REQUIRE_FALSE(core_budget.proved_minimal);
    REQUIRE(core_budget.decisions == 2);
}

TEST_CASE("conflict_sat: exact continuous clearance geometry & objective tie-breaking", "[conflict_sat]") {
    Board board = make_synthetic_board(3, 20000.0, 20000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();

    // 1. Same-layer parallel segments: width = 200 (r = 100 each), routed_clearance = 200 + 1 = 201 um.
    // Center-to-center threshold = 200 + 201 = 401 um.
    const CandidateRoute seg_a = make_fcu_route(0, {{2000.0, 5000.0}, {10000.0, 5000.0}});
    const CandidateRoute seg_too_close = make_fcu_route(1, {{2000.0, 5400.0}, {10000.0, 5400.0}});
    const CandidateRoute seg_clear = make_fcu_route(2, {{2000.0, 5402.0}, {10000.0, 5402.0}});
    CHECK(candidates_conflict(board, opt, 0, seg_a, 1, seg_too_close));
    CHECK_FALSE(candidates_conflict(board, opt, 0, seg_a, 1, seg_clear));
    CHECK(candidates_conflict(board, opt, 0, seg_a, 0, seg_clear));  // same net_id

    // 2. Different layers do not conflict (wires only).
    CandidateRoute seg_bcu = seg_too_close;
    seg_bcu.wires[0].layer = 1;
    CHECK_FALSE(candidates_conflict(board, opt, 0, seg_a, 1, seg_bcu));

    // 3. Single-point wire (degenerate dot) conflicts with overlapping segment.
    CandidateRoute dot_wire = make_fcu_route(3, {{5000.0, 5100.0}});
    CHECK(candidates_conflict(board, opt, 0, seg_a, 1, dot_wire));

    // 4. Via hole-to-hole & via hole-to-copper rules.
    // Via diameter = 600 (r = 300), drill = 300 (r = 150).
    // hole_to_hole_um with margin = 200 + 10 = 210 -> drill centers must be >= 300 + 210 = 510 um.
    // copper clearance for vias: 600 + 201 = 801 um.
    // Test high hole_to_hole_um = 900 to trigger hole-to-hole specifically!
    RouterOptions hole_opt = opt;
    hole_opt.hole_to_hole_um = 900.0;
    hole_opt.hole_clearance_um = 900.0;
    CandidateRoute via_a;
    via_a.vias.push_back(RoutedVia{0, {5000.0, 5000.0}});
    CandidateRoute via_b;
    via_b.vias.push_back(RoutedVia{0, {6000.0, 5000.0}});  // 1000 um < 300 + 910 = 1210 um
    CHECK(candidates_conflict(board, hole_opt, 0, via_a, 1, via_b));
    // Via hole-to-wire: distance from (5000,5000) to wire at y=5900 (r=100) is 800 < 150 + 910 = 1060 um!
    CandidateRoute wire_near_hole = make_fcu_route(4, {{2000.0, 5900.0}, {10000.0, 5900.0}});
    CHECK(candidates_conflict(board, hole_opt, 0, via_a, 1, wire_near_hole));
    CHECK(candidates_conflict(board, hole_opt, 1, wire_near_hole, 0, via_a));

    // 5. Exact optimization: minimize (vias, track_um), then canonical (net_id, candidate_id) tie-break!
    for (int ni = 0; ni < 2; ++ni) {
        add_smd_pad(board, ni, "T" + std::to_string(ni), "1", 0, {2000.0, 3000.0 + 4000.0 * ni});
        add_smd_pad(board, ni, "T" + std::to_string(ni), "2", 0, {12000.0, 3000.0 + 4000.0 * ni});
    }
    ConflictZone opt_zone;
    {
        // Two coupled nets: two equally optimal solutions with same vias (0) and same total track (20000 um),
        // differentiated ONLY by canonical (net_id, candidate_id) tie-breaking!
        ConflictZoneNet n0;
        n0.net_id = 0;
        // cand 5 (len 10000) vs cand 2 (len 10000): both legal, canonical tie-break MUST pick cand 2!
        n0.candidates.push_back(make_fcu_route(5, {{2000.0, 3000.0}, {12000.0, 3000.0}}));
        n0.candidates.push_back(make_fcu_route(2, {{2000.0, 3000.0}, {12000.0, 3000.0}}));
        // cand 1 has 2 vias (even if shorter length!) -> 0 vias MUST beat 2 vias!
        CandidateRoute with_vias = make_fcu_route(1, {{2000.0, 3000.0}, {12000.0, 3000.0}});
        with_vias.via_count = 2;
        with_vias.track_um = 5000;
        n0.candidates.push_back(std::move(with_vias));
        opt_zone.nets.push_back(std::move(n0));

        ConflictZoneNet n1;
        n1.net_id = 1;
        // Coupled with n0's cand 5 so it's a 2-net connected component exercising B&B tie-breaking!
        n1.candidates.push_back(make_fcu_route(7, {{2000.0, 3200.0}, {12000.0, 3200.0}}));  // conflicts with n0!
        n1.candidates.push_back(make_fcu_route(4, {{2000.0, 7000.0}, {12000.0, 7000.0}}));  // clean, len 10000
        n1.candidates.push_back(make_fcu_route(3, {{2000.0, 7000.0}, {12000.0, 7000.0}}));  // clean, len 10000 (wins tie!)
        opt_zone.nets.push_back(std::move(n1));
    }
    const ConflictSatResult opt_res = solve_conflict_zone(board, opt, opt_zone);
    REQUIRE(opt_res.status == ConflictSatStatus::Sat);
    REQUIRE(opt_res.report.proved_optimal);
    REQUIRE(opt_res.report.total_vias == 0);
    REQUIRE(opt_res.report.total_track_um == 20000);
    REQUIRE(opt_res.assignment == std::vector<std::pair<int, int>>({{0, 2}, {1, 3}}));
}

TEST_CASE("conflict_sat: edge cases, validation, 0-candidate net, and JSON telemetry", "[conflict_sat]") {
    Board board = make_synthetic_board(3, 20000.0, 20000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();

    CHECK(std::string(conflict_sat_status_name(ConflictSatStatus::Sat)) == "SAT");
    CHECK(std::string(conflict_sat_status_name(ConflictSatStatus::Unsat)) == "UNSAT");
    CHECK(std::string(conflict_sat_status_name(ConflictSatStatus::BudgetExceeded)) == "BUDGET_EXCEEDED");

    // 1. Empty conflict zone is trivially SAT.
    ConflictZone empty_zone;
    const ConflictSatResult empty_res = solve_conflict_zone(board, opt, empty_zone);
    REQUIRE(empty_res.status == ConflictSatStatus::Sat);
    REQUIRE(empty_res.report.total_nets == 0);
    REQUIRE(empty_res.report.proved_optimal);
    const UnsatCoreResult empty_core = extract_minimal_unsat_core(board, opt, empty_zone);
    REQUIRE(empty_core.status == ConflictSatStatus::Sat);
    REQUIRE(empty_core.proved_minimal);

    // 2. Net with 0 candidates produces a 1-net minimal UNSAT core, and MaxSAT routes the rest!
    ConflictZone zero_cand_zone;
    {
        ConflictZoneNet n0;
        n0.net_id = 0;
        n0.candidates.push_back(make_fcu_route(0, {{2000.0, 3000.0}, {10000.0, 3000.0}}));
        zero_cand_zone.nets.push_back(std::move(n0));

        ConflictZoneNet n1;
        n1.net_id = 1;  // 0 candidates!
        zero_cand_zone.nets.push_back(std::move(n1));
    }
    ConflictSatOptions partial_opt;
    partial_opt.allow_partial = true;
    partial_opt.extract_unsat_core = true;
    const ConflictSatResult zres = solve_conflict_zone(board, opt, zero_cand_zone, partial_opt);
    REQUIRE(zres.status == ConflictSatStatus::Unsat);
    REQUIRE(zres.minimal_unsat_core_net_ids == std::vector<int>({1}));
    REQUIRE(zres.report.routed_nets == 1);
    REQUIRE(zres.assignment == std::vector<std::pair<int, int>>({{0, 0}, {1, -1}}));

    // Check ConflictGraph::conflicts() bounds and same-net behavior.
    const ConflictGraph zgraph = build_conflict_graph(board, opt, zero_cand_zone);
    CHECK_FALSE(zgraph.conflicts(-1, 0, 0, 0));
    CHECK_FALSE(zgraph.conflicts(0, 5, 0, 0));
    CHECK_FALSE(zgraph.conflicts(0, 0, 0, 0));

    // 3. JSON serialization includes all required structured versioned telemetry fields.
    const std::string json = zres.report.to_json();
    CHECK_THAT(json, ContainsSubstring("\"schema_version\":\"conflict_sat.v1\""));
    CHECK_THAT(json, ContainsSubstring("\"status\":\"UNSAT\""));
    CHECK_THAT(json, ContainsSubstring("\"decisions\":"));
    CHECK_THAT(json, ContainsSubstring("\"conflicts\":"));
    CHECK_THAT(json, ContainsSubstring("\"learned_clauses\":"));
    CHECK_THAT(json, ContainsSubstring("\"minimal_unsat_core_net_ids\":[1]"));
    CHECK_THAT(json, ContainsSubstring("\"chosen_candidates\":[{\"net_id\":0"));
    CHECK_THAT(json, ContainsSubstring("\"objective_delta\":{"));
    CHECK_THAT(json, ContainsSubstring("\"certified\":false"));
    CHECK_THAT(json, ContainsSubstring("\"certification_violations\":0"));

    // 4. Validation guards in build_conflict_graph and certify_and_apply_conflict_solution.
    ConflictZone bad_range;
    bad_range.nets.push_back(ConflictZoneNet{99, {}});
    CHECK_THROWS_AS(build_conflict_graph(board, opt, bad_range), std::invalid_argument);
    RouteResult rr;
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, bad_range, zres, rr).committed);

    ConflictZone dup_net;
    dup_net.nets.push_back(ConflictZoneNet{0, {}});
    dup_net.nets.push_back(ConflictZoneNet{0, {}});
    CHECK_THROWS_AS(build_conflict_graph(board, opt, dup_net), std::invalid_argument);
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, dup_net, zres, rr).committed);

    ConflictZone too_many;
    Board big_board = make_synthetic_board(kMaxConflictZoneNets + 1);
    for (int i = 0; i <= kMaxConflictZoneNets; ++i) too_many.nets.push_back(ConflictZoneNet{i, {}});
    CHECK_THROWS_AS(build_conflict_graph(big_board, opt, too_many), std::invalid_argument);
    CHECK_FALSE(certify_and_apply_conflict_solution(big_board, opt, too_many, zres, rr).committed);

    // Reject empty/unrouted solution commit cleanly.
    ConflictSatResult no_choice;
    no_choice.status = ConflictSatStatus::Unsat;
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, zero_cand_zone, no_choice, rr).committed);

    // 5. Via-to-via copper clearance (without hole-to-hole triggering first) & ConflictGraph::conflicts().
    CandidateRoute va, vb_close, vb_clear;
    va.candidate_id = 0;
    va.vias.push_back(RoutedVia{0, {5000.0, 5000.0}});
    vb_close.candidate_id = 0;
    vb_close.vias.push_back(RoutedVia{0, {5700.0, 5000.0}});  // 700 um: hole ok (510), copper 100 < 201!
    vb_clear.candidate_id = 1;
    vb_clear.vias.push_back(RoutedVia{0, {5900.0, 5000.0}});  // 900 um: copper 300 >= 201!
    CHECK(candidates_conflict(board, opt, 0, va, 1, vb_close));
    CHECK_FALSE(candidates_conflict(board, opt, 0, va, 1, vb_clear));

    ConflictZone via_zone;
    via_zone.nets.push_back(ConflictZoneNet{0, {va}});
    via_zone.nets.push_back(ConflictZoneNet{1, {vb_close, vb_clear}});
    const ConflictGraph vgraph = build_conflict_graph(board, opt, via_zone);
    CHECK(vgraph.conflicts(0, 0, 1, 0));
    CHECK_FALSE(vgraph.conflicts(0, 0, 1, 1));

    // 6. Synthetic certification: candidate_id fallback (candidate_index = -1), out-of-range net_id, bad candidate_id.
    add_smd_pad(board, 0, "S0", "1", 0, {2000.0, 3000.0});
    add_smd_pad(board, 0, "S0", "2", 0, {10000.0, 3000.0});
    ConflictZone single_zone;
    single_zone.nets.push_back(ConflictZoneNet{0, {
        make_fcu_route(10, {{2000.0, 3000.0}, {6000.0, 4000.0}, {10000.0, 3000.0}}),  // longer (first)
        make_fcu_route(20, {{2000.0, 3000.0}, {10000.0, 3000.0}}),                    // shorter (second, wins!)
    }});
    const ConflictSatResult single_sol = solve_conflict_zone(board, opt, single_zone);
    REQUIRE(single_sol.status == ConflictSatStatus::Sat);
    REQUIRE(single_sol.assignment == std::vector<std::pair<int, int>>({{0, 20}}));

    // Fallback by candidate_id when candidate_index == -1 commits cleanly.
    ConflictSatResult synth_ok = single_sol;
    synth_ok.report.chosen_candidates[0].candidate_index = -1;
    RouteResult rr_synth;
    const auto cert_fallback = certify_and_apply_conflict_solution(board, opt, single_zone, synth_ok, rr_synth);
    REQUIRE(cert_fallback.committed);
    REQUIRE(verify_routes(board, rr_synth, opt).empty());

    // Reject invalid candidate_id when candidate_index == -1.
    ConflictSatResult synth_bad_cand = synth_ok;
    synth_bad_cand.report.chosen_candidates[0].candidate_id = 999;
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, single_zone, synth_bad_cand, rr_synth).committed);

    // Reject out-of-range net_id inside solution.report.chosen_candidates.
    ConflictSatResult synth_bad_net = synth_ok;
    synth_bad_net.report.chosen_candidates[0].net_id = 77;
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, single_zone, synth_bad_net, rr_synth).committed);

    // 7. JSON string escaping for control characters and quotes.
    ConflictSatReport esc_rep;
    esc_rep.schema_version = "v1\"\\\n\r\t";
    const std::string esc_json = esc_rep.to_json();
    CHECK_THAT(esc_json, ContainsSubstring("\\\"\\\\\\n\\r\\t"));
}

TEST_CASE("conflict_sat: weighted B&B via/track improvement, multi-component MaxSAT, and optimization budget",
          "[conflict_sat]") {
    Board board = make_synthetic_board(8, 30000.0, 30000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();

    // Part A: Coupled 4-net SAT zone where a greedy/first-branch choice uses extra vias/track,
    // while weighted B&B finds the globally minimum (vias, track_um) assignment!
    ConflictZone opt_zone;
    for (int i = 0; i < 4; ++i) {
        ConflictZoneNet zn;
        zn.net_id = i;
        // Two channels on F.Cu (y = 4000, 6000, 8000, 10000) with distinct costs:
        // Cand A (id 3, 2 vias, short): expensive vias
        CandidateRoute c_via = make_fcu_route(3, {{2000.0, 4000.0 + 1500.0 * i}, {10000.0, 4000.0 + 1500.0 * i}});
        c_via.via_count = 2;
        c_via.track_um = 8000;
        // Cand B (id 0, 0 vias, long): clean lane
        CandidateRoute c_long = make_fcu_route(0, {{2000.0, 4000.0 + 1500.0 * i}, {12000.0, 4000.0 + 1500.0 * i}});
        c_long.via_count = 0;
        c_long.track_um = 12000;
        // Cand C (id 1, 0 vias, medium): conflicts with next net's Cand D on shared y=20000
        CandidateRoute c_mid = make_fcu_route(1, {{2000.0, 20000.0}, {10000.0, 20000.0}});
        c_mid.via_count = 0;
        c_mid.track_um = 9000;
        // Cand D (id 2, 1 via, short): conflicts with Cand C at y=20000
        CandidateRoute c_one_via = make_fcu_route(2, {{2000.0, 20000.0}, {10000.0, 20000.0}});
        c_one_via.via_count = 1;
        c_one_via.track_um = 8500;
        zn.candidates = {c_via, c_long, c_mid, c_one_via};
        opt_zone.nets.push_back(std::move(zn));
    }

    // Optimal: 1 net takes c_mid (id 1, 0 vias, 9000 um) and the other 3 take c_long (id 0, 0 vias, 12000 um)
    // -> total_vias = 0, total_track_um = 9000 + 3*12000 = 45000 um.
    // Canonical (net_id, candidate_id) lexicographical tie-break prefers candidate_id 0 for nets 0..2 and 1 for net 3!
    const ConflictSatResult best = solve_conflict_zone(board, opt, opt_zone);
    REQUIRE(best.status == ConflictSatStatus::Sat);
    REQUIRE(best.report.proved_optimal);
    REQUIRE(best.report.total_vias == 0);
    REQUIRE(best.report.total_track_um == 45000);
    REQUIRE(best.assignment == std::vector<std::pair<int, int>>({{0, 0}, {1, 0}, {2, 0}, {3, 1}}));

    // Tight budget right after SAT is found stops B&B optimization gracefully with proved_optimal == false.
    ConflictSatOptions sat_only_opt;
    sat_only_opt.optimize_objective = false;
    const ConflictSatResult sat_only = solve_conflict_zone(board, opt, opt_zone, sat_only_opt);
    REQUIRE(sat_only.status == ConflictSatStatus::Sat);
    ConflictSatOptions opt_tight;
    opt_tight.max_decisions = sat_only.report.decisions + 1;
    opt_tight.optimize_objective = true;
    const ConflictSatResult best_tight = solve_conflict_zone(board, opt, opt_zone, opt_tight);
    REQUIRE(best_tight.status == ConflictSatStatus::Sat);
    REQUIRE_FALSE(best_tight.report.proved_optimal);
    REQUIRE(best_tight.report.decisions == opt_tight.max_decisions);

    // Part B: Multi-component UNSAT zone:
    //   Component 1 (nets 0, 1, 2): 3-net pigeonhole UNSAT core (competing for 2 channels)
    //   Component 2 (nets 3, 4): coupled 2-net SAT component (different candidate counts -> exercises
    //                            seed_greedy_partial ordering & core_local all_in=false!)
    //   Component 3 (net 5): single-net component where cand 1 beats cand 0!
    ConflictZone mc_zone;
    for (int i = 0; i < 3; ++i) {
        ConflictZoneNet zn;
        zn.net_id = i;
        zn.candidates.push_back(make_fcu_route(0, {{2000.0, 2000.0}, {10000.0, 2000.0}}));
        zn.candidates.push_back(make_fcu_route(1, {{2000.0, 3000.0}, {10000.0, 3000.0}}));
        mc_zone.nets.push_back(std::move(zn));
    }
    {
        ConflictZoneNet n3;
        n3.net_id = 3;
        n3.candidates.push_back(make_fcu_route(0, {{2000.0, 8000.0}, {10000.0, 8000.0}}));
        mc_zone.nets.push_back(std::move(n3));

        ConflictZoneNet n4;
        n4.net_id = 4;
        n4.candidates.push_back(make_fcu_route(0, {{2000.0, 8000.0}, {10000.0, 8000.0}}));  // conflicts with n3!
        n4.candidates.push_back(make_fcu_route(1, {{2000.0, 9500.0}, {10000.0, 9500.0}}));  // clean!
        mc_zone.nets.push_back(std::move(n4));

        ConflictZoneNet n5;
        n5.net_id = 5;
        n5.candidates.push_back(make_fcu_route(0, {{2000.0, 14000.0}, {14000.0, 14000.0}}));  // longer
        n5.candidates.push_back(make_fcu_route(1, {{2000.0, 14000.0}, {10000.0, 14000.0}}));  // shorter (wins!)
        mc_zone.nets.push_back(std::move(n5));
    }

    ConflictSatOptions mc_opt;
    mc_opt.allow_partial = true;
    mc_opt.extract_unsat_core = true;
    const ConflictSatResult mc_res = solve_conflict_zone(board, opt, mc_zone, mc_opt);
    REQUIRE(mc_res.status == ConflictSatStatus::Unsat);
    REQUIRE(mc_res.minimal_unsat_core_net_ids == std::vector<int>({0, 1, 2}));
    REQUIRE(mc_res.report.routed_nets == 5);  // 2 from comp1 + 2 from comp2 + 1 from comp3!
    REQUIRE(mc_res.report.proved_optimal);
    REQUIRE(mc_res.assignment[5] == std::pair<int, int>{5, 1});

    // Tight budget on MaxSAT partial search hits dfs_partial budget cleanly.
    // Give enough budget for initial CDCL UNSAT proof (e.g. 2) on a larger coupled UNSAT component
    // so dfs_partial hits max_decisions mid-search!
    ConflictZone big_php;
    for (int i = 0; i < 6; ++i) {
        ConflictZoneNet zn;
        zn.net_id = i;
        for (int ch = 0; ch < 5; ++ch) {
            const double yc = 3000.0 + 1500.0 * static_cast<double>(ch);
            zn.candidates.push_back(make_fcu_route(ch, {{2000.0, yc}, {10000.0, yc}}));
        }
        big_php.nets.push_back(std::move(zn));
    }
    const ConflictSatResult php_unsat = solve_conflict_zone(board, opt, big_php);
    REQUIRE(php_unsat.status == ConflictSatStatus::Unsat);
    // Now set max_decisions right above the initial UNSAT proof + 1 so MaxSAT B&B hits budget!
    ConflictSatOptions php_partial_tight;
    php_partial_tight.allow_partial = true;
    php_partial_tight.extract_unsat_core = false;
    php_partial_tight.max_decisions = php_unsat.report.decisions + 2;
    const ConflictSatResult php_partial = solve_conflict_zone(board, opt, big_php, php_partial_tight);
    REQUIRE(php_partial.status == ConflictSatStatus::Unsat);
    REQUIRE(php_partial.report.partial_solution);
    REQUIRE_FALSE(php_partial.report.proved_optimal);
    REQUIRE(php_partial.report.routed_nets >= 1);

    // Also test deletion minimization hitting budget mid-minimization!
    const UnsatCoreResult core_mid_budget =
        extract_minimal_unsat_core(board, opt, big_php, php_unsat.report.decisions);
    REQUIRE(core_mid_budget.status == ConflictSatStatus::Unsat);
    REQUIRE_FALSE(core_mid_budget.core_net_ids.empty());
}

TEST_CASE("conflict_sat: certification rejects disconnected copper and accepts fixed-copper continuity",
          "[conflict_sat]") {
    Board board = make_synthetic_board(2, 20000.0, 16000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();
    add_smd_pad(board, 0, "J1", "1", 0, {2000.0, 4000.0});
    add_smd_pad(board, 0, "J2", "1", 0, {14000.0, 4000.0});

    // 1. Empty CandidateRoute for a 2-pad net passes clearance verify_routes() trivially,
    //    but certification MUST reject it as disconnected copper and roll back cleanly!
    ConflictZone empty_cand_zone;
    {
        ConflictZoneNet n0;
        n0.net_id = 0;
        CandidateRoute empty_route;
        empty_route.candidate_id = 0;
        n0.candidates.push_back(std::move(empty_route));
        empty_cand_zone.nets.push_back(std::move(n0));
    }
    const ConflictSatResult empty_sol = solve_conflict_zone(board, opt, empty_cand_zone);
    REQUIRE(empty_sol.status == ConflictSatStatus::Sat);
    RouteResult rr;
    const auto cert_empty = certify_and_apply_conflict_solution(board, opt, empty_cand_zone, empty_sol, rr);
    REQUIRE_FALSE(cert_empty.committed);
    REQUIRE_FALSE(cert_empty.report.certified);
    REQUIRE(cert_empty.violations.size() == 1);
    REQUIRE_THAT(cert_empty.violations[0].what, ContainsSubstring("disconnected copper"));
    REQUIRE(rr.nets.empty());  // rolled back untouched

    // 2. Broken/gapped wire that stops short of the second pad must also be rejected!
    ConflictZone gapped_zone;
    {
        ConflictZoneNet n0;
        n0.net_id = 0;
        n0.candidates.push_back(make_fcu_route(0, {{2000.0, 4000.0}, {8000.0, 4000.0}}));
        gapped_zone.nets.push_back(std::move(n0));
    }
    const ConflictSatResult gapped_sol = solve_conflict_zone(board, opt, gapped_zone);
    REQUIRE(gapped_sol.status == ConflictSatStatus::Sat);
    const auto cert_gap = certify_and_apply_conflict_solution(board, opt, gapped_zone, gapped_sol, rr);
    REQUIRE_FALSE(cert_gap.committed);
    REQUIRE(cert_gap.violations.size() == 1);
    REQUIRE_THAT(cert_gap.violations[0].what, ContainsSubstring("disconnected copper"));

    // 3. Retained fixed copper (incremental wire + via) bridging the remaining half makes it legal!
    board.fixed_wires.push_back(FixedWire{0, 1, 200.0, {{8000.0, 4000.0}, {14000.0, 4000.0}}});
    board.fixed_vias.push_back(FixedVia{0, 0, {8000.0, 4000.0}});
    board.fixed_vias.push_back(FixedVia{0, 0, {14000.0, 4000.0}});
    // Remove fixed_via on pad0's other pad: put pad2 as B.Cu or bridge via at (13000, 4000) + F.Cu stub!
    board.fixed_vias.pop_back();
    board.fixed_wires.back().pts = {{8000.0, 4000.0}, {13000.0, 4000.0}};
    board.fixed_vias.push_back(FixedVia{0, 0, {13000.0, 4000.0}});
    board.fixed_wires.push_back(FixedWire{0, 0, 200.0, {{13000.0, 4000.0}, {14000.0, 4000.0}}});

    const auto cert_fixed = certify_and_apply_conflict_solution(board, opt, gapped_zone, gapped_sol, rr);
    REQUIRE(cert_fixed.committed);
    REQUIRE(cert_fixed.violations.empty());
    REQUIRE(cert_fixed.report.certified);
    REQUIRE(verify_routes(board, rr, opt).empty());
    REQUIRE(krtest::copper_connected(board, rr, 0, /*existing=*/true));
}

TEST_CASE("conflict_sat: budget-exhausted minimization does not publish unproven core as minimal",
          "[conflict_sat]") {
    // Copilot review counterexample:
    //   Nets 1, 2, 3 form a 3-net/2-channel pigeonhole UNSAT core (channels y=4000, y=6000).
    //   Net 0 is a redundant singleton whose sole candidate conflicts ONLY with net 1's channel 0
    //   (via a short stub at x=3000, y=4000 where only net 1 passes).
    //   At max_decisions = 0:
    //     +act_0 -> forces x_{0,0} -> forbids x_{1,ch0} -> forces x_{1,ch1} -> forbids x_{2,ch1} & x_{3,ch1}
    //     -> forces x_{2,ch0} -> forbids x_{3,ch0} -> UNSAT at 0 decisions with 4-net initial core {0,1,2,3}!
    //   Deletion minimization then tries dropping net 0 (leaving {1,2,3}, which needs >= 1 decision) and
    //   hits max_decisions = 0 -> MUST NOT publish the 4-net unproven core as minimal!
    Board board = make_synthetic_board(4, 24000.0, 16000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();

    ConflictZone zone;
    {
        // Net 0: sole candidate only touches x in [2000, 3500] at y = 4000 (hits ONLY net 1's ch0).
        ConflictZoneNet n0;
        n0.net_id = 0;
        n0.candidates.push_back(make_fcu_route(0, {{2000.0, 4000.0}, {3500.0, 4000.0}}));
        zone.nets.push_back(std::move(n0));

        // Net 1: ch0 passes through [2500, 18000] at y=4000 (conflicts with net 0 AND shared [8000,18000]).
        ConflictZoneNet n1;
        n1.net_id = 1;
        n1.candidates.push_back(make_fcu_route(0, {{2500.0, 4000.0}, {18000.0, 4000.0}}));
        n1.candidates.push_back(make_fcu_route(1, {{8000.0, 6000.0}, {18000.0, 6000.0}}));
        zone.nets.push_back(std::move(n1));

        // Nets 2 & 3: ch0 and ch1 only occupy shared [8000, 18000] (disjoint from net 0!).
        for (int ni = 2; ni <= 3; ++ni) {
            ConflictZoneNet zn;
            zn.net_id = ni;
            zn.candidates.push_back(make_fcu_route(0, {{8000.0, 4000.0}, {18000.0, 4000.0}}));
            zn.candidates.push_back(make_fcu_route(1, {{8000.0, 6000.0}, {18000.0, 6000.0}}));
            zone.nets.push_back(std::move(zn));
        }
    }

    // 1. At max_decisions = 0: UNSAT is proved with 0 decisions, but minimization cannot finish!
    ConflictSatOptions zero_budget;
    zero_budget.max_decisions = 0;
    zero_budget.extract_unsat_core = true;
    const ConflictSatResult res0 = solve_conflict_zone(board, opt, zone, zero_budget);
    REQUIRE(res0.status == ConflictSatStatus::Unsat);
    REQUIRE(res0.report.decisions == 0);
    REQUIRE_FALSE(res0.report.minimal_unsat_core_proved);
    REQUIRE(res0.minimal_unsat_core_net_ids.empty());
    REQUIRE(res0.report.minimal_unsat_core_net_ids.empty());
    CHECK_THAT(res0.report.to_json(), ContainsSubstring("\"minimal_unsat_core_proved\":false"));
    CHECK_THAT(res0.report.to_json(), ContainsSubstring("\"minimal_unsat_core_net_ids\":[]"));

    // 2. With sufficient budget: minimization drops redundant singleton net 0 and proves {1, 2, 3} minimal!
    ConflictSatOptions full_budget;
    full_budget.max_decisions = 1000;
    full_budget.extract_unsat_core = true;
    const ConflictSatResult res_full = solve_conflict_zone(board, opt, zone, full_budget);
    REQUIRE(res_full.status == ConflictSatStatus::Unsat);
    REQUIRE(res_full.report.minimal_unsat_core_proved);
    REQUIRE(res_full.minimal_unsat_core_net_ids == std::vector<int>({1, 2, 3}));
    CHECK_THAT(res_full.report.to_json(), ContainsSubstring("\"minimal_unsat_core_proved\":true"));
}

TEST_CASE("conflict_sat: incomplete candidate filtering, candidate ID validation, and Sinz AMO bounds",
          "[conflict_sat]") {
    Board board = make_synthetic_board(3, 30000.0, 24000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();
    add_smd_pad(board, 0, "U1", "1", 0, {2000.0, 4000.0});
    add_smd_pad(board, 0, "U2", "1", 0, {14000.0, 4000.0});

    // 1. Explicitly incomplete candidate (connections_routed = 0 on a 2-pad net) is excluded
    //    even when cheaper than the complete candidate!
    ConflictZone incomp_zone;
    {
        ConflictZoneNet n0;
        n0.net_id = 0;
        CandidateRoute cheap_incomplete = make_fcu_route(0, {{2000.0, 4000.0}, {4000.0, 4000.0}});
        cheap_incomplete.connections_routed = 0;
        cheap_incomplete.via_count = 0;
        cheap_incomplete.track_um = 2000;
        CandidateRoute complete = make_bcu_detour(
            1, {2000.0, 4000.0}, {4000.0, 4000.0}, {}, {12000.0, 4000.0}, {14000.0, 4000.0});
        complete.connections_routed = 1;
        n0.candidates = {cheap_incomplete, complete};
        incomp_zone.nets.push_back(std::move(n0));
    }
    const ConflictSatResult comp_res = solve_conflict_zone(board, opt, incomp_zone);
    REQUIRE(comp_res.status == ConflictSatStatus::Sat);
    REQUIRE(comp_res.assignment == std::vector<std::pair<int, int>>({{0, 1}}));

    // When ONLY an explicitly incomplete candidate exists, the net has no feasible complete route -> UNSAT!
    ConflictZone only_incomp = incomp_zone;
    only_incomp.nets[0].candidates.pop_back();
    const ConflictSatResult incomp_unsat = solve_conflict_zone(board, opt, only_incomp);
    REQUIRE(incomp_unsat.status == ConflictSatStatus::Unsat);
    REQUIRE(incomp_unsat.minimal_unsat_core_net_ids == std::vector<int>({0}));

    // Synthetic certification referencing an explicitly incomplete candidate is rejected.
    ConflictSatResult synth_incomp = comp_res;
    synth_incomp.report.chosen_candidates[0].candidate_id = 0;
    synth_incomp.report.chosen_candidates[0].candidate_index = 0;
    RouteResult rr;
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, incomp_zone, synth_incomp, rr).committed);

    // 2. Reserved candidate_id == -1 and duplicate candidate_ids are rejected!
    ConflictZone neg_id_zone;
    neg_id_zone.nets.push_back(ConflictZoneNet{0, {make_fcu_route(-1, {{2000.0, 4000.0}, {14000.0, 4000.0}})}});
    CHECK_THROWS_AS(build_conflict_graph(board, opt, neg_id_zone), std::invalid_argument);
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, neg_id_zone, comp_res, rr).committed);

    ConflictZone dup_id_zone;
    dup_id_zone.nets.push_back(ConflictZoneNet{0, {
        make_fcu_route(5, {{2000.0, 4000.0}, {14000.0, 4000.0}}),
        make_fcu_route(5, {{2000.0, 4000.0}, {8000.0, 5000.0}, {14000.0, 4000.0}}),
    }});
    CHECK_THROWS_AS(build_conflict_graph(board, opt, dup_id_zone), std::invalid_argument);
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, dup_id_zone, comp_res, rr).committed);

    // Unique equal-cost candidates remain input-permutation invariant when reversed!
    ConflictZone eq_a, eq_b;
    CandidateRoute r10 = make_fcu_route(10, {{2000.0, 4000.0}, {8000.0, 5000.0}, {14000.0, 4000.0}});
    CandidateRoute r20 = make_fcu_route(20, {{2000.0, 4000.0}, {8000.0, 3000.0}, {14000.0, 4000.0}});
    eq_a.nets.push_back(ConflictZoneNet{0, {r10, r20}});
    eq_b.nets.push_back(ConflictZoneNet{0, {r20, r10}});
    const ConflictSatResult eq_res_a = solve_conflict_zone(board, opt, eq_a);
    const ConflictSatResult eq_res_b = solve_conflict_zone(board, opt, eq_b);
    REQUIRE(eq_res_a.assignment == std::vector<std::pair<int, int>>({{0, 10}}));
    REQUIRE(eq_res_b.assignment == std::vector<std::pair<int, int>>({{0, 10}}));

    // 3. Linear-size Sinz sequential counter AMO (k > 4, here k = 12) + kMaxCandidatesPerNet cap!
    ConflictZone sinz_zone;
    for (int ni = 0; ni < 2; ++ni) {
        ConflictZoneNet zn;
        zn.net_id = ni;
        for (int k = 0; k < 12; ++k) {
            const double y = 4000.0 + 1000.0 * static_cast<double>(k);
            CandidateRoute c = make_fcu_route(k, {{2000.0, y}, {14000.0, y}});
            c.track_um = 12000 + 100 * k;
            zn.candidates.push_back(std::move(c));
        }
        sinz_zone.nets.push_back(std::move(zn));
    }
    const ConflictSatResult sinz_res = solve_conflict_zone(board, opt, sinz_zone);
    REQUIRE(sinz_res.status == ConflictSatStatus::Sat);
    REQUIRE(sinz_res.report.routed_nets == 2);
    REQUIRE(sinz_res.report.proved_optimal);
    // Net 0 takes cand 0 (12000) and net 1 takes cand 1 (12100) since cand 0 conflicts across nets!
    REQUIRE(sinz_res.assignment == std::vector<std::pair<int, int>>({{0, 0}, {1, 1}}));

    // Exceeding kMaxCandidatesPerNet throws before solver construction!
    ConflictZone over_cap;
    ConflictZoneNet big_net;
    big_net.net_id = 0;
    for (int k = 0; k <= kMaxCandidatesPerNet; ++k) {
        big_net.candidates.push_back(make_fcu_route(k, {{2000.0, 4000.0}, {14000.0, 4000.0}}));
    }
    over_cap.nets.push_back(std::move(big_net));
    CHECK_THROWS_AS(build_conflict_graph(board, opt, over_cap), std::invalid_argument);
    CHECK_FALSE(certify_and_apply_conflict_solution(board, opt, over_cap, comp_res, rr).committed);
}

TEST_CASE("conflict_sat: claimable solder-mask aperture conflicts match verify_routes", "[conflict_sat]") {
    Board board = make_synthetic_board(2, 24000.0, 20000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();
    add_smd_pad(board, 0, "M0", "1", 0, {2000.0, 6000.0});
    add_smd_pad(board, 0, "M0", "2", 0, {20000.0, 6000.0});
    add_smd_pad(board, 1, "M1", "1", 0, {2000.0, 10000.0});
    add_smd_pad(board, 1, "M1", "2", 0, {20000.0, 10000.0});

    // Wide claimable solder-mask aperture on F.Cu spanning y in [5800, 10200], x in [9000, 13000].
    // Net 0 at y=6000 and Net 1 at y=10000 are 4000 um apart (way beyond copper clearance!),
    // yet BOTH touch this single claimable mask aperture -> verify_routes() rejects both claiming it!
    Keepout mask_ko;
    mask_ko.kind = Keepout::Kind::Mask;
    mask_ko.layer = 0;
    mask_ko.shape = Shape::rect(9000.0, 5800.0, 13000.0, 10200.0);
    mask_ko.clearance = 50.0;
    mask_ko.via_clearance = 100.0;
    mask_ko.claimable = true;
    mask_ko.name = "claimable_logo";
    board.keepouts.push_back(mask_ko);

    const CandidateRoute n0_through = make_fcu_route(0, {{2000.0, 6000.0}, {20000.0, 6000.0}});
    const CandidateRoute n1_through = make_fcu_route(0, {{2000.0, 10000.0}, {20000.0, 10000.0}});
    const CandidateRoute n1_detour = make_fcu_route(
        1, {{2000.0, 10000.0}, {7000.0, 10000.0}, {7000.0, 13000.0}, {15000.0, 13000.0}, {15000.0, 10000.0}, {20000.0, 10000.0}});

    // Exact pairwise test detects shared claimable mask conflict even at 4000 um separation!
    CHECK(candidates_conflict(board, opt, 0, n0_through, 1, n1_through));
    CHECK_FALSE(candidates_conflict(board, opt, 0, n0_through, 1, n1_detour));

    ConflictZone zone;
    zone.nets.push_back(ConflictZoneNet{0, {n0_through}});
    zone.nets.push_back(ConflictZoneNet{1, {n1_through, n1_detour}});

    const ConflictSatResult sol = solve_conflict_zone(board, opt, zone);
    REQUIRE(sol.status == ConflictSatStatus::Sat);
    REQUIRE(sol.assignment == std::vector<std::pair<int, int>>({{0, 0}, {1, 1}}));

    RouteResult rr;
    const auto cert = certify_and_apply_conflict_solution(board, opt, zone, sol, rr);
    REQUIRE(cert.committed);
    REQUIRE(cert.violations.empty());
    REQUIRE(verify_routes(board, rr, opt).empty());
    CHECK(krtest::copper_connected(board, rr, 0));
    CHECK(krtest::copper_connected(board, rr, 1));
}

TEST_CASE("conflict_sat: certification guards for zone coverage, regressions, stale index, and existing copper diagnostics",
          "[conflict_sat]") {
    Board board = make_synthetic_board(3, 24000.0, 20000.0, 200.0, 200.0);
    const RouterOptions opt = test_router_options();
    add_smd_pad(board, 0, "C0", "1", 0, {2000.0, 4000.0});
    add_smd_pad(board, 0, "C0", "2", 0, {14000.0, 4000.0});
    add_smd_pad(board, 1, "C1", "1", 0, {2000.0, 8000.0});
    add_smd_pad(board, 1, "C1", "2", 0, {8000.0, 8000.0});
    add_smd_pad(board, 1, "C1", "3", 0, {14000.0, 8000.0});
    add_smd_pad(board, 2, "C2", "1", 0, {2000.0, 14000.0});
    add_smd_pad(board, 2, "C2", "2", 0, {14000.0, 14000.0});

    ConflictZone zone;
    zone.nets.push_back(ConflictZoneNet{0, {
        make_fcu_route(10, {{2000.0, 4000.0}, {14000.0, 4000.0}}),
        make_fcu_route(20, {{2000.0, 4000.0}, {8000.0, 5200.0}, {14000.0, 4000.0}}),
    }});
    zone.nets.push_back(ConflictZoneNet{1, {
        make_fcu_route(30, {{2000.0, 8000.0}, {14000.0, 8000.0}}),
    }});

    const ConflictSatResult full_sol = solve_conflict_zone(board, opt, zone);
    REQUIRE(full_sol.status == ConflictSatStatus::Sat);
    REQUIRE(full_sol.assignment == std::vector<std::pair<int, int>>({{0, 10}, {1, 30}}));

    // 1. Out-of-zone net_id in solution (net 2 is not in zone) is rejected cleanly!
    ConflictSatResult out_of_zone = full_sol;
    out_of_zone.report.chosen_candidates.push_back(ChosenCandidate{2, 0, 0, 0, 12000});
    RouteResult rr_clean;
    const auto rej_ooz = certify_and_apply_conflict_solution(board, opt, zone, out_of_zone, rr_clean);
    REQUIRE_FALSE(rej_ooz.committed);
    REQUIRE_THAT(rej_ooz.reject_reason, ContainsSubstring("outside ConflictZone"));
    REQUIRE(rr_clean.nets.empty());

    // 2. Partial coverage with SAT status is rejected when allow_partial_commit == false!
    ConflictSatResult stale_partial = full_sol;
    stale_partial.report.chosen_candidates.pop_back();  // drops net 1, status still SAT
    const auto rej_cov = certify_and_apply_conflict_solution(
        board, opt, zone, stale_partial, rr_clean, /*allow_partial_commit=*/false);
    REQUIRE_FALSE(rej_cov.committed);
    REQUIRE_THAT(rej_cov.reject_reason, ContainsSubstring("incomplete zone coverage"));

    // 3. Negative routed_nets_delta (partial replacement routing fewer zone nets than incumbent) is rejected!
    RouteResult incumbent;
    const auto init_cert = certify_and_apply_conflict_solution(board, opt, zone, full_sol, incumbent);
    REQUIRE(init_cert.committed);
    REQUIRE(incumbent.nets_complete == 2);
    const auto rej_reg = certify_and_apply_conflict_solution(
        board, opt, zone, stale_partial, incumbent, /*allow_partial_commit=*/true);
    REQUIRE_FALSE(rej_reg.committed);
    REQUIRE(rej_reg.objective_delta.routed_nets_delta == -1);
    REQUIRE_THAT(rej_reg.reject_reason, ContainsSubstring("regresses routed zone nets"));
    REQUIRE(incumbent.nets_complete == 2);  // incumbent preserved untouched!

    // 4. Stale candidate_index after candidate reordering matches by unique candidate_id!
    ConflictZone reordered = zone;
    std::reverse(reordered.nets[0].candidates.begin(), reordered.nets[0].candidates.end());
    // Now reordered.nets[0].candidates[0] is id=20 (bent), while full_sol chose id=10 at old index 0!
    RouteResult rr_reordered;
    const auto cert_reordered = certify_and_apply_conflict_solution(board, opt, reordered, full_sol, rr_reordered);
    REQUIRE(cert_reordered.committed);
    // Must commit straight wire (id=10, 2 points), NOT the bent wire (id=20, 3 points)!
    REQUIRE(rr_reordered.nets[0].wires.size() == 1);
    REQUIRE(rr_reordered.nets[0].wires[0].pts.size() == 2);

    // 5. Preserving connections_existing & refreshing explain/issues on partial commit!
    RouteResult inc_existing;
    inc_existing.nets.resize(3);
    // Net 0 starts unrouted with stale explain & issues (will be routed -> diagnostics cleared).
    inc_existing.nets[0].connections = 1;
    inc_existing.nets[0].connections_routed = 0;
    inc_existing.nets[0].issues = {"old failure"};
    inc_existing.nets[0].explain.push_back(UnroutedExplain{"C0-2", "old", "blocked by other nets", {}, 0, 0, 0.0, 0, 0.0, {}, {}});
    // Net 1 has 2 required connections, 1 already made by existing copper (will be omitted -> must keep 1!).
    inc_existing.nets[1].connections = 2;
    inc_existing.nets[1].connections_existing = 1;
    inc_existing.nets[1].connections_routed = 1;
    inc_existing.nets[1].explain.push_back(UnroutedExplain{"C1-3", "old", "blocked by other nets", {}, 0, 0, 0.0, 0, 0.0, {}, {}});

    const auto cert_ex = certify_and_apply_conflict_solution(
        board, opt, zone, stale_partial, inc_existing, /*allow_partial_commit=*/true);
    REQUIRE(cert_ex.committed);
    REQUIRE(cert_ex.objective_delta.routed_nets_delta == 1);  // net 0 became complete, net 1 stayed partial
    // Net 0: complete, stale explain & issues cleared.
    CHECK(inc_existing.nets[0].complete());
    CHECK(inc_existing.nets[0].issues.empty());
    CHECK(inc_existing.nets[0].explain.empty());
    // Net 1: omitted, retains connections_existing == 1, clears stale explain, records issues reason!
    CHECK(inc_existing.nets[1].connections_routed == 1);
    CHECK(inc_existing.nets[1].explain.empty());
    CHECK_FALSE(inc_existing.nets[1].issues.empty());
}

TEST_CASE("conflict_sat: certification rejects 1-point wires, invalid vias, wrong via spans, bad counts, and SES gaps",
          "[conflict_sat]") {
    const RouterOptions opt = test_router_options();

    // 1. One-point wire (dropped by ses_writer.cpp:70) must NOT count as connecting copper!
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        // Two radius-250 um pads 700 um apart: midpoint at x=5350 is 350 um from each pad center,
        // so a width-200 (r=100) dot would touch both pads (250 + 100 = 350), yet write_ses drops it!
        add_smd_pad(board, 0, "D1", "1", 0, {5000.0, 5000.0}, 250.0);
        add_smd_pad(board, 0, "D2", "1", 0, {5700.0, 5000.0}, 250.0);
        ConflictZone dot_zone;
        dot_zone.nets.push_back(ConflictZoneNet{0, {make_fcu_route(0, {{5350.0, 5000.0}})}});
        const ConflictSatResult sol = solve_conflict_zone(board, opt, dot_zone);
        REQUIRE(sol.status == ConflictSatStatus::Sat);
        RouteResult rr;
        const auto cert = certify_and_apply_conflict_solution(board, opt, dot_zone, sol, rr);
        REQUIRE_FALSE(cert.committed);
        REQUIRE(cert.violations.size() == 1);
        REQUIRE_THAT(cert.violations[0].what, ContainsSubstring("disconnected copper"));
        REQUIRE(rr.nets.empty());
    }

    // 2. Invalid candidate via padstacks (padstack == -1 and out-of-range) are rejected!
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        add_smd_pad(board, 0, "V1", "1", 0, {2000.0, 5000.0});
        add_smd_pad(board, 0, "V2", "1", 1, {10000.0, 5000.0});
        auto make_bad_via_zone = [&](int bad_ps) {
            ConflictZone z;
            CandidateRoute c;
            c.candidate_id = 0;
            c.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 5000.0}, {6000.0, 5000.0}}});
            c.wires.push_back(RoutedWire{1, 200.0, {{6000.0, 5000.0}, {10000.0, 5000.0}}});
            c.vias.push_back(RoutedVia{bad_ps, {6000.0, 5000.0}});
            z.nets.push_back(ConflictZoneNet{0, {std::move(c)}});
            return z;
        };
        for (const int bad_ps : {-1, 99}) {
            const ConflictZone z = make_bad_via_zone(bad_ps);
            const ConflictSatResult sol = solve_conflict_zone(board, opt, z);
            REQUIRE(sol.status == ConflictSatStatus::Sat);
            RouteResult rr;
            const auto cert = certify_and_apply_conflict_solution(board, opt, z, sol, rr);
            REQUIRE_FALSE(cert.committed);
            REQUIRE_THAT(cert.reject_reason, ContainsSubstring("invalid via padstack"));
            REQUIRE(rr.nets.empty());
        }
    }

    // 3. 4-layer board: blind via spanning layers 0..1 must NOT join layer 0 to layer 3!
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        board.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
        board.vias.clear();
        // Padstack 0: blind via spanning layers 0..1 only.
        ViaPadstack blind{"Via[0-1]_400:200_um", 400.0, 200.0, 0, 1};
        blind.kind = ViaKind::Blind;
        blind.layer_from = 0;
        blind.layer_to = 1;
        board.vias.push_back(blind);
        // Padstack 1: through via spanning layers 0..3.
        ViaPadstack thru{"Via[0-3]_600:300_um", 600.0, 300.0, 0, 3};
        thru.kind = ViaKind::Through;
        thru.layer_from = 0;
        thru.layer_to = 3;
        board.vias.push_back(thru);
        board.nets[0].via = 1;

        add_smd_pad(board, 0, "L0", "1", 0, {2000.0, 5000.0});
        add_smd_pad(board, 0, "L3", "1", 3, {10000.0, 5000.0});

        // 3a. Routed blind via (0..1) cannot connect layer-0 wire to layer-3 wire!
        ConflictZone blind_zone;
        {
            CandidateRoute c;
            c.candidate_id = 0;
            c.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 5000.0}, {6000.0, 5000.0}}});
            c.wires.push_back(RoutedWire{3, 200.0, {{6000.0, 5000.0}, {10000.0, 5000.0}}});
            c.vias.push_back(RoutedVia{0, {6000.0, 5000.0}});
            blind_zone.nets.push_back(ConflictZoneNet{0, {std::move(c)}});
        }
        const ConflictSatResult blind_sol = solve_conflict_zone(board, opt, blind_zone);
        RouteResult rr;
        const auto cert_blind = certify_and_apply_conflict_solution(board, opt, blind_zone, blind_sol, rr);
        REQUIRE_FALSE(cert_blind.committed);
        REQUIRE_THAT(cert_blind.violations[0].what, ContainsSubstring("disconnected copper"));

        // 3b. Fixed blind via (0..1) also cannot bridge layer-0 to layer-3!
        board.fixed_vias.push_back(FixedVia{0, 0, {6000.0, 5000.0}});
        ConflictZone fixed_blind_zone;
        {
            CandidateRoute c;
            c.candidate_id = 0;
            c.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 5000.0}, {6000.0, 5000.0}}});
            c.wires.push_back(RoutedWire{3, 200.0, {{6000.0, 5000.0}, {10000.0, 5000.0}}});
            fixed_blind_zone.nets.push_back(ConflictZoneNet{0, {std::move(c)}});
        }
        const ConflictSatResult fb_sol = solve_conflict_zone(board, opt, fixed_blind_zone);
        const auto cert_fb = certify_and_apply_conflict_solution(board, opt, fixed_blind_zone, fb_sol, rr);
        REQUIRE_FALSE(cert_fb.committed);
        REQUIRE_THAT(cert_fb.violations[0].what, ContainsSubstring("disconnected copper"));
        board.fixed_vias.clear();

        // With explicit single-layer bounds at layer 0, only layer 0 has copper.
        board.vias[0] = ViaPadstack{"OnlyF", 400.0, 200.0, 0, 0};
        board.vias[0].layer_from = 0;
        board.vias[0].layer_to = 0;
        const auto single = certify_and_apply_conflict_solution(board, opt, blind_zone, blind_sol, rr);
        REQUIRE_FALSE(single.committed);
        REQUIRE_FALSE(single.violations.empty());
        CHECK(std::any_of(single.violations.begin(), single.violations.end(), [](const Violation& v) {
            return v.what.find("disconnected copper") != std::string::npos;
        }));
        CHECK(rr.nets.empty());

        // 3c. Full through-via (0..3) connects layer-0 to layer-3 cleanly!
        ConflictZone thru_zone = blind_zone;
        thru_zone.nets[0].candidates[0].vias[0].padstack = 1;
        const ConflictSatResult thru_sol = solve_conflict_zone(board, opt, thru_zone);
        const auto cert_thru = certify_and_apply_conflict_solution(board, opt, thru_zone, thru_sol, rr);
        REQUIRE(cert_thru.committed);
        REQUIRE(cert_thru.violations.empty());
    }

    // 4. Range-check explicit connections_routed (> req_conns) & allow_partial_commit == false!
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        add_smd_pad(board, 0, "R1", "1", 0, {2000.0, 5000.0});
        add_smd_pad(board, 0, "R2", "1", 0, {10000.0, 5000.0});  // req_conns == 1

        ConflictZone over_zone;
        CandidateRoute over = make_fcu_route(0, {{2000.0, 5000.0}, {10000.0, 5000.0}});
        over.connections_routed = 2;  // invalid: exceeds req_conns == 1!
        over_zone.nets.push_back(ConflictZoneNet{0, {over}});
        CHECK_THROWS_AS(build_conflict_graph(board, opt, over_zone), std::invalid_argument);

        ConflictSatResult synth_sat;
        synth_sat.status = ConflictSatStatus::Sat;
        synth_sat.report.status = ConflictSatStatus::Sat;
        synth_sat.report.chosen_candidates.push_back(ChosenCandidate{0, 0, 0, 0, 8000});
        RouteResult rr;
        const auto cert_over = certify_and_apply_conflict_solution(board, opt, over_zone, synth_sat, rr);
        REQUIRE_FALSE(cert_over.committed);
        REQUIRE_THAT(cert_over.reject_reason, ContainsSubstring("exceeding required connections"));

        // allow_partial_commit == false rejects incomplete connections_routed == 0 even on SAT status!
        ConflictZone zero_zone;
        CandidateRoute zero_c = make_fcu_route(0, {{2000.0, 5000.0}, {10000.0, 5000.0}});
        zero_c.connections_routed = 0;
        zero_zone.nets.push_back(ConflictZoneNet{0, {zero_c}});
        const auto cert_zero = certify_and_apply_conflict_solution(
            board, opt, zero_zone, synth_sat, rr, /*allow_partial_commit=*/false);
        REQUIRE_FALSE(cert_zero.committed);
        REQUIRE_THAT(cert_zero.reject_reason, ContainsSubstring("explicitly incomplete"));
    }

    // 5. SES resolution quantization catches hairline touch that opens a gap when serialized!
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        // Resolution is um 10 => 0.1 um ticks (units_per_um == 10.0).
        add_smd_pad(board, 0, "Q1", "1", 0, {2000.0, 4000.0}, 100.0);
        add_smd_pad(board, 0, "Q2", "1", 0, {4000.0, 4000.0}, 100.0);

        // Copilot's exact case: width=199.92 (r=99.96) ending at x=3800.04 touches pad at 4000
        // (r=100) before quantization (dist 199.96 == 199.96), but after 0.1 um SES rounding
        // ends at x=3800.0 with width=199.9 (r=99.95), leaving a 0.05 um open gap!
        ConflictZone hairline_zone;
        hairline_zone.nets.push_back(ConflictZoneNet{
            0, {make_fcu_route(0, {{2000.0, 4000.0}, {3800.04, 4000.0}}, 199.92)}});
        const ConflictSatResult h_sol = solve_conflict_zone(board, opt, hairline_zone);
        REQUIRE(h_sol.status == ConflictSatStatus::Sat);
        RouteResult rr;
        const auto cert_gap = certify_and_apply_conflict_solution(board, opt, hairline_zone, h_sol, rr);
        REQUIRE_FALSE(cert_gap.committed);
        REQUIRE(cert_gap.violations.size() == 1);
        REQUIRE_THAT(cert_gap.violations[0].what, ContainsSubstring("disconnected copper"));
        REQUIRE(rr.nets.empty());

        // Extending endpoint to 3800.14 quantizes to 3800.1 (dist 199.9 <= 199.95): stays connected!
        ConflictZone overlap_zone;
        overlap_zone.nets.push_back(ConflictZoneNet{
            0, {make_fcu_route(0, {{2000.0, 4000.0}, {3800.14, 4000.0}}, 199.92)}});
        const ConflictSatResult o_sol = solve_conflict_zone(board, opt, overlap_zone);
        const auto cert_ok = certify_and_apply_conflict_solution(board, opt, overlap_zone, o_sol, rr);
        REQUIRE(cert_ok.committed);
        REQUIRE(cert_ok.violations.empty());
        // Committed geometry carries the exact SES-quantized width and endpoint.
        CHECK(rr.nets[0].wires[0].width == 199.9);
        CHECK(rr.nets[0].wires[0].pts[1].x == 3800.1);
    }
}

TEST_CASE("conflict_sat: wire layer validation, full-board SES rounding, via-span non-conflicts, and plane connectivity",
          "[conflict_sat]") {
    const RouterOptions opt = test_router_options();

    // 1. Out-of-range wire layers (99 and -1) rejected in both build_conflict_graph and certification!
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        add_smd_pad(board, 0, "W1", "1", 0, {2000.0, 5000.0});
        add_smd_pad(board, 0, "W2", "1", 0, {10000.0, 5000.0});
        for (const int bad_layer : {-1, 99}) {
            ConflictZone z;
            CandidateRoute c = make_fcu_route(0, {{2000.0, 5000.0}, {10000.0, 5000.0}});
            c.wires.push_back(RoutedWire{bad_layer, 200.0, {{3000.0, 6000.0}, {5000.0, 6000.0}}});
            z.nets.push_back(ConflictZoneNet{0, {std::move(c)}});
            CHECK_THROWS_AS(build_conflict_graph(board, opt, z), std::invalid_argument);

            ConflictSatResult synth_sat;
            synth_sat.status = ConflictSatStatus::Sat;
            synth_sat.report.status = ConflictSatStatus::Sat;
            synth_sat.report.chosen_candidates.push_back(ChosenCandidate{0, 0, 0, 0, 10000});
            RouteResult rr;
            const auto cert = certify_and_apply_conflict_solution(board, opt, z, synth_sat, rr);
            REQUIRE_FALSE(cert.committed);
            REQUIRE_THAT(cert.reject_reason, ContainsSubstring("out-of-range wire layer"));
            REQUIRE(rr.nets.empty());
        }
    }

    // 2. Full-board SES quantization catches clearance violation caused by rounding an UNCHANGED route!
    {
        Board board = make_synthetic_board(2, 24000.0, 16000.0, 200.0, 200.0);
        // Resolution is um 10 (0.1 um ticks); routed wire-to-wire clearance = 200 + 1 = 201 um.
        // Place net 0 pads at y=6000 (well clear of net 1's pads at y=4000) and jog net 0's middle
        // span x in [4000, 10000] parallel to unchanged net 1's track at y=4000.
        add_smd_pad(board, 0, "A0", "1", 0, {2000.0, 6000.0}, 100.0);
        add_smd_pad(board, 0, "A0", "2", 0, {12000.0, 6000.0}, 100.0);
        add_smd_pad(board, 1, "A1", "1", 0, {2000.0, 4000.0}, 100.0);
        add_smd_pad(board, 1, "A1", "2", 0, {12000.0, 4000.0}, 100.0);

        // Unchanged external net 1 has width 200.08 um at y=4000.0 -> SES rounds width UP to 200.1 um (r=100.05).
        // Zone net 0 has width 200.0 um at y=4401.04 -> SES rounds y DOWN to 4401.0 um (r=100.0).
        // Unquantized gap = 401.04 - 200.04 = 201.00 um (passes), quantized gap = 401.0 - 200.05 = 200.95 < 201!
        RouteResult incumbent;
        incumbent.nets.resize(2);
        incumbent.nets[1].connections = 1;
        incumbent.nets[1].connections_routed = 1;
        incumbent.nets[1].wires.push_back(RoutedWire{0, 200.08, {{2000.0, 4000.0}, {12000.0, 4000.0}}});
        incumbent.connections = 1;
        incumbent.connections_routed = 1;
        incumbent.nets_to_route = 1;
        incumbent.nets_complete = 1;

        ConflictZone z_close;
        z_close.nets.push_back(ConflictZoneNet{
            0, {make_fcu_route(0, {{2000.0, 6000.0}, {4000.0, 4401.04}, {10000.0, 4401.04}, {12000.0, 6000.0}}, 200.0)}});
        const ConflictSatResult sol_close = solve_conflict_zone(board, opt, z_close);
        REQUIRE(sol_close.status == ConflictSatStatus::Sat);
        const auto cert_close = certify_and_apply_conflict_solution(board, opt, z_close, sol_close, incumbent);
        REQUIRE_FALSE(cert_close.committed);
        REQUIRE_FALSE(cert_close.violations.empty());
        REQUIRE(incumbent.nets[0].wires.empty());  // rolled back untouched!

        // Moving net 0's parallel span by +0.1 um to y=4401.14 (quantizes to 4401.1, gap 201.05 >= 201) succeeds!
        ConflictZone z_ok;
        z_ok.nets.push_back(ConflictZoneNet{
            0, {make_fcu_route(0, {{2000.0, 6000.0}, {4000.0, 4401.14}, {10000.0, 4401.14}, {12000.0, 6000.0}}, 200.0)}});
        const ConflictSatResult sol_ok = solve_conflict_zone(board, opt, z_ok);
        const auto cert_ok = certify_and_apply_conflict_solution(board, opt, z_ok, sol_ok, incumbent);
        REQUIRE(cert_ok.committed);
        REQUIRE(cert_ok.violations.empty());
    }

    // 3. Span-aware conflict graph & mask claims: blind 0..1 via does NOT conflict with layer-3 wire,
    //    and buried 1..2 via does NOT claim an F.Cu (layer 0) claimable mask aperture!
    {
        Board board = make_synthetic_board(2, 24000.0, 16000.0, 200.0, 200.0);
        board.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
        board.vias.clear();
        ViaPadstack blind01{"Via[0-1]_400:200_um", 400.0, 200.0, 0, 1};
        blind01.kind = ViaKind::Blind;
        blind01.layer_from = 0;
        blind01.layer_to = 1;
        board.vias.push_back(blind01);
        ViaPadstack buried12{"Via[1-2]_400:200_um", 400.0, 200.0, 1, 2};
        buried12.kind = ViaKind::Buried;
        buried12.layer_from = 1;
        buried12.layer_to = 2;
        board.vias.push_back(buried12);

        add_smd_pad(board, 0, "S0", "1", 0, {2000.0, 6000.0});
        add_smd_pad(board, 0, "S0", "2", 1, {14000.0, 6000.0});
        add_smd_pad(board, 1, "S1", "1", 3, {8000.0, 2000.0});
        add_smd_pad(board, 1, "S1", "2", 3, {8000.0, 12000.0});

        // Net 0 uses blind 0..1 via at (8000, 6000); Net 1 runs on layer 3 straight through (8000, 6000)!
        CandidateRoute n0_blind;
        n0_blind.candidate_id = 0;
        n0_blind.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 6000.0}, {8000.0, 6000.0}}});
        n0_blind.wires.push_back(RoutedWire{1, 200.0, {{8000.0, 6000.0}, {14000.0, 6000.0}}});
        n0_blind.vias.push_back(RoutedVia{0, {8000.0, 6000.0}});

        CandidateRoute n1_layer3;
        n1_layer3.candidate_id = 0;
        n1_layer3.wires.push_back(RoutedWire{3, 200.0, {{8000.0, 2000.0}, {8000.0, 12000.0}}});

        CHECK_FALSE(candidates_conflict(board, opt, 0, n0_blind, 1, n1_layer3));
        ConflictZone span_zone;
        span_zone.nets.push_back(ConflictZoneNet{0, {n0_blind}});
        span_zone.nets.push_back(ConflictZoneNet{1, {n1_layer3}});
        const ConflictSatResult span_sol = solve_conflict_zone(board, opt, span_zone);
        REQUIRE(span_sol.status == ConflictSatStatus::Sat);
        RouteResult rr_span;
        const auto cert_span = certify_and_apply_conflict_solution(board, opt, span_zone, span_sol, rr_span);
        REQUIRE(cert_span.committed);
        REQUIRE(cert_span.violations.empty());

        // Buried 1..2 via at (10000, 10000) directly under an F.Cu claimable mask aperture does NOT
        // claim that F.Cu aperture, so it does not conflict with an F.Cu track touching the aperture!
        Keepout fcu_mask;
        fcu_mask.kind = Keepout::Kind::Mask;
        fcu_mask.layer = 0;
        fcu_mask.shape = Shape::rect(9500.0, 9500.0, 10500.0, 10500.0);
        fcu_mask.clearance = 50.0;
        fcu_mask.via_clearance = 100.0;
        fcu_mask.claimable = true;
        board.keepouts.push_back(fcu_mask);

        CandidateRoute buried_cand;
        buried_cand.candidate_id = 0;
        buried_cand.vias.push_back(RoutedVia{1, {10000.0, 10000.0}});  // buried 1..2 only
        CandidateRoute fcu_track = make_fcu_route(0, {{9000.0, 10000.0}, {11000.0, 10000.0}});
        CHECK_FALSE(candidates_conflict(board, opt, 0, buried_cand, 1, fcu_track));
    }

    // 4. Same-net Board::planes connectivity (respecting layer and window cutouts)!
    {
        Board board = make_synthetic_board(1, 24000.0, 16000.0, 200.0, 200.0);
        board.layers = {{"F.Cu", false}, {"In1.Cu", true}, {"In2.Cu", false}, {"B.Cu", false}};
        board.vias.clear();
        ViaPadstack thru{"Via[0-3]_600:300_um", 600.0, 300.0, 0, 3};
        thru.kind = ViaKind::Through;
        thru.layer_from = 0;
        thru.layer_to = 3;
        board.vias.push_back(thru);
        board.nets[0].name = "GND";
        board.nets[0].via = 0;

        // GND plane on In1.Cu (layer 1) covering [1000, 23000] x [1000, 15000] with a window cutout
        // covering [16000, 20000] x [5000, 9000].
        Plane gnd_plane;
        gnd_plane.net = 0;
        gnd_plane.layer = 1;
        gnd_plane.outline = {{1000.0, 1000.0}, {23000.0, 1000.0}, {23000.0, 15000.0}, {1000.0, 15000.0}};
        gnd_plane.windows.push_back({{16000.0, 5000.0}, {20000.0, 5000.0}, {20000.0, 9000.0}, {16000.0, 9000.0}});
        board.planes.push_back(std::move(gnd_plane));

        // Two F.Cu GND pads connected ONLY via separate short F.Cu stubs + through-vias into the In1.Cu plane!
        add_smd_pad(board, 0, "G1", "1", 0, {3000.0, 7000.0});
        add_smd_pad(board, 0, "G2", "1", 0, {14000.0, 7000.0});

        // 4a. Both vias drop into solid GND plane copper -> connected & certified!
        ConflictZone plane_ok_zone;
        {
            CandidateRoute c;
            c.candidate_id = 0;
            c.wires.push_back(RoutedWire{0, 200.0, {{3000.0, 7000.0}, {4200.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {4200.0, 7000.0}});
            c.wires.push_back(RoutedWire{0, 200.0, {{14000.0, 7000.0}, {15000.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {15000.0, 7000.0}});
            plane_ok_zone.nets.push_back(ConflictZoneNet{0, {std::move(c)}});
        }
        const ConflictSatResult pok_sol = solve_conflict_zone(board, opt, plane_ok_zone);
        RouteResult rr_plane;
        const auto cert_pok = certify_and_apply_conflict_solution(board, opt, plane_ok_zone, pok_sol, rr_plane);
        REQUIRE(cert_pok.committed);
        REQUIRE(cert_pok.violations.empty());

        // 4b. Second via drops inside the plane's window cutout at (18000, 7000) -> disconnected!
        ConflictZone plane_hole_zone;
        {
            CandidateRoute c;
            c.candidate_id = 0;
            c.wires.push_back(RoutedWire{0, 200.0, {{3000.0, 7000.0}, {4200.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {4200.0, 7000.0}});
            c.wires.push_back(RoutedWire{0, 200.0, {{14000.0, 7000.0}, {18000.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {18000.0, 7000.0}});
            plane_hole_zone.nets.push_back(ConflictZoneNet{0, {std::move(c)}});
        }
        const ConflictSatResult phole_sol = solve_conflict_zone(board, opt, plane_hole_zone);
        RouteResult rr_hole;
        const auto cert_phole = certify_and_apply_conflict_solution(board, opt, plane_hole_zone, phole_sol, rr_hole);
        REQUIRE_FALSE(cert_phole.committed);
        REQUIRE(cert_phole.violations.size() == 1);
        REQUIRE_THAT(cert_phole.violations[0].what, ContainsSubstring("disconnected copper"));
    }
}

TEST_CASE("conflict_sat: Round-4 hardening (edge cap, plane fanout, empty pads, split planes, widths, SES graph, backdrill span, conn-delta)",
          "[conflict_sat]") {
    const RouterOptions opt = test_router_options();

    // 1. Hard cap on inter-net conflict edges stops graph/clause construction before dense allocation.
    {
        Board board = make_synthetic_board(3, 20000.0, 16000.0, 200.0, 200.0);
        for (int i = 0; i < 3; ++i) {
            add_smd_pad(board, i, "E" + std::to_string(i), "1", 0, {2000.0, 3000.0 + i * 3000.0});
            add_smd_pad(board, i, "E" + std::to_string(i), "2", 0, {14000.0, 3000.0 + i * 3000.0});
        }
        // All 3 nets share a crossing corridor at x=8000, y=6000 with 2 candidates each -> 12 pairwise conflict edges.
        ConflictZone dense;
        for (int i = 0; i < 3; ++i) {
            const double y = 3000.0 + i * 3000.0;
            ConflictZoneNet zn;
            zn.net_id = i;
            zn.candidates.push_back(make_fcu_route(0, {{2000.0, y}, {8000.0, 6000.0}, {14000.0, y}}));
            zn.candidates.push_back(make_fcu_route(1, {{2000.0, y}, {8050.0, 6000.0}, {14000.0, y}}));
            dense.nets.push_back(std::move(zn));
        }

        const ConflictGraph capped = build_conflict_graph(board, opt, dense, /*max_conflict_edges=*/2);
        REQUIRE(capped.edge_budget_exceeded);
        REQUIRE(capped.conflict_edges <= 2);

        ConflictSatOptions cap_opt;
        cap_opt.max_conflict_edges = 2;
        const ConflictSatResult res_zone = solve_conflict_zone(board, opt, dense, cap_opt);
        REQUIRE(res_zone.status == ConflictSatStatus::BudgetExceeded);
        REQUIRE(res_zone.report.decisions == 0);

        // Prebuilt full graph (12 edges) must also hit BudgetExceeded before building CDCL clauses!
        const ConflictGraph full = build_conflict_graph(board, opt, dense);
        REQUIRE_FALSE(full.edge_budget_exceeded);
        REQUIRE(full.conflict_edges == 12);
        const ConflictSatResult res_prebuilt = solve_conflict_graph(full, cap_opt);
        REQUIRE(res_prebuilt.status == ConflictSatStatus::BudgetExceeded);
        REQUIRE(res_prebuilt.report.decisions == 0);

        const UnsatCoreResult core_cap =
            extract_minimal_unsat_core(board, opt, dense, /*max_decisions=*/1000, /*max_conflict_edges=*/2);
        REQUIRE(core_cap.status == ConflictSatStatus::BudgetExceeded);
        REQUIRE_FALSE(core_cap.proved_minimal);
    }

    // 2. Single-pad and multi-pad plane fan-out nets (explicit required_connections & skip_nets auto-detection).
    {
        Board board = make_synthetic_board(2, 24000.0, 16000.0, 200.0, 200.0);
        board.layers = {{"F.Cu", false}, {"In1.Cu", true}, {"In2.Cu", false}, {"B.Cu", false}};
        board.vias.clear();
        ViaPadstack thru{"Via[0-3]_600:300_um", 600.0, 300.0, 0, 3};
        thru.kind = ViaKind::Through;
        thru.layer_from = 0;
        thru.layer_to = 3;
        board.vias.push_back(thru);
        board.nets[0].name = "GND1";
        board.nets[0].via = 0;
        board.nets[1].name = "GND2";
        board.nets[1].via = 0;

        Plane p0;
        p0.net = 0;
        p0.layer = 1;
        p0.outline = {{1000.0, 1000.0}, {23000.0, 1000.0}, {23000.0, 15000.0}, {1000.0, 15000.0}};
        board.planes.push_back(p0);
        Plane p1 = p0;
        p1.net = 1;
        p1.layer = 2;
        board.planes.push_back(p1);

        // Net 0: 1 SMD pad on F.Cu (single-pad plane fan-out, connections == 1).
        add_smd_pad(board, 0, "U1", "1", 0, {3000.0, 4000.0});
        // Net 1: 2 SMD pads on F.Cu (2-pad plane fan-out, connections == 2).
        add_smd_pad(board, 1, "U2", "1", 0, {3000.0, 10000.0});
        add_smd_pad(board, 1, "U2", "2", 0, {14000.0, 10000.0});

        RouterOptions fanout_opt = opt;
        fanout_opt.skip_nets = {"GND1", "GND2"};
        fanout_opt.plane_fanout_um = 2000.0;

        // 2a. Single-pad plane fan-out with empty candidate must FAIL connectivity (never vacuously pass)!
        {
            ConflictZone z_empty;
            CandidateRoute empty_c;
            empty_c.candidate_id = 0;
            empty_c.connections_routed = -1;
            z_empty.nets.push_back(ConflictZoneNet{0, {empty_c}, /*required_connections=*/1});
            const ConflictSatResult sol = solve_conflict_zone(board, opt, z_empty);
            REQUIRE(sol.status == ConflictSatStatus::Sat);
            RouteResult rr;
            const auto cert = certify_and_apply_conflict_solution(board, opt, z_empty, sol, rr);
            REQUIRE_FALSE(cert.committed);
            REQUIRE(cert.violations.size() == 1);
            REQUIRE_THAT(cert.violations[0].what, ContainsSubstring("disconnected copper"));
        }

        // 2b. Single-pad plane fan-out with real stub + via into In1.Cu plane succeeds (both explicit and skip_nets auto).
        {
            ConflictZone z_ok;
            CandidateRoute c;
            c.candidate_id = 0;
            c.connections_routed = 1;
            c.wires.push_back(RoutedWire{0, 200.0, {{3000.0, 4000.0}, {4200.0, 4000.0}}});
            c.vias.push_back(RoutedVia{0, {4200.0, 4000.0}});
            z_ok.nets.push_back(ConflictZoneNet{0, {c}});  // required_connections = -1 -> inferred 1 via skip_nets
            const ConflictSatResult sol = solve_conflict_zone(board, fanout_opt, z_ok);
            REQUIRE(sol.status == ConflictSatStatus::Sat);
            RouteResult rr;
            const auto cert = certify_and_apply_conflict_solution(board, fanout_opt, z_ok, sol, rr);
            REQUIRE(cert.committed);
            REQUIRE(cert.violations.empty());
            CHECK(rr.nets[0].connections == 1);
            CHECK(rr.nets[0].connections_routed == 1);
        }

        // 2c. Two-pad plane fan-out (connections == 2): accepts 2 drops, rejects 1 drop, rejects out-of-range 3,
        //     and rejects F.Cu-only trace that never touches the In2.Cu plane!
        {
            CandidateRoute two_drops;
            two_drops.candidate_id = 0;
            two_drops.connections_routed = 2;
            two_drops.wires.push_back(RoutedWire{0, 200.0, {{3000.0, 10000.0}, {4200.0, 10000.0}}});
            two_drops.vias.push_back(RoutedVia{0, {4200.0, 10000.0}});
            two_drops.wires.push_back(RoutedWire{0, 200.0, {{14000.0, 10000.0}, {15200.0, 10000.0}}});
            two_drops.vias.push_back(RoutedVia{0, {15200.0, 10000.0}});

            ConflictZone z2;
            z2.nets.push_back(ConflictZoneNet{1, {two_drops}});  // inferred 2 via fanout_opt
            const ConflictSatResult sol2 = solve_conflict_zone(board, fanout_opt, z2);
            REQUIRE(sol2.status == ConflictSatStatus::Sat);
            RouteResult rr2;
            const auto cert2 = certify_and_apply_conflict_solution(board, fanout_opt, z2, sol2, rr2);
            REQUIRE(cert2.committed);
            REQUIRE(cert2.violations.empty());
            CHECK(rr2.nets[1].connections == 2);
            CHECK(rr2.nets[1].connections_routed == 2);

            // Explicit connections_routed == 1 on a 2-drop net is filtered as incomplete -> UNSAT.
            ConflictZone z_inc;
            CandidateRoute one_drop = two_drops;
            one_drop.connections_routed = 1;
            z_inc.nets.push_back(ConflictZoneNet{1, {one_drop}, /*required_connections=*/2});
            CHECK(solve_conflict_zone(board, opt, z_inc).status == ConflictSatStatus::Unsat);

            // Out-of-range connections_routed == 3 throws std::invalid_argument.
            ConflictZone z_oob;
            CandidateRoute bad_cnt = two_drops;
            bad_cnt.connections_routed = 3;
            z_oob.nets.push_back(ConflictZoneNet{1, {bad_cnt}, /*required_connections=*/2});
            CHECK_THROWS_AS(build_conflict_graph(board, opt, z_oob), std::invalid_argument);

            // F.Cu trace linking the 2 pads WITHOUT dropping to the In2.Cu plane fails plane fan-out certification.
            ConflictZone z_no_plane;
            CandidateRoute fcu_only = make_fcu_route(0, {{3000.0, 10000.0}, {14000.0, 10000.0}});
            fcu_only.connections_routed = 2;
            z_no_plane.nets.push_back(ConflictZoneNet{1, {fcu_only}, /*required_connections=*/2});
            const ConflictSatResult sol_np = solve_conflict_zone(board, opt, z_no_plane);
            REQUIRE(sol_np.status == ConflictSatStatus::Sat);
            RouteResult rr_np;
            const auto cert_np = certify_and_apply_conflict_solution(board, opt, z_no_plane, sol_np, rr_np);
            REQUIRE_FALSE(cert_np.committed);
            REQUIRE(cert_np.violations.size() == 1);
            REQUIRE_THAT(cert_np.violations[0].what, ContainsSubstring("disconnected copper"));
        }
    }

    // 3. Pad with empty copper (missing DSN padstack) must NEVER be treated as an all-layer conductor!
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        add_smd_pad(board, 0, "P1", "1", 0, {2000.0, 6000.0});
        add_smd_pad(board, 0, "P2", "1", 0, {10000.0, 6000.0});
        board.pads.back().copper.clear();  // simulate missing padstack copper

        ConflictZone z;
        z.nets.push_back(ConflictZoneNet{0, {make_fcu_route(0, {{2000.0, 6000.0}, {10000.0, 6000.0}})}});
        const ConflictSatResult sol = solve_conflict_zone(board, opt, z);
        REQUIRE(sol.status == ConflictSatStatus::Sat);
        RouteResult rr;
        const auto cert = certify_and_apply_conflict_solution(board, opt, z, sol, rr);
        REQUIRE_FALSE(cert.committed);
        REQUIRE(cert.violations.size() == 1);
        REQUIRE_THAT(cert.violations[0].what, ContainsSubstring("disconnected copper"));
    }

    // 4. Split-plane edge-to-edge window cutout must NOT falsely bridge opposite islands!
    {
        Board board = make_synthetic_board(1, 24000.0, 16000.0, 200.0, 200.0);
        board.layers = {{"F.Cu", false}, {"In1.Cu", true}, {"In2.Cu", false}, {"B.Cu", false}};
        board.vias.clear();
        ViaPadstack thru{"Via[0-3]_600:300_um", 600.0, 300.0, 0, 3};
        thru.kind = ViaKind::Through;
        thru.layer_from = 0;
        thru.layer_to = 3;
        board.vias.push_back(thru);
        board.nets[0].name = "GND";
        board.nets[0].via = 0;

        // Full-height window [10000, 12000] x [500, 15500] slices [1000, 23000] x [1000, 15000] into left & right islands!
        Plane split;
        split.net = 0;
        split.layer = 1;
        split.outline = {{1000.0, 1000.0}, {23000.0, 1000.0}, {23000.0, 15000.0}, {1000.0, 15000.0}};
        split.windows.push_back({{10000.0, 500.0}, {12000.0, 500.0}, {12000.0, 15500.0}, {10000.0, 15500.0}});
        board.planes.push_back(std::move(split));

        // 4a. Pads on opposite islands (x=3000 left, x=15000 right) dropping vias into their islands -> DISCONNECTED!
        add_smd_pad(board, 0, "G1", "1", 0, {3000.0, 7000.0});
        add_smd_pad(board, 0, "G2", "1", 0, {15000.0, 7000.0});
        {
            ConflictZone z_opp;
            CandidateRoute c;
            c.candidate_id = 0;
            c.wires.push_back(RoutedWire{0, 200.0, {{3000.0, 7000.0}, {4200.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {4200.0, 7000.0}});
            c.wires.push_back(RoutedWire{0, 200.0, {{15000.0, 7000.0}, {16200.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {16200.0, 7000.0}});
            z_opp.nets.push_back(ConflictZoneNet{0, {c}});
            const ConflictSatResult sol = solve_conflict_zone(board, opt, z_opp);
            RouteResult rr;
            const auto cert = certify_and_apply_conflict_solution(board, opt, z_opp, sol, rr);
            REQUIRE_FALSE(cert.committed);
            REQUIRE(cert.violations.size() == 1);
            REQUIRE_THAT(cert.violations[0].what, ContainsSubstring("disconnected copper"));
        }

        // 4b. Both pads on the SAME left island (x=3000 and x=7000) dropping vias into left island -> CONNECTED!
        board.pads[1].pos = {7000.0, 7000.0};
        board.pads[1].copper[0].shape = Shape::rect(6800.0, 6800.0, 7200.0, 7200.0);
        {
            ConflictZone z_same;
            CandidateRoute c;
            c.candidate_id = 0;
            c.wires.push_back(RoutedWire{0, 200.0, {{3000.0, 7000.0}, {4200.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {4200.0, 7000.0}});
            c.wires.push_back(RoutedWire{0, 200.0, {{7000.0, 7000.0}, {8200.0, 7000.0}}});
            c.vias.push_back(RoutedVia{0, {8200.0, 7000.0}});
            z_same.nets.push_back(ConflictZoneNet{0, {c}});
            const ConflictSatResult sol = solve_conflict_zone(board, opt, z_same);
            RouteResult rr;
            const auto cert = certify_and_apply_conflict_solution(board, opt, z_same, sol, rr);
            REQUIRE(cert.committed);
            REQUIRE(cert.violations.empty());
        }
    }

    // 5. Reject non-positive, non-finite, and sub-tick wire widths in both graph construction and certification.
    {
        Board board = make_synthetic_board(1, 20000.0, 16000.0, 200.0, 200.0);
        add_smd_pad(board, 0, "W1", "1", 0, {2000.0, 5000.0});
        add_smd_pad(board, 0, "W2", "1", 0, {10000.0, 5000.0});
        const double bad_widths[] = {0.0, -50.0, 0.04, std::numeric_limits<double>::quiet_NaN(),
                                     std::numeric_limits<double>::infinity()};
        for (const double bw : bad_widths) {
            ConflictZone z;
            z.nets.push_back(ConflictZoneNet{0, {make_fcu_route(0, {{2000.0, 5000.0}, {10000.0, 5000.0}}, bw)}});
            CHECK_THROWS_AS(build_conflict_graph(board, opt, z), std::invalid_argument);

            ConflictSatResult synth_sat;
            synth_sat.status = ConflictSatStatus::Sat;
            synth_sat.report.status = ConflictSatStatus::Sat;
            synth_sat.report.chosen_candidates.push_back(ChosenCandidate{0, 0, 0, 0, 8000});
            RouteResult rr;
            const auto cert = certify_and_apply_conflict_solution(board, opt, z, synth_sat, rr);
            REQUIRE_FALSE(cert.committed);
            REQUIRE_THAT(cert.reject_reason, ContainsSubstring("wire width"));
        }
    }

    // 6. SES-quantized conflict graph matches certification rounding (catches rounding-induced pairwise clash).
    {
        Board board = make_synthetic_board(2, 24000.0, 16000.0, 200.0, 200.0);
        // Resolution is um 10 (0.1 um ticks); routed clearance = 201 um.
        add_smd_pad(board, 0, "Q0", "1", 0, {2000.0, 6000.0}, 100.0);
        add_smd_pad(board, 0, "Q0", "2", 0, {12000.0, 6000.0}, 100.0);
        add_smd_pad(board, 1, "Q1", "1", 0, {2000.0, 4000.0}, 100.0);
        add_smd_pad(board, 1, "Q1", "2", 0, {12000.0, 4000.0}, 100.0);

        // Net 0 cand 0 (y=4401.04 -> 4401.0, w=200.0) vs Net 1 cand 0 (y=4000.0, w=200.08 -> 200.1):
        // unquantized gap = 201.00 (legal), SES-quantized gap = 200.95 < 201 (CONFLICT!).
        // Net 0 cand 1 (y=4401.14 -> 4401.1, w=200.0): SES-quantized gap = 201.05 >= 201 (LEGAL!).
        const CandidateRoute n0_tight =
            make_fcu_route(0, {{2000.0, 6000.0}, {4000.0, 4401.04}, {10000.0, 4401.04}, {12000.0, 6000.0}}, 200.0);
        const CandidateRoute n0_safe =
            make_fcu_route(1, {{2000.0, 6000.0}, {4000.0, 4401.14}, {10000.0, 4401.14}, {12000.0, 6000.0}}, 200.0);
        const CandidateRoute n1_track = make_fcu_route(0, {{2000.0, 4000.0}, {12000.0, 4000.0}}, 200.08);

        REQUIRE(candidates_conflict(board, opt, 0, n0_tight, 1, n1_track));
        REQUIRE_FALSE(candidates_conflict(board, opt, 0, n0_safe, 1, n1_track));

        ConflictZone z;
        z.nets.push_back(ConflictZoneNet{0, {n0_tight, n0_safe}});
        z.nets.push_back(ConflictZoneNet{1, {n1_track}});
        const ConflictSatResult sol = solve_conflict_zone(board, opt, z);
        REQUIRE(sol.status == ConflictSatStatus::Sat);
        REQUIRE(sol.assignment[0].second == 1);  // solver skips rounding-colliding cand 0 and picks cand 1!
        RouteResult rr;
        const auto cert = certify_and_apply_conflict_solution(board, opt, z, sol, rr);
        REQUIRE(cert.committed);
        REQUIRE(cert.violations.empty());
    }

    // 7. Conflict graph via spans align with verify_routes() (resolve_via_span) for backdrilled & Through vias.
    {
        Board board = make_synthetic_board(2, 24000.0, 16000.0, 200.0, 200.0);
        board.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
        board.via_span_rules.backdrill_allowed = true;
        board.vias.clear();
        // Backdrilled Through via: effective copper 0..1, but full drilled barrel 0..3 checked by verify_routes()!
        ViaPadstack backdrilled{"Via[0-3]_BD_400:200_um", 400.0, 200.0, 0, 3};
        backdrilled.kind = ViaKind::Through;
        backdrilled.layer_from = 0;
        backdrilled.layer_to = 3;
        backdrilled.backdrill_from = 2;
        backdrilled.backdrill_to = 3;
        backdrilled.backdrill_diameter = 250;
        board.vias.push_back(backdrilled);
        // Default 0/0 bounds span the board. Legacy 0/1 bounds stop at In1.Cu.
        ViaPadstack default_thru{"Via[0-3]_DEF_400:200_um", 400.0, 200.0, 0, 0};
        default_thru.kind = ViaKind::Through;
        default_thru.layer_from = -1;
        default_thru.layer_to = -1;
        board.vias.push_back(default_thru);
        board.vias.push_back({"Via[0-1]_400:200_um", 400.0, 200.0, 0, 1});

        add_smd_pad(board, 0, "B0", "1", 0, {2000.0, 6000.0});
        add_smd_pad(board, 0, "B0", "2", 1, {14000.0, 6000.0});
        add_smd_pad(board, 1, "B1", "1", 3, {8000.0, 2000.0});
        add_smd_pad(board, 1, "B1", "2", 3, {8000.0, 12000.0});

        CandidateRoute n0_bd;
        n0_bd.candidate_id = 0;
        n0_bd.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 6000.0}, {8000.0, 6000.0}}});
        n0_bd.wires.push_back(RoutedWire{1, 200.0, {{8000.0, 6000.0}, {14000.0, 6000.0}}});
        n0_bd.vias.push_back(RoutedVia{0, {8000.0, 6000.0}});

        CandidateRoute n0_def = n0_bd;
        n0_def.vias[0].padstack = 1;

        CandidateRoute n1_direct;
        n1_direct.candidate_id = 0;
        n1_direct.wires.push_back(RoutedWire{3, 200.0, {{8000.0, 2000.0}, {8000.0, 12000.0}}});

        CandidateRoute n1_detour;
        n1_detour.candidate_id = 1;
        n1_detour.wires.push_back(RoutedWire{
            3, 200.0, {{8000.0, 2000.0}, {11000.0, 2000.0}, {11000.0, 12000.0}, {8000.0, 12000.0}}});

        // Both backdrilled and default-Through vias MUST conflict with layer-3 wire (matching verify_routes()).
        REQUIRE(candidates_conflict(board, opt, 0, n0_bd, 1, n1_direct));
        REQUIRE(candidates_conflict(board, opt, 0, n0_def, 1, n1_direct));
        CandidateRoute partial;
        partial.vias.push_back(RoutedVia{2, {8000.0, 6000.0}});
        REQUIRE_FALSE(candidates_conflict(board, opt, 0, partial, 1, n1_direct));
        CandidateRoute inner = n1_direct;
        inner.wires[0].layer = 1;
        REQUIRE(candidates_conflict(board, opt, 0, partial, 1, inner));
        REQUIRE_FALSE(candidates_conflict(board, opt, 0, n0_bd, 1, n1_detour));

        // The aperture covers the via and the detour. Only the intact via claims it on B.Cu.
        Keepout aperture;
        aperture.kind = Keepout::Kind::Mask;
        aperture.claimable = true;
        aperture.layer = 3;
        aperture.shape = Shape::rect(7600.0, 5800.0, 11200.0, 6200.0);
        board.keepouts.push_back(aperture);
        CHECK(candidates_conflict(board, opt, 0, n0_def, 1, n1_detour));
        CHECK_FALSE(candidates_conflict(board, opt, 0, n0_bd, 1, n1_detour));
        CHECK(find_candidate_conflict_sites(board, opt, 0, n0_bd, 1, n1_detour).empty());

        ConflictZone z;
        z.nets.push_back(ConflictZoneNet{0, {n0_bd}});
        z.nets.push_back(ConflictZoneNet{1, {n1_direct, n1_detour}});
        const ConflictSatResult sol = solve_conflict_zone(board, opt, z);
        REQUIRE(sol.status == ConflictSatStatus::Sat);
        REQUIRE(sol.assignment[1].second == 1);  // chooses detour around backdrilled barrel!
        RouteResult rr;
        const auto cert = certify_and_apply_conflict_solution(board, opt, z, sol, rr);
        REQUIRE(cert.committed);
        REQUIRE(cert.violations.empty());
        CHECK(verify_routes(board, rr, opt).empty());
        CHECK(krtest::copper_connected(board, rr, 0));
        CHECK(krtest::copper_connected(board, rr, 1));
    }

    // 8. Partial commit must guard total routed_connections_delta >= 0 as well as routed_nets_delta >= 0.
    {
        Board board = make_synthetic_board(2, 24000.0, 16000.0, 200.0, 200.0);
        // Net 0: 2 pads (1 connection), initially unrouted.
        add_smd_pad(board, 0, "C0", "1", 0, {2000.0, 3000.0});
        add_smd_pad(board, 0, "C0", "2", 0, {10000.0, 3000.0});
        // Net 1: 5 pads (4 connections), initially completely routed!
        for (int p = 0; p < 5; ++p) {
            add_smd_pad(board, 1, "C1", std::to_string(p + 1), 0, {2000.0 + p * 3000.0, 9000.0});
        }

        RouteResult incumbent;
        incumbent.nets.resize(2);
        incumbent.nets[0].connections = 1;
        incumbent.nets[0].connections_routed = 0;
        incumbent.nets[1].connections = 4;
        incumbent.nets[1].connections_routed = 4;
        incumbent.nets[1].wires.push_back(RoutedWire{0, 200.0, {{2000.0, 9000.0}, {14000.0, 9000.0}}});
        incumbent.connections = 5;
        incumbent.connections_routed = 4;
        incumbent.nets_to_route = 2;
        incumbent.nets_complete = 1;

        // Zone offers a route for net 0 (1 conn) and NO route for net 1 (4 conns):
        // routed_nets_delta = 1 - 1 = 0, but routed_connections_delta = 1 - 4 = -3 -> MUST REJECT & ROLL BACK!
        ConflictZone z;
        z.nets.push_back(ConflictZoneNet{0, {make_fcu_route(0, {{2000.0, 3000.0}, {10000.0, 3000.0}})}});
        z.nets.push_back(ConflictZoneNet{1, {}});

        ConflictSatOptions sopt;
        sopt.allow_partial = true;
        const ConflictSatResult sol = solve_conflict_zone(board, opt, z, sopt);
        REQUIRE(sol.status == ConflictSatStatus::Unsat);
        REQUIRE(sol.report.routed_nets == 1);

        const auto cert = certify_and_apply_conflict_solution(board, opt, z, sol, incumbent,
                                                              /*allow_partial_commit=*/true);
        REQUIRE_FALSE(cert.committed);
        CHECK(cert.objective_delta.routed_nets_delta == 0);
        CHECK(cert.objective_delta.routed_connections_delta == -3);
        REQUIRE_THAT(cert.reject_reason, ContainsSubstring("routed_connections_delta=-3"));
        REQUIRE_THAT(cert.report.to_json(), ContainsSubstring("\"routed_connections_delta\":-3"));
        // Incumbent preserved untouched!
        REQUIRE(incumbent.nets[1].connections_routed == 4);
        REQUIRE(incumbent.nets[1].wires.size() == 1);
        REQUIRE(incumbent.nets[0].wires.empty());
    }
}

TEST_CASE("conflict_sat: a split plane needs a sample on pad copper", "[conflict_sat]") {
    Board board = make_synthetic_board(1);
    const auto opt = test_router_options();
    add_smd_pad(board, 0, "U1", "1", 0, {6000, 6000});
    Plane plane;
    plane.layer = 0;
    plane.net = 0;
    plane.outline = {{5500, 5500}, {6500, 5500}, {6500, 7000}, {5500, 7000}};
    plane.windows.push_back({{6200, 5400}, {6300, 5400}, {6300, 7100}, {6200, 7100}});
    board.planes.push_back(plane);
    Shape& pad = board.pads[0].copper[0].shape;
    SECTION("the vertex average lies in a cutout") {
        pad = Shape::rect(4000, 4000, 8000, 8000);
        pad.holes.push_back(Shape::rect(5000, 5000, 7000, 7500));
    }
    SECTION("the capsule midpoint lies in a cutout") {
        pad = Shape::capsule({4500, 6000}, {7500, 6000}, 1500);
        pad.holes.push_back(Shape::rect(5200, 4800, 6800, 7200));
    }
    SECTION("the vertex average lies outside a concave pad") {
        pad = Shape::polygon({{4000, 4000}, {8000, 4000}, {8000, 8000}, {7000, 8000},
                              {7000, 5000}, {5000, 5000}, {5000, 8000}, {4000, 8000}});
    }
    const ConflictZone zone{{{0, {CandidateRoute{}}, 1}}};
    const auto sol = solve_conflict_zone(board, opt, zone);
    RouteResult rr;
    const auto cert = certify_and_apply_conflict_solution(board, opt, zone, sol, rr);
    REQUIRE_FALSE(cert.committed);
    REQUIRE(cert.violations.size() == 1);
    CHECK_THAT(cert.violations.front().what, ContainsSubstring("disconnected copper"));
    CHECK(rr.nets.empty());

    pad = Shape::rect(4000, 4000, 8000, 8000);
    REQUIRE(certify_and_apply_conflict_solution(board, opt, zone, sol, rr).committed);
    CHECK(verify_routes(board, rr, opt).empty());
    CHECK(krtest::copper_connected(board, rr, 0));
}

TEST_CASE("conflict_sat: fanout counts only required drops and checks plane contact", "[conflict_sat]") {
    Board board = make_synthetic_board(1);
    auto opt = test_router_options();
    opt.skip_nets = {board.nets[0].name};
    add_smd_pad(board, 0, "U1", "1", 0, {3000, 6000});
    add_smd_pad(board, 0, "U1", "2", 0, {9000, 6000});
    Plane plane;
    plane.layer = 0;
    plane.net = 0;
    plane.outline = {{1000, 1000}, {12000, 1000}, {12000, 10000}, {1000, 10000}};
    board.planes.push_back(plane);

    SECTION("an incumbent with one drop for two pads still needs a plane") {
        opt.skip_nets.clear();
        board.planes[0].layer = 1;
        const ConflictZone zone{{{0, {make_fcu_route(0, {{3000, 6000}, {9000, 6000}})}}}};
        const auto sol = solve_conflict_zone(board, opt, zone);
        RouteResult rr;
        rr.nets.resize(1);
        rr.nets[0].fanout = true;
        rr.nets[0].connections = 1;
        const auto cert = certify_and_apply_conflict_solution(board, opt, zone, sol, rr);
        REQUIRE_FALSE(cert.committed);
        REQUIRE(cert.violations.size() == 1);
        CHECK_THAT(cert.violations.front().what, ContainsSubstring("disconnected copper"));
        CHECK(rr.nets[0].wires.empty());
    }

    SECTION("pads on the plane need no drops") {
        ConflictZone zone{{{0, {CandidateRoute{}}}}};
        zone.nets[0].candidates[0].connections_routed = 0;
        const auto sol = solve_conflict_zone(board, opt, zone);
        REQUIRE(sol.status == ConflictSatStatus::Sat);
        RouteResult rr;
        REQUIRE(certify_and_apply_conflict_solution(board, opt, zone, sol, rr).committed);
        CHECK(rr.nets[0].connections == 0);
        CHECK(rr.connections_routed == 0);
        CHECK(rr.nets_to_route == 0);
        CHECK(verify_routes(board, rr, opt).empty());
    }

    SECTION("one pad on the plane layer does not remove the other pad's drop") {
        board.planes[0].layer = 1;
        board.planes[0].outline = {{1000, 1000}, {12000, 1000}, {12000, 3000}, {1000, 3000}};
        board.pads[0].copper[0].layer = -1;
        const ConflictZone zone{{{0, {make_fcu_route(0, {{3000, 6000}, {9000, 6000}})}}}};
        const auto sol = solve_conflict_zone(board, opt, zone);
        RouteResult rr;
        const auto cert = certify_and_apply_conflict_solution(board, opt, zone, sol, rr);
        REQUIRE_FALSE(cert.committed);
        REQUIRE(cert.violations.size() == 1);
        CHECK_THAT(cert.violations.front().what, ContainsSubstring("disconnected copper"));
    }

    SECTION("a skipped net without active fanout allows an explicit zero") {
        opt.plane_fanout_um = 0;
        board.planes[0].layer = 1;
        const ConflictZone zone{{{0, {CandidateRoute{}}, 0}}};
        const auto sol = solve_conflict_zone(board, opt, zone);
        RouteResult rr;
        REQUIRE(certify_and_apply_conflict_solution(board, opt, zone, sol, rr).committed);
        CHECK(rr.connections == 0);
    }
}

TEST_CASE("conflict_sat: zero cannot suppress required connections", "[conflict_sat]") {
    Board board = make_synthetic_board(1);
    const auto opt = test_router_options();
    add_smd_pad(board, 0, "U1", "1", 0, {3000, 6000});
    add_smd_pad(board, 0, "U1", "2", 0, {9000, 6000});
    ConflictZone zone{{{0, {CandidateRoute{}}}}};
    const auto sol = solve_conflict_zone(board, opt, zone);
    zone.nets[0].required_connections = 0;
    CHECK_THROWS_AS(build_conflict_graph(board, opt, zone), std::invalid_argument);
    RouteResult rr;
    const auto cert = certify_and_apply_conflict_solution(board, opt, zone, sol, rr);
    CHECK_FALSE(cert.committed);
    CHECK_THAT(cert.reject_reason, ContainsSubstring("required_connections"));
    CHECK(rr.nets.empty());
    rr.nets.resize(1);
    rr.nets[0].connections = 1;
    CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, zone, sol, 0, rr).committed);
    add_smd_pad(board, 0, "U1", "3", 0, {15000, 6000});
    rr.nets[0].connections = 2;
    const auto partial = certify_and_apply_core_grow_solution(board, opt, zone, sol, 0, rr);
    CHECK_FALSE(partial.committed);
    CHECK_THAT(partial.reject_reason, ContainsSubstring("required_connections"));
}

TEST_CASE("conflict_sat: the net width floor applies after SES rounding", "[conflict_sat]") {
    Board board = make_synthetic_board(1);
    const auto opt = test_router_options();
    add_smd_pad(board, 0, "U1", "1", 0, {3000, 6000});
    add_smd_pad(board, 0, "U1", "2", 0, {9000, 6000});
    add_smd_pad(board, 0, "U1", "3", 0, {15000, 6000});
    board.nets[0].min_width = 600;
    ConflictZone zone{{{0, {make_fcu_route(0, {{3000, 6000}, {15000, 6000}}, 599.96)}}}};
    const auto sol = solve_conflict_zone(board, opt, zone);
    RouteResult rr;
    REQUIRE(certify_and_apply_conflict_solution(board, opt, zone, sol, rr).committed);
    CHECK(rr.nets[0].wires[0].width == 600);
    CHECK(verify_routes(board, rr, opt).empty());
    CHECK(krtest::copper_connected(board, rr, 0));

    board.nets[0].min_width = 600.02;
    zone.nets[0].candidates[0].wires[0].width = 600.04;  // rounds down to 600
    CHECK_THROWS_AS(build_conflict_graph(board, opt, zone), std::invalid_argument);
    RouteResult empty;
    empty.nets.resize(1);
    empty.nets[0].connections = 2;
    const auto cert = certify_and_apply_conflict_solution(board, opt, zone, sol, empty);
    CHECK_FALSE(cert.committed);
    CHECK_THAT(cert.reject_reason, ContainsSubstring("min_width"));
    const auto partial = certify_and_apply_core_grow_solution(board, opt, zone, sol, 0, empty);
    CHECK_FALSE(partial.committed);
    CHECK_THAT(partial.reject_reason, ContainsSubstring("width"));
    CHECK(empty.nets[0].wires.empty());
}

TEST_CASE("conflict_sat: conflict radii use the SES via diameter", "[conflict_sat]") {
    Board board = make_synthetic_board(2);
    const auto opt = test_router_options();
    board.vias[0].diameter = 600.04;
    add_smd_pad(board, 0, "U1", "1", 0, {1500, 6000});
    add_smd_pad(board, 0, "U1", "2", 1, {10500, 6000});
    add_smd_pad(board, 1, "U2", "1", 0, {3000, 6601});
    add_smd_pad(board, 1, "U2", "2", 0, {9000, 6601});
    auto via = make_fcu_route(0, {{1500, 6000}, {6000, 6000}});
    via.wires.push_back({1, 200, {{6000, 6000}, {10500, 6000}}});
    via.vias.push_back({0, {6000, 6000}});
    const auto wire = make_fcu_route(0, {{3000, 6601}, {9000, 6601}});
    const ConflictZone zone{{{0, {via}}, {1, {wire}}}};
    // 601 - 300 - 100 = 201 um, exactly the routed clearance.
    CHECK_FALSE(candidates_conflict(board, opt, 0, via, 1, wire));
    CHECK(find_candidate_conflict_sites(board, opt, 0, via, 1, wire).empty());
    const auto sol = solve_conflict_zone(board, opt, zone);
    REQUIRE(sol.status == ConflictSatStatus::Sat);
    RouteResult rr;
    REQUIRE(certify_and_apply_conflict_solution(board, opt, zone, sol, rr).committed);
    board.vias[0].diameter = 600.0;
    CHECK(verify_routes(board, rr, opt).empty());
    CHECK(krtest::copper_connected(board, rr, 0));
    CHECK(krtest::copper_connected(board, rr, 1));
    board.vias[0].diameter = 600.06;
    CHECK(candidates_conflict(board, opt, 0, via, 1, wire));
    CHECK(solve_conflict_zone(board, opt, zone).status == ConflictSatStatus::Unsat);
}
