// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 207: the path of a search does not depend on the order of expansion.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "astar_heap.hpp"
#include "fixtures.hpp"
#include "heuristic.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "search_contract.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

std::string session_of(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "contract", "contract.dsn");
    return os.str();
}

void check_sound(const Board& b, const RouteResult& r, const RouterOptions& o) {
    CHECK(verify_routes(b, r, o).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
        if (r.nets[ni].connections > 0 && r.nets[ni].complete())
            CHECK(krtest::copper_connected(b, r, static_cast<int>(ni)));
}

double wire_length(const RouteResult& r) {
    double sum = 0.0;
    for (const auto& nr : r.nets)
        for (const auto& w : nr.wires)
            for (std::size_t i = 1; i < w.pts.size(); ++i)
                sum += std::hypot(w.pts[i].x - w.pts[i - 1].x, w.pts[i].y - w.pts[i - 1].y);
    return sum;
}

int bends(const RouteResult& r) {
    int n = 0;
    for (const auto& nr : r.nets)
        for (const auto& w : nr.wires)
            for (std::size_t i = 2; i < w.pts.size(); ++i) {
                const Vec2 a = w.pts[i - 2], b = w.pts[i - 1], c = w.pts[i];
                n += std::abs((b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x)) > 1e-6 ? 1 : 0;
            }
    return n;
}

int via_count(const RouteResult& r) {
    int n = 0;
    for (const auto& nr : r.nets) n += static_cast<int>(nr.vias.size());
    return n;
}

// Routes the board with each heap order, lower bound, thread count and type of scratch memory.
// Each result must be the same. Returns the first one.
RouteResult check_one_result(const Board& b, RouterOptions o) {
    RouteResult first;
    std::string ses;
    for (bool no_bound : {false, true})
        for (bool reverse : {false, true}) {
            long long nodes = 0;
            for (bool paged : {false, true})
                for (int threads : {1, 4, 16}) {
                    CAPTURE(no_bound, reverse, paged, threads);
                    o.contract_no_bound = no_bound;
                    o.contract_reverse_heap = reverse;
                    o.force_paged_scratch = paged;
                    o.threads = threads;
                    RouteResult r = route_board(b, o);
                    check_sound(b, r, o);
                    if (!paged && threads == 1) nodes = r.work.contract_nodes;
                    else CHECK(r.work.contract_nodes == nodes);
                    if (ses.empty()) {
                        ses = session_of(b, r);
                        CHECK(r.work.contract_nodes > 0);
                        first = std::move(r);
                        continue;
                    }
                    CHECK(session_of(b, r) == ses);
                    CHECK(r.expansions == first.expansions);
                    CHECK(r.searches == first.searches);
                    // With no bound these boards visit more cells for the same path.
                    if (no_bound) CHECK(r.work.contract_nodes > first.work.contract_nodes);
                }
        }
    return first;
}

// The length of the tracks in steps of the grid. Vias have no length.
long long track_steps(const RouteResult& r) { return std::llround(wire_length(r) / r.grid_um); }

RouterOptions contract_options(SearchContract rule) {
    RouterOptions o;
    o.edge_clearance_um = 250;
    o.search_contract = rule;
    return o;
}

// One net on an empty layer. Without a bend cost, each order of the straight and diagonal steps
// has the same cost.
Board open_board() {
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.comps = {{"SMD1", "U1", 2500, 3000}, {"SMD1", "U2", 17500, 10000}};
    s.nets = {{"N1", {"U1-1", "U2-1"}}};
    return read_dsn(make_dsn(s));
}

// Crossing nets, one with a wide class, between walls on two layers, and one pad in a closed ring.
Board busy_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.width = 200;
    s.comps = {{"SMD1", "U1", 2500, 3000},   {"SMD1", "U2", 21500, 13000}, {"SMD1", "U3", 2500, 13000},
               {"SMD1", "U4", 21500, 3000},  {"SMD1", "U5", 6000, 8000},   {"SMD1", "U6", 18000, 8000},
               {"SMD1", "R1", 5000, 11000},  {"SMD1", "R2", 12250, 2000},  {"TP1", "T1", 2500, 8000},
               {"TP1", "T2", 21500, 8000},   {"TP1", "T3", 12000, 14500}};
    s.nets = {{"N1", {"U1-1", "U2-1"}},
              {"N2", {"U3-1", "U4-1"}},
              {"N3", {"U5-1", "U6-1"}},
              {"BOXED", {"R1-1", "R2-1"}},
              {"WIDE", {"T1-1", "T2-1", "T3-1"}}};
    s.classes = "    (class power WIDE (rule (width 500) (clearance 300)))\n";
    std::ostringstream ko;
    auto box = [&ko](const char* layer, int x0, int y0, int x1, int y1) {
        ko << "    (keepout \"\" (polygon " << layer << " 0  " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " "
           << y1 << " " << x0 << " " << y1 << " " << x0 << " " << y0 << "))\n";
    };
    box("F.Cu", 9000, 1500, 10000, 13000);
    box("F.Cu", 14000, 2500, 15000, 13500);
    box("B.Cu", 11500, 5000, 12500, 11000);
    for (const char* layer : {"F.Cu", "B.Cu"}) {
        box(layer, 3800, 9800, 6200, 10100);
        box(layer, 3800, 11900, 6200, 12200);
        box(layer, 3800, 9800, 4100, 12200);
        box(layer, 5900, 9800, 6200, 12200);
    }
    s.extra_structure = ko.str();
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("verified potential preserves item 207 sessions and charges", "[learned_potential][search_contract]") {
    for (const auto& board : {open_board(), busy_board()}) {
        for (auto rule : {SearchContract::Index, SearchContract::Straight}) {
            auto opt = contract_options(rule);
            opt.threads = 1;
            const auto baseline = route_board(board, opt);
            REQUIRE(baseline.work.potential.verified == 0);
            opt.learned_potential = true;
            const auto guided = route_board(board, opt);
            REQUIRE(guided.work.potential.verified > 0);
            REQUIRE(guided.work.potential.evaluations > 0);
            CHECK(session_of(board, guided) == session_of(board, baseline));
            CHECK(guided.expansions == baseline.expansions);
            check_sound(board, guided, opt);
            opt.threads = 4;
            opt.force_paged_scratch = true;
            const auto parallel = route_board(board, opt);
            CHECK(session_of(board, parallel) == session_of(board, baseline));
            CHECK(parallel.work.contract_nodes == guided.work.contract_nodes);
            CHECK(parallel.work.potential.evaluations == guided.work.potential.evaluations);
            opt.contract_reverse_heap = true;
            opt.heuristic_trigger = 16;
            opt.heuristic_stage2_trigger = 48;
            CHECK(session_of(board, route_board(board, opt)) == session_of(board, baseline));
            opt.contract_no_bound = true;
            const auto fallback = route_board(board, opt);
            CHECK(fallback.work.potential.unproved > 0);
            CHECK(fallback.work.potential.evaluations == 0);
            CHECK(session_of(board, fallback) == session_of(board, baseline));
        }
    }
}

TEST_CASE("search contract: the integer prices", "[search_contract]") {
    using namespace kr::detail;
    CHECK(cost_units(1.0f) == 128);
    CHECK(cost_units(1.41421356f) == 181);
    CHECK(cost_units(0.0f) == 1);  // each step has a price
    CHECK(cost_units(-3.0f) == 1);
    CHECK(cost_units(1e9f) == kNoCost);
    CHECK(cost_units(std::numeric_limits<float>::quiet_NaN()) == kNoCost);
    CHECK(cost_units(1.5f * kMaxCellCost) < kNoCost);

    CHECK(add_cost(3, 4) == 7);
    CHECK(add_cost(kNoCost, 0) == kNoCost);
    CHECK(add_cost(kNoCost - 1, 1) == kNoCost);
    CHECK(add_cost(kNoCost - 2, 1) == kNoCost - 1);

    CHECK(box_octile_units(5, 5, 5, 5, 10, 10) == 0);
    CHECK(box_octile_units(4, 5, 5, 5, 10, 10) == kUnitsPerCell);
    CHECK(box_octile_units(4, 4, 5, 5, 10, 10) == kDiagUnits);
    CHECK(box_octile_units(0, 0, 4096, 0, 4096, 0) == 4096u * kUnitsPerCell);
    CHECK(box_octile_units(0, 0, 50000000, 0, 50000000, 0) == kNoCost - 1);
    CHECK(unsettled_bound_units(1000u, 1000u) == 0u);
    CHECK(unsettled_bound_units(1000u, 1200u) == 0u);
    CHECK(unsettled_bound_units(kNoCost, 0u) == kNoCost - 1);
    CHECK(unsettled_bound_units(kNoCost, kUnitsPerCell) == kNoCost - kUnitsPerCell);
}

TEST_CASE("search contract: exact integer backward bound stays consistent across 4096, max cell price and 32-bit limit",
          "[search_contract]") {
    using namespace kr::detail;
    // Check octile consistency on every neighbor step including large coordinates near 32-bit saturation.
    const std::array<int, 5> coords = {0, 4095, 4096, 4097, 33554430};
    for (int cx : coords) {
        const uint32_t h0 = box_octile_units(cx, 0, 0, 0, 0, 0);
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                if (dx == 0 && dy == 0) continue;
                const int nx = cx + dx;
                if (nx < 0) continue;
                const uint32_t step = (dx != 0 && dy != 0) ? kDiagUnits : kUnitsPerCell;
                const uint32_t h1 = box_octile_units(nx, std::abs(dy), 0, 0, 0, 0);
                REQUIRE(h0 <= add_cost(h1, step));
                REQUIRE(h1 <= add_cost(h0, step));
            }
        }
    }

    // Build integer backward bounds on a 2-layer grid at three price scales:
    // 1. Distances crossing 4,096 cells (no cap at 4,096 cells).
    // 2. Cells at the largest cell price kMaxCellCost (16,384 cells).
    // 3. Distances approaching the 32-bit limit kNoCost (overflow-free, consistent under early stop).
    const int nl = 2, nx = 24, ny = 12;
    const int layer_cells = nx * ny;
    auto enc = [&](int l, int x, int y) { return l * layer_cells + y * nx + x; };
    auto dec = [&](int n, int& l, int& x, int& y) {
        l = n / layer_cells;
        const int rem = n - l * layer_cells;
        y = rem / nx;
        x = rem - y * nx;
    };
    std::vector<std::array<float, 8>> dir_step(nl);
    for (int l = 0; l < nl; ++l) {
        for (int d = 0; d < 8; ++d) {
            const float len = (d & 1) ? kHeurSqrt2F : 1.0f;
            const bool against = (l == 0) ? (d == 2 || d == 6) : (d == 0 || d == 4);
            dir_step[l][d] = len * (1.0f + ((d & 1) ? 0.05f : (against ? 0.1f : 0.0f)));
        }
    }
    static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};

    auto verify_all_edges_consistent = [&](const FineBackwardHeuristic& fh, bool flat,
                                           auto&& pass_cost, auto&& via_cost) {
        for (int l = 0; l < nl; ++l) {
            for (int y = 0; y < ny; ++y) {
                for (int x = 0; x < nx; ++x) {
                    const int u = enc(l, x, y);
                    const uint32_t hu = flat ? fh.lookup_units_t<false>(u, l, x, y)
                                             : fh.lookup_units_t<true>(u, l, x, y);
                    REQUIRE(hu == fh.lookup_units(l, x, y));
                    if (hu == kNoCost) continue;
                    // Track edges u -> v (backward move v -> u pays pass_cost(v) * dir_step).
                    for (int d = 0; d < 8; ++d) {
                        const int vx = x + kDx[d], vy = y + kDy[d];
                        if (vx < 0 || vx >= nx || vy < 0 || vy >= ny) continue;
                        const int v = enc(l, vx, vy);
                        const float wv = pass_cost(v, l, vx, vy);
                        if (!std::isfinite(wv)) continue;
                        const uint32_t hv = fh.lookup_units(l, vx, vy);
                        if (hv == kNoCost) continue;
                        const uint32_t w = cost_units(dir_step[l][d] * wv);
                        REQUIRE(hu <= add_cost(hv, w));
                    }
                    // Via edges u -> v (layer change at same x, y).
                    for (int lv = 0; lv < nl; ++lv) {
                        if (lv == l) continue;
                        const int v = enc(lv, x, y);
                        const float vw = via_cost(v, lv, x, y);
                        if (!std::isfinite(vw)) continue;
                        const uint32_t hv = fh.lookup_units(lv, x, y);
                        if (hv == kNoCost) continue;
                        const uint32_t w = cost_units(vw);
                        REQUIRE(hu <= add_cost(hv, w));
                    }
                }
            }
        }
    };

    for (bool flat : {true, false}) {
        CAPTURE(flat);
        FineBackwardHeuristic fh;
        fh.init(nl, nx, ny, flat);
        const std::vector<int> goals = {enc(0, nx - 2, ny / 2)};
        const std::vector<int> sources = {enc(0, 1, ny / 2)};
        auto edge_ok = [](int, int, int, int, int, int, int, int) { return true; };

        // Case 1: wall of shared cells pushing true distance past 4,096 cells (e.g. ~5,000+ cells).
        {
            auto pass_cost = [&](int, int, int x, int) -> float {
                if (x >= 8 && x <= 14) return 1000.0f;
                return 1.0f;
            };
            auto via_cost = [&](int, int, int x, int) -> float {
                return (x >= 8 && x <= 14) ? 5000.0f : 5.0f;
            };
            long long hexp = 0;
            REQUIRE(fh.build_units(goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 16.0f, dir_step, dec,
                                   pass_cost, edge_ok, via_cost, hexp, 250000));
            const uint32_t h_src = fh.lookup_units(0, 1, ny / 2);
            // Distance crosses 7 cells of price 1000 -> > 7000 cells (> 4096 cells, no cap!).
            CHECK(h_src > 7000u * kUnitsPerCell);
            CHECK(h_src < kNoCost);
            verify_all_edges_consistent(fh, flat, pass_cost, via_cost);
        }

        // Case 2: cells at kMaxCellCost (16,384 cells) and early stop by max_expansions.
        {
            auto pass_cost = [&](int, int, int x, int) -> float {
                return (x >= 6 && x <= 18) ? kMaxCellCost : 1.0f;
            };
            auto via_cost = [&](int, int, int x, int) -> float {
                return 2.0f * ((x >= 6 && x <= 18) ? kMaxCellCost : 1.0f);
            };
            for (long long max_exp : {0LL, 40LL}) {
                CAPTURE(max_exp);
                long long hexp = 0;
                REQUIRE(fh.build_units(goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 16.0f, dir_step, dec,
                                       pass_cost, edge_ok, via_cost, hexp, max_exp));
                if (max_exp == 0) {
                    const uint32_t h_src = fh.lookup_units(0, 1, ny / 2);
                    CHECK(h_src > 12u * static_cast<uint32_t>(kMaxCellCost) * kUnitsPerCell);
                    CHECK(h_src < kNoCost);
                }
                verify_all_edges_consistent(fh, flat, pass_cost, via_cost);
            }
        }

        // Case 3: costs near the 32-bit limit (kNoCost), exercising saturation without wraparound.
        {
            // Each step through x in [4..20] costs 300,000,000 units (~2.34M cells); 15 steps exceed kNoCost.
            auto pass_cost = [&](int, int, int x, int) -> float {
                return (x >= 4 && x <= 20) ? 2343750.0f : 1.0f;
            };
            auto via_cost = [&](int, int, int x, int) -> float {
                return (x >= 4 && x <= 20) ? 25000000.0f : 5.0f;
            };
            long long hexp = 0;
            const bool ok = fh.build_units(goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 16.0f, dir_step, dec,
                                           pass_cost, edge_ok, via_cost, hexp, 250000);
            if (ok) {
                CHECK(fh.stop_f_units() <= kNoCost);
                verify_all_edges_consistent(fh, flat, pass_cost, via_cost);
            }
            // Source unreachable within 32-bit cost if every path overflows kNoCost: ensure no wraparound.
            const uint32_t h_src = fh.lookup_units(0, 1, ny / 2);
            CHECK((h_src == kNoCost || h_src > 1000000000u));
        }

        // Case 4: early stop right at the 32-bit saturation boundary (fu == kNoCost) with settled
        // neighbors near kNoCost - 1000.
        {
            // Goal at x=22; stepping to x=21 costs 2,147,483,008 units; stepping to x=20 costs
            // another 2,147,483,008 units (sum 4,294,966,016 < kNoCost, but + octile 2,432 >= kNoCost).
            auto pass_cost = [&](int, int, int x, int) -> float {
                if (x >= 20 && x <= 22) return 16777211.0f;  // * 128 = 2,147,483,008 (exact in float)
                return 1.0f;
            };
            auto via_cost = [&](int, int, int, int) -> float { return kHeurInf; };
            long long hexp = 0;
            REQUIRE(fh.build_units(goals, sources, 0, 0, nx - 1, ny - 1, 0u, false, 1.0f, 16.0f, dir_step, dec,
                                   pass_cost, edge_ok, via_cost, hexp, 250000));
            CHECK(fh.stop_f_units() == kNoCost);
            CHECK_FALSE(fh.exhausted());
            verify_all_edges_consistent(fh, flat, pass_cost, via_cost);
        }
    }
}

TEST_CASE("search contract: the tie rules", "[search_contract]") {
    using detail::tie_wins;
    const auto I = SearchContract::Index, S = SearchContract::Straight;
    CHECK(tie_wins(I, 4, false, 5, true));
    CHECK_FALSE(tie_wins(I, 5, true, 4, false));
    CHECK_FALSE(tie_wins(I, 5, true, 5, true));
    CHECK(tie_wins(S, 5, true, 4, false));
    CHECK_FALSE(tie_wins(S, 4, false, 5, true));
    CHECK(tie_wins(S, 4, true, 5, true));
    CHECK_FALSE(tie_wins(S, 5, false, 4, false));
    for (SearchContract r : {I, S}) CHECK_FALSE(tie_wins(r, 0, true, -1, false));  // a start cell keeps its label
}

TEST_CASE("search contract: a limit on cost is the inverse of the charge", "[search_contract]") {
    using namespace kr::detail;
    const long long most = 40000;
    CHECK(search_charge(10 * kUnitsPerCell, 10 * kUnitsPerCell, most) == 11);
    CHECK(search_charge(14 * kUnitsPerCell, 10 * kUnitsPerCell, most) == 15 + 16);
    CHECK(search_charge(5 * kUnitsPerCell, 10 * kUnitsPerCell, most) == 6);
    CHECK(search_charge(kNoCost - 1, 0, most) == most);
    for (uint32_t base : {0u, 1000u, 500000u})
        for (long long charge : {1LL, 100LL, 5000LL, 39999LL}) {
            CAPTURE(base, charge);
            const uint32_t c = cost_limit(charge, base, most);
            CHECK(c >= base);  // a direct path is never too expensive
            CHECK(search_charge(c + 1, base, most) > charge);
            if (c > base) CHECK(search_charge(c, base, most) <= charge);
        }
    CHECK(cost_limit(most, 1000, most) == kNoCost - 1);
}

TEST_CASE("search contract: the charge of a path follows its length and not its price", "[search_contract]") {
    using namespace kr::detail;
    CHECK(path_charge(0, 40000) == 0);
    CHECK(path_charge(1, 40000) == 1);
    CHECK(path_charge(100, 40000) == 100 + 2500);
    CHECK(path_charge(1000, 40000) == 40000);  // not more than the window
    CHECK(path_charge(1'000'000'000, 1LL << 40) == 1LL << 40);
    // One shared cell of the second chance: the old charge was the full window.
    CHECK(search_charge(1100 * kUnitsPerCell, 100 * kUnitsPerCell, 40000) == 40000);
}

// A wall on the top layer closes the board from edge to edge, so the one path has two vias. The price
// of a via then changes the price of the path, but not its length.
TEST_CASE("search contract: a search is charged by the length of its path", "[search_contract]") {
    BoardSpec s;
    s.w = 14000;
    s.h = 8000;
    s.width = 200;
    s.comps = {{"SMD1", "U1", 4000, 4000}, {"SMD1", "U2", 10000, 4000}};
    s.nets = {{"N1", {"U1-1", "U2-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  6800 0  7200 0  7200 8000  6800 8000  6800 0))\n";
    const Board b = read_dsn(make_dsn(s));
    for (SearchContract rule : {SearchContract::Index, SearchContract::Straight}) {
        CAPTURE(static_cast<int>(rule));
        RouterOptions o = contract_options(rule);
        o.grid_um = 100;
        o.bend_cost = 0.0;
        o.cleanup = false;
        o.via_cost = 10;
        const RouteResult cheap = route_board(b, o);
        o.via_cost = 300;
        const RouteResult dear = route_board(b, o);
        for (const RouteResult* r : {&cheap, &dear}) {
            REQUIRE(r->connections_routed == 1);
            REQUIRE(via_count(*r) == 2);
            REQUIRE(r->searches == 1);
        }
        REQUIRE(session_of(b, dear) == session_of(b, cheap));
        CHECK(dear.expansions == cheap.expansions);
        // The path has the start cell, one cell for each step and one cell for each via.
        CHECK(cheap.expansions == detail::path_charge(1 + track_steps(cheap) + 2, 1LL << 40));
    }
}

// The default search counts the cells that it expands. Each cell of its path is one of them.
TEST_CASE("search contract: the default search has no charge", "[search_contract]") {
    BoardSpec s;
    s.w = 8000;
    s.h = 6000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.comps = {{"SMD1", "U1", 2500, 3000}, {"SMD1", "U2", 5500, 3000}};
    s.nets = {{"N1", {"U1-1", "U2-1"}}};
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = contract_options(SearchContract::Off);
    o.grid_um = 100;
    o.cleanup = false;
    const RouteResult r = route_board(b, o);
    REQUIRE(r.connections_routed == 1);
    REQUIRE(r.searches == 1);
    CHECK(r.expansions >= 1 + track_steps(r));
    CHECK(r.expansions <= 80 * 60);  // not more than the cells of the board
    CHECK(r.work.contract_nodes == 0);
}

TEST_CASE("search contract: the heaps show the key that they pop next", "[search_contract][heap]") {
    std::mt19937 rng(7);
    detail::QuadHeap q;
    detail::RadixHeap r;
    uint64_t last = 0;
    for (int i = 0; i < 4000; ++i) {
        const uint64_t key = last + (static_cast<uint64_t>(rng() % 5) << 32) + rng() % 100;
        q.push(key);
        r.push(key);
        if (i % 3 == 0) {
            const uint64_t next = q.top();
            REQUIRE(r.top() == next);
            REQUIRE(q.pop() == next);
            REQUIRE(r.pop() == next);
            last = next;
        }
    }
    while (!q.empty()) {
        REQUIRE(r.top() == q.top());
        REQUIRE(r.pop() == q.pop());
    }
    CHECK(r.empty());
}

TEST_CASE("search contract: one path of many with the least cost", "[search_contract]") {
    const Board b = open_board();
    RouterOptions o = contract_options(SearchContract::Index);
    o.bend_cost = 0.0;
    o.layer_direction_cost = 0.0;
    o.cleanup = false;
    o.heuristic_stage2_trigger = 64;
    RouterOptions off = o;
    off.search_contract = SearchContract::Off;
    const RouteResult today = route_board(b, off);
    REQUIRE(today.connections_routed == 1);
    CHECK(today.work.contract_nodes == 0);
    CHECK(today.expansions > 0);

    const RouteResult index = check_one_result(b, o);
    o.search_contract = SearchContract::Straight;
    const RouteResult straight = check_one_result(b, o);
    for (const RouteResult* r : {&index, &straight}) {
        REQUIRE(r->connections_routed == 1);
        CHECK(wire_length(*r) == Catch::Approx(wire_length(today)).epsilon(1e-3));
    }
    CHECK(bends(straight) <= bends(index));
}

TEST_CASE("search contract: the smallest index puts the horizontal steps next to the target", "[search_contract]") {
    // Each pad has one terminal. Ten horizontal and ten diagonal steps give 184756 shortest paths.
    // From the lower left target, the cell to the right has a smaller index than the one above it.
    BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.extra_library = "    (image Point (pin Tiny 1 0 0))\n    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
    s.comps = {{"Point", "U1", 2500, 2500}, {"Point", "U2", 4500, 3500}};
    s.nets = {{"N1", {"U1-1", "U2-1"}}};
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = contract_options(SearchContract::Index);
    o.grid_um = 100;
    o.bend_cost = 0;
    o.cleanup = false;
    const RouteResult r = check_one_result(b, o);
    REQUIRE(r.connections_routed == 1);
    REQUIRE(r.nets.at(0).wires.size() == 1);
    const auto& points = r.nets[0].wires[0].pts;
    REQUIRE(points.size() == 3);
    CHECK(points[0].x == 4500);
    CHECK(points[0].y == 3500);
    CHECK(points[1].x == 3500);
    CHECK(points[1].y == 2500);
    CHECK(points[2].x == 2500);
    CHECK(points[2].y == 2500);
    CHECK(r.expansions == detail::path_charge(21, 1000));
}

TEST_CASE("search contract: a full board has one result for each tie rule", "[search_contract]") {
    const Board b = busy_board();
    for (SearchContract rule : {SearchContract::Index, SearchContract::Straight}) {
        for (long long fine : {-1LL, 48LL}) {  // the usual trigger of the fine distances, and an early one
            CAPTURE(static_cast<int>(rule), fine);
            RouterOptions o = contract_options(rule);
            o.heuristic_stage2_trigger = fine;
            const RouteResult r = check_one_result(b, o);
            CHECK(r.connections == 6);
            CHECK(r.connections_routed == 5);  // BOXED has no path
            CHECK(via_count(r) > 0);
        }
    }
}

TEST_CASE("search contract: the coarse corridor of a large window has one result", "[search_contract]") {
    BoardSpec s;
    s.w = 27000;
    s.h = 21000;
    s.width = 200;
    s.comps = {{"SMD1", "U1", 2500, 2500}, {"SMD1", "U2", 24500, 18500}, {"SMD1", "U3", 2500, 18500}, {"SMD1", "U4", 24500, 2500}};
    s.nets = {{"N1", {"U1-1", "U2-1"}}, {"N2", {"U3-1", "U4-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  12000 3000  14000 3000  14000 18000  12000 18000  12000 3000))\n";
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = contract_options(SearchContract::Index);
    o.grid_um = 40;
    const RouteResult r = check_one_result(b, o);
    CHECK(r.connections_routed == 2);
    long long coarse = 0;
    for (const auto& ph : r.phases) coarse += ph.coarse_expansions;
    CHECK(coarse > 0);
    bool hit = false;  // a corridor gave a path; without one, the router uses the whole window
    for (const std::string& note : r.notes)
        hit |= note.starts_with("coarse-grid corridors: ") && !note.starts_with("coarse-grid corridors: 0 ");
    CHECK(hit);
}

TEST_CASE("search contract: a saturated via cannot join the two layers of a corridor", "[search_contract]") {
    BoardSpec s;
    s.w = s.h = 21000;
    s.width = 200;
    s.extra_library = "    (image Back (pin BT 1 0 0))\n    (padstack BT (shape (circle B.Cu 60)) (attach off))\n";
    s.comps = {{"SMD1", "U1", 2500, 2500}, {"Back", "U2", 18500, 18500}};
    s.nets = {{"N1", {"U1-1", "U2-1"}}};
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = contract_options(SearchContract::Index);
    o.grid_um = 40;
    o.max_iterations = 1;
    o.repair_rounds = 0;
    // Even on the coarse grid, a via costs more than the largest finite label.
    o.via_cost = 800000000;
    const RouteResult r = check_one_result(b, o);
    REQUIRE(r.connections == 1);
    CHECK(r.connections_routed == 0);
    CHECK(r.nets.at(0).wires.empty());
    CHECK(via_count(r) == 0);
    long long coarse = 0;
    for (const auto& ph : r.phases) coarse += ph.coarse_expansions;
    CHECK(coarse > 0);

    o.via_cost = 10;
    const RouteResult finite = route_board(b, o);
    REQUIRE(finite.connections_routed == 1);
    CHECK(via_count(finite) == 1);
    check_sound(b, finite, o);
}

TEST_CASE("search contract: the test switches do nothing when it is off", "[search_contract]") {
    const Board b = busy_board();
    RouterOptions o = contract_options(SearchContract::Off);
    o.threads = 4;
    const RouteResult a = route_board(b, o);
    o.contract_no_bound = o.contract_reverse_heap = true;
    const RouteResult c = route_board(b, o);
    CHECK(session_of(b, a) == session_of(b, c));
    CHECK(a.expansions == c.expansions);
    CHECK(a.expansions >= track_steps(a));  // each cell of a path was expanded
    CHECK(c.work.contract_nodes == 0);
}

TEST_CASE("search contract: parallel A* and the heuristic weight have no effect", "[search_contract]") {
    const Board b = busy_board();
    RouterOptions o = contract_options(SearchContract::Index);
    o.threads = 4;
    const RouteResult a = route_board(b, o);
    o.parallel_astar = true;
    o.astar_weight = 1.5;
    const RouteResult c = route_board(b, o);
    CHECK(session_of(b, a) == session_of(b, c));
}

TEST_CASE("search contract: anisotropic and Chebyshev integer bounds stay consistent", "[search_contract]") {
    using namespace kr::detail;

    // Clamp extreme triples so every 8-way step satisfies triangle inequality.
    uint32_t ch = 400u, cv = 128u, cd = 190u;
    clamp_aniso_units(ch, cv, cd);
    CHECK(ch == 190u);
    CHECK(cv == 128u);
    CHECK(cd == 190u);

    uint32_t ch2 = 128u, cv2 = 141u, cd2 = 500u;
    clamp_aniso_units(ch2, cv2, cd2);
    CHECK(ch2 == 128u);
    CHECK(cv2 == 141u);
    CHECK(cd2 == 269u);

    // Check distances and saturation boundaries.
    CHECK(aniso_box_octile_units(5, 5, 5, 5, 10, 10, 128u, 141u, 190u) == 0u);
    CHECK(aniso_box_octile_units(3, 5, 5, 5, 10, 10, 128u, 141u, 190u) == 256u);
    CHECK(aniso_box_octile_units(5, 3, 5, 5, 10, 10, 128u, 141u, 190u) == 282u);
    CHECK(aniso_box_octile_units(2, 4, 5, 5, 10, 10, 128u, 141u, 190u) == 2u * 128u + 190u);
    CHECK(aniso_box_octile_units(0, 0, 50000000, 0, 50000000, 0, 128u, 141u, 190u) == kNoCost - 1);
    CHECK(box_chebyshev_units(5, 5, 5, 5, 10, 10, 128u) == 0u);
    CHECK(box_chebyshev_units(2, 4, 5, 5, 10, 10, 128u) == 3u * 128u);
    CHECK(box_chebyshev_units(2, 4, 5, 5, 10, 10, 0u) == 0u);
    CHECK(box_chebyshev_units(0, 0, 50000000, 0, 50000000, 0, 128u) == kNoCost - 1);

    // Verify 8-way consistency on every neighbor for anisotropic step costs.
    const uint32_t ah = 128u, av = 141u, ad = 190u;
    for (int y = 0; y <= 10; ++y) {
        for (int x = 0; x <= 10; ++x) {
            const uint32_t h0 = aniso_box_octile_units(x, y, 4, 4, 6, 6, ah, av, ad);
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const uint32_t step = (dx != 0 && dy != 0) ? ad : (dx != 0 ? ah : av);
                    const uint32_t h1 = aniso_box_octile_units(x + dx, y + dy, 4, 4, 6, 6, ah, av, ad);
                    REQUIRE(h0 <= add_cost(h1, step));
                    REQUIRE(h1 <= add_cost(h0, step));
                }
            }
        }
    }

    // Strict monotonic reuse guard rejects overlays and forbid-bar changes.
    MonotonicHeurKey cached;
    cached.net = 1;
    cached.rx0 = 0;
    cached.ry0 = 0;
    cached.rx1 = 20;
    cached.ry1 = 20;
    cached.goal_hash = 42;
    cached.pres = 1.0f;
    cached.via_cost = 10.0;
    MonotonicHeurKey cur = cached;
    cur.rx0 = 2;
    cur.rx1 = 18;
    cur.pres = 2.0f;
    CHECK(can_reuse_monotonic_contract(cur, cached, true, 100u, 200u));
    cur.in_overlay = true;
    CHECK_FALSE(can_reuse_monotonic_contract(cur, cached, true, 100u, 200u));
    cur.in_overlay = false;
    cached.forbid_on = true;
    cached.forbid_gen = 3;
    cached.forbid_bars = 1;
    cur.forbid_on = true;
    cur.forbid_gen = 3;
    cur.forbid_bars = 2;
    CHECK_FALSE(can_reuse_monotonic_contract(cur, cached, true, 100u, 200u));
    cur.forbid_bars = 1;
    CHECK(can_reuse_monotonic_contract(cur, cached, true, 100u, 200u));
    // Fine-stage contract reuse also preserves item 580 source-hash and hard-margin guards.
    CHECK_FALSE(can_reuse_monotonic_contract(cur, cached, true, 100u, 200u, true));
    CHECK(can_reuse_monotonic_contract(cur, cached, true, 100u, 100u, true));
    cached.use_margin = true;
    cur.use_margin = true;
    cur.hard = true;
    CHECK_FALSE(can_reuse_monotonic_contract(cur, cached, true, 100u, 100u, true));
}

TEST_CASE("search contract: 4-triangle coarse integer bound is consistent on every fine step", "[search_contract]") {
    using namespace kr::detail;
    const int nl = 2, nx = 25, ny = 15;
    const int layer_cells = nx * ny;
    auto enc = [&](int l, int x, int y) { return l * layer_cells + y * nx + x; };
    auto dec = [&](int n, int& l, int& x, int& y) {
        l = n / layer_cells;
        const int rem = n - l * layer_cells;
        y = rem / nx;
        x = rem - y * nx;
    };
    std::vector<std::array<float, 8>> dir_step(nl);
    for (int l = 0; l < nl; ++l) {
        for (int d = 0; d < 8; ++d) {
            const float len = (d & 1) ? kHeurSqrt2F : 1.0f;
            const bool against = (l == 0) ? (d == 2 || d == 6) : (d == 0 || d == 4);
            dir_step[l][d] = len * (1.0f + ((d & 1) ? 0.05f : (against ? 0.1f : 0.0f)));
        }
    }
    static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};

    auto verify_coarse_edges = [&](const CoarseTriangleHeuristic& ch, int rx0, int ry0, int rx1, int ry1,
                                   uint32_t no_track_layers, bool allow_vias, auto&& cell_pass, auto&& cell_via) {
        for (int l = 0; l < nl; ++l) {
            const bool tracks_ok = (no_track_layers & (1u << l)) == 0u;
            for (int y = ry0; y <= ry1; ++y) {
                for (int x = rx0; x <= rx1; ++x) {
                    const uint32_t hu = ch.lookup_units(l, x, y);
                    if (hu == kNoCost) continue;
                    if (tracks_ok) {
                        for (int d = 0; d < 8; ++d) {
                            const int vx = x + kDx[d], vy = y + kDy[d];
                            if (vx < rx0 || vx > rx1 || vy < ry0 || vy > ry1) continue;
                            const float wv = cell_pass(l, vx, vy);
                            if (!std::isfinite(wv)) continue;
                            const uint32_t hv = ch.lookup_units(l, vx, vy);
                            if (hv == kNoCost) continue;
                            const uint32_t w = cost_units(dir_step[l][d] * wv);
                            REQUIRE(hu <= add_cost(hv, w));
                        }
                    }
                    if (allow_vias) {
                        for (int lv = 0; lv < nl; ++lv) {
                            if (lv == l) continue;
                            const float vw = cell_via(lv, x, y);
                            if (!std::isfinite(vw)) continue;
                            const uint32_t hv = ch.lookup_units(lv, x, y);
                            if (hv == kNoCost) continue;
                            const uint32_t w = cost_units(vw);
                            REQUIRE(hu <= add_cost(hv, w));
                        }
                    }
                }
            }
        }
    };

    CoarseTriangleHeuristic ch;
    ch.init(nl, nx, ny);
    CHECK(ch.table_bytes() > 0u);

    // Case 1: clipped non-4-aligned window with wall, congestion band, and vias.
    {
        const int rx0 = 1, ry0 = 2, rx1 = 23, ry1 = 13;
        const std::vector<int> goals = {enc(0, 21, 7)};
        const std::vector<int> sources = {enc(0, 2, 7)};
        auto cell_pass = [&](int l, int x, int y) -> float {
            if (l == 0 && x >= 9 && x <= 14 && y >= 4 && y <= 11) return kHeurInf;
            if (l == 1 && x >= 11 && x <= 13) return 50.0f;
            return 1.0f;
        };
        auto cell_via = [&](int /*dest_l*/, int x, int /*y*/) -> float {
            return (x >= 9 && x <= 14) ? 200.0f : 8.0f;
        };
        auto eval_sq = [&](int l, int, int, int fx0, int fy0, int fx1, int fy1) -> float {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_pass(l, x, y));
            return best;
        };
        auto eval_via = [&](int dl, int, int, int fx0, int fy0, int fx1, int fy1) -> float {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_via(dl, x, y));
            return best;
        };

        for (long long max_exp : {0LL, 12LL}) {
            CAPTURE(max_exp);
            long long hexp = 0;
            REQUIRE(ch.build_units(goals, sources, rx0, ry0, rx1, ry1, 0u, true, 1.0f, 16.0f, dir_step, dec, eval_sq,
                                   eval_via, hexp, max_exp));
            CHECK(hexp > 0);
            CHECK(ch.lookup_units(0, 21, 7) == 0u);
            CHECK(ch.any_source_reachable(sources, dec));
            verify_coarse_edges(ch, rx0, ry0, rx1, ry1, 0u, true, cell_pass, cell_via);
        }

        // Early stop on max_f_u must set stopped_on_max_f() and keep every edge consistent.
        long long hexp = 0;
        REQUIRE(ch.build_units(goals, sources, rx0, ry0, rx1, ry1, 0u, true, 1.0f, 16.0f, dir_step, dec, eval_sq,
                               eval_via, hexp, 0LL, 1500u));
        CHECK(ch.stopped_on_max_f());
        CHECK(ch.stop_f_units() > 1500u);
        verify_coarse_edges(ch, rx0, ry0, rx1, ry1, 0u, true, cell_pass, cell_via);
    }

    // Case 2: sealed wall covering square X=3 ([12..16]) makes source unreachable and tests no_track_layers.
    {
        const std::vector<int> goals = {enc(0, 22, 7)};
        const std::vector<int> sources = {enc(0, 2, 7)};
        auto cell_pass = [&](int, int x, int) -> float { return (x >= 11 && x <= 17) ? kHeurInf : 1.0f; };
        auto cell_via = [&](int, int, int) -> float { return 8.0f; };
        auto eval_sq = [&](int l, int, int, int fx0, int fy0, int fx1, int fy1) -> float {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_pass(l, x, y));
            return best;
        };
        auto eval_via = [&](int dl, int, int, int fx0, int fy0, int fx1, int fy1) -> float {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_via(dl, x, y));
            return best;
        };
        long long hexp = 0;
        CHECK_FALSE(ch.build_units(goals, sources, 0, 0, nx - 1, ny - 1, 2u, true, 1.0f, 16.0f, dir_step, dec, eval_sq,
                                   eval_via, hexp));
        CHECK(ch.exhausted());
        CHECK_FALSE(ch.any_source_reachable(sources, dec));
        verify_coarse_edges(ch, 0, 0, nx - 1, ny - 1, 2u, true, cell_pass, cell_via);
    }

    // Case 3: 32-bit saturation never wraps around or falsely marks exhausted.
    {
        const std::vector<int> goals = {enc(0, 22, 7)};
        const std::vector<int> sources = {enc(0, 2, 7)};
        auto cell_pass = [&](int, int x, int) -> float { return (x >= 8 && x <= 20) ? 10000000.0f : 1.0f; };
        auto cell_via = [&](int, int, int) -> float { return kHeurInf; };
        auto eval_sq = [&](int l, int, int, int fx0, int fy0, int fx1, int fy1) -> float {
            float best = kHeurInf;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x) best = std::min(best, cell_pass(l, x, y));
            return best;
        };
        auto eval_via = [&](int, int, int, int, int, int, int) -> float { return kHeurInf; };
        long long hexp = 0;
        REQUIRE(ch.build_units(goals, sources, 0, 0, nx - 1, ny - 1, 0u, false, 1.0f, 16.0f, dir_step, dec, eval_sq,
                               eval_via, hexp));
        CHECK_FALSE(ch.exhausted());
        verify_coarse_edges(ch, 0, 0, nx - 1, ny - 1, 0u, false, cell_pass, cell_via);
    }
}

TEST_CASE("search contract: fine backward bound honors UnitsConfig and max_f_u", "[search_contract]") {
    using namespace kr::detail;
    const int nl = 2, nx = 20, ny = 12;
    const int layer_cells = nx * ny;
    auto enc = [&](int l, int x, int y) { return l * layer_cells + y * nx + x; };
    auto dec = [&](int n, int& l, int& x, int& y) {
        l = n / layer_cells;
        const int rem = n - l * layer_cells;
        y = rem / nx;
        x = rem - y * nx;
    };
    std::vector<std::array<float, 8>> dir_step(nl);
    for (int l = 0; l < nl; ++l) {
        for (int d = 0; d < 8; ++d) {
            const float len = (d & 1) ? kHeurSqrt2F : 1.0f;
            const bool against = (l == 0) ? (d == 2 || d == 6) : (d == 0 || d == 4);
            dir_step[l][d] = len * (1.0f + ((d & 1) ? 0.05f : (against ? 0.1f : 0.0f)));
        }
    }
    const std::vector<int> goals = {enc(0, 18, 6)};
    const std::vector<int> sources = {enc(0, 1, 6)};
    auto pass_cost = [](int, int, int x, int) -> float { return (x >= 8 && x <= 11) ? 20.0f : 1.0f; };
    auto edge_ok = [](int, int, int, int, int, int, int, int) { return true; };
    auto via_cost = [](int, int, int, int) -> float { return 10.0f; };
    FineBackwardHeuristic::UnitsConfig cfg{128u, 128u, 190u, 2200u};

    for (bool flat : {true, false}) {
        CAPTURE(flat);
        FineBackwardHeuristic fh;
        fh.init(nl, nx, ny, flat);
        long long hexp = 0;
        REQUIRE(fh.build_units(goals, sources, 0, 0, nx - 1, ny - 1, 0u, true, 1.0f, 16.0f, dir_step, dec, pass_cost,
                               edge_ok, via_cost, hexp, 0LL, cfg));
        CHECK(fh.stopped_on_max_f());
        CHECK(fh.stop_f_units() > 2200u);
        CHECK_FALSE(fh.exhausted());
        // Verify settled and unsettled lookup consistency on every planar step.
        static constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
        static constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
        for (int l = 0; l < nl; ++l) {
            for (int y = 0; y < ny; ++y) {
                for (int x = 0; x < nx; ++x) {
                    const uint32_t hu = fh.lookup_units(l, x, y);
                    for (int d = 0; d < 8; ++d) {
                        const int vx = x + kDx[d], vy = y + kDy[d];
                        if (vx < 0 || vx >= nx || vy < 0 || vy >= ny) continue;
                        const uint32_t hv = fh.lookup_units(l, vx, vy);
                        const uint32_t w = cost_units(dir_step[l][d] * pass_cost(0, l, vx, vy));
                        REQUIRE(hu <= add_cost(hv, w));
                    }
                }
            }
        }
    }
}

TEST_CASE("search contract: two-stage coarse and fine bounds keep 1t, 4t, and 16t work equal", "[search_contract]") {
    const Board b = busy_board();
    RouterOptions o = contract_options(SearchContract::Straight);
    o.heuristic_trigger = 16;
    o.heuristic_stage2_trigger = 48;

    const RouteResult ref = check_one_result(b, o);
    CHECK(ref.connections == 6);
    CHECK(ref.connections_routed == 5);
    check_sound(b, ref, o);

    // Coarse Stage 1 alone (Stage 2 off) must still give the exact same session and charge.
    RouterOptions coarse_only = o;
    coarse_only.heuristic_stage2_trigger = 0;
    const RouteResult co = check_one_result(b, coarse_only);
    CHECK(session_of(b, co) == session_of(b, ref));
    CHECK(co.expansions == ref.expansions);
    CHECK(co.searches == ref.searches);
}
