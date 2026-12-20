// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit tests for route_connection's tree scan and near-tree selection (step S2):
// exact node order, exact d <= dmin * 1.5 + 40 cut-off, forward/backward decision boundaries,
// early exit on known_tb, scratch reuse without reallocation, and multi-thread determinism.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using namespace kr::grid_router;
using krtest::BoardSpec;
using krtest::NetDef;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

struct RefPlan {
    Box tb;
    Box sb;
    std::vector<int> near_tree;
    bool forward = true;
};

// Naive 3-scan reference matching the original route_connection logic line for line.
template <class DecodeXY>
RefPlan reference_plan(const Box& pbox, const std::vector<int>& tree, DecodeXY&& decode_xy) {
    auto dist_to_pad = [&](int n) {
        int x, y;
        decode_xy(n, x, y);
        const double xd = static_cast<double>(x), yd = static_cast<double>(y);
        const double dx = std::max(0.0, std::max(pbox.x0 - xd, xd - pbox.x1));
        const double dy = std::max(0.0, std::max(pbox.y0 - yd, yd - pbox.y1));
        return std::max(dx, dy) + (kSqrt2 - 1) * std::min(dx, dy);
    };
    RefPlan out;
    double dmin = 1e300;
    for (int n : tree) dmin = std::min(dmin, dist_to_pad(n));
    out.sb = pbox;
    for (int n : tree) {
        if (dist_to_pad(n) <= dmin * 1.5 + 40) {
            out.near_tree.push_back(n);
            int x, y;
            decode_xy(n, x, y);
            out.sb.add(Vec2{static_cast<double>(x), static_cast<double>(y)});
        }
    }
    for (int n : tree) {
        int x, y;
        decode_xy(n, x, y);
        out.tb.add(Vec2{static_cast<double>(x), static_cast<double>(y)});
    }
    const double box_d =
        std::max({0.0, out.tb.x0 - pbox.x1, pbox.x0 - out.tb.x1, out.tb.y0 - pbox.y1, pbox.y0 - out.tb.y1});
    out.forward = box_d >= 0.5 * dmin || dmin < 80;
    return out;
}

bool boxes_equal(const Box& a, const Box& b) {
    return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
}

int pack_xy(int x, int y, int nx) { return y * nx + x; }

std::string session_text(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "s2", "s2.dsn");
    return os.str();
}

}  // namespace

TEST_CASE("route_connection: plan_connection_tree keeps exact node order and exact cut-off", "[route-connection]") {
    constexpr int kNx = 2000;
    auto decode_xy = [](int n, int& x, int& y) {
        x = n % kNx;
        y = n / kNx;
    };

    Box pbox;
    pbox.add(Vec2{500.0, 500.0});

    // Build an unsorted sprawling tree enclosing pbox (box_d == 0) with dmin = 100.0 -> cutoff = 190.0.
    // Includes exact cutoff (190), just over cutoff (191), diagonal near cutoff
    // (dx=134, dy=134 -> 189.504... <= 190; dx=135, dy=134 -> 190.504... > 190),
    // far corners, and duplicate node ids to test order preservation.
    const std::vector<int> tree = {
        pack_xy(500 + 300, 500 + 300, kNx),  // far corner (excluded)
        pack_xy(500 - 190, 500, kNx),        // exact cutoff = 190.0 (included)
        pack_xy(500 + 191, 500, kNx),        // 191.0 > 190.0 (excluded)
        pack_xy(500 + 134, 500 + 134, kNx),  // 189.5046... <= 190.0 (included)
        pack_xy(500 + 135, 500 + 134, kNx),  // 190.5046... > 190.0 (excluded)
        pack_xy(500 - 300, 500 - 300, kNx),  // far corner (excluded)
        pack_xy(500, 500 + 100, kNx),        // dmin = 100.0 (included)
        pack_xy(500 - 190, 500, kNx),        // duplicate at exact cutoff (included in order)
        pack_xy(500, 500 - 190, kNx),        // exact cutoff = 190.0 (included)
        pack_xy(500, 500 - 191, kNx),        // 191.0 > 190.0 (excluded)
    };

    const RefPlan ref = reference_plan(pbox, tree, decode_xy);
    REQUIRE_FALSE(ref.forward);
    REQUIRE(ref.near_tree.size() == 5);

    std::vector<double> dist_scratch;
    std::vector<int> near_tree;

    for (bool supply_tb : {false, true}) {
        std::size_t decode_calls = 0;
        auto counting_decode = [&](int n, int& x, int& y) {
            ++decode_calls;
            decode_xy(n, x, y);
        };
        const TreePlan got =
            plan_connection_tree(pbox, tree, counting_decode, supply_tb ? &ref.tb : nullptr, dist_scratch, near_tree);
        CHECK_FALSE(got.forward);
        CHECK(boxes_equal(got.tb, ref.tb));
        CHECK(boxes_equal(got.sb, ref.sb));
        CHECK(near_tree == ref.near_tree);
        // One decode per tree node during the distance scan plus one per selected near node.
        CHECK(decode_calls == tree.size() + ref.near_tree.size());
    }
}

TEST_CASE("route_connection: forward decision boundaries and early exit", "[route-connection]") {
    constexpr int kNx = 2000;
    auto decode_xy = [](int n, int& x, int& y) {
        x = n % kNx;
        y = n / kNx;
    };

    Box pbox;
    pbox.add(Vec2{500.0, 500.0});
    std::vector<double> dist_scratch;
    std::vector<int> near_tree;

    SECTION("dmin == 80 with box_d == 0 stays backward; dmin == 79 goes forward") {
        std::vector<int> tree = {
            pack_xy(200, 200, kNx),
            pack_xy(800, 800, kNx),
            pack_xy(580, 500, kNx),  // d == 80.0 exactly
        };
        const RefPlan ref80 = reference_plan(pbox, tree, decode_xy);
        REQUIRE_FALSE(ref80.forward);
        const TreePlan got80 = plan_connection_tree(pbox, tree, decode_xy, &ref80.tb, dist_scratch, near_tree);
        CHECK_FALSE(got80.forward);
        CHECK(near_tree == ref80.near_tree);
        CHECK(boxes_equal(got80.sb, ref80.sb));

        tree.push_back(pack_xy(579, 500, kNx));  // d == 79.0 < 80.0
        const RefPlan ref79 = reference_plan(pbox, tree, decode_xy);
        REQUIRE(ref79.forward);
        std::size_t decode_calls = 0;
        const TreePlan got79 = plan_connection_tree(
            pbox, tree,
            [&](int n, int& x, int& y) {
                ++decode_calls;
                decode_xy(n, x, y);
            },
            &ref79.tb, dist_scratch, near_tree);
        CHECK(got79.forward);
        CHECK(boxes_equal(got79.tb, ref79.tb));
        // tree.back() triggered d < 80 immediately on the first checked node.
        CHECK(decode_calls == 1);
        CHECK(dist_scratch.empty());

        // Without known_tb, d < 80 still returns forward == true and computes the exact full tb.
        decode_calls = 0;
        const TreePlan got79_notb = plan_connection_tree(
            pbox, tree,
            [&](int n, int& x, int& y) {
                ++decode_calls;
                decode_xy(n, x, y);
            },
            nullptr, dist_scratch, near_tree);
        CHECK(got79_notb.forward);
        CHECK(boxes_equal(got79_notb.tb, ref79.tb));
        CHECK(decode_calls == tree.size());
        CHECK(dist_scratch.empty());
    }

    SECTION("box_d >= 0.5 * dmin boundary and early exit on long tree") {
        // Tree spans x in [600, 900], y in [500, 800] -> box_d = 100.
        // With a node at (700, 500): d = 200, 0.5 * d = 100 == box_d -> forward!
        std::vector<int> tree;
        for (int i = 0; i < 2000; ++i) tree.push_back(pack_xy(900 - (i % 100), 800 - (i / 100), kNx));
        tree.push_back(pack_xy(600, 800, kNx));
        tree.push_back(pack_xy(700, 500, kNx));  // d = 200, 0.5*d = 100 == box_d (at back)
        const RefPlan ref = reference_plan(pbox, tree, decode_xy);
        REQUIRE(ref.forward);

        std::size_t decode_calls = 0;
        const TreePlan got = plan_connection_tree(
            pbox, tree,
            [&](int n, int& x, int& y) {
                ++decode_calls;
                decode_xy(n, x, y);
            },
            &ref.tb, dist_scratch, near_tree);
        CHECK(got.forward);
        CHECK(boxes_equal(got.tb, ref.tb));
        CHECK(decode_calls == 1);
        CHECK(dist_scratch.empty());

        // Now shift tree so box_d = 99 < 0.5 * dmin (dmin = 200) -> backward.
        std::vector<int> back_tree = {
            pack_xy(599, 800, kNx),  // x0 = 599 -> box_d = 99, d = 300 + (sqrt2-1)*99
            pack_xy(700, 500, kNx),  // d = 200 -> 0.5 * dmin = 100 > 99 -> backward
        };
        const RefPlan ref_b = reference_plan(pbox, back_tree, decode_xy);
        REQUIRE_FALSE(ref_b.forward);
        const TreePlan got_b = plan_connection_tree(pbox, back_tree, decode_xy, &ref_b.tb, dist_scratch, near_tree);
        CHECK_FALSE(got_b.forward);
        CHECK(near_tree == ref_b.near_tree);
        CHECK(boxes_equal(got_b.sb, ref_b.sb));
    }

    SECTION("empty tree and empty pad box match reference") {
        std::vector<int> empty_tree;
        const RefPlan ref_e = reference_plan(pbox, empty_tree, decode_xy);
        const TreePlan got_e = plan_connection_tree(pbox, empty_tree, decode_xy, nullptr, dist_scratch, near_tree);
        CHECK(got_e.forward == ref_e.forward);
        CHECK(boxes_equal(got_e.tb, ref_e.tb));

        Box empty_pbox;
        std::vector<int> small_tree = {pack_xy(10, 20, kNx), pack_xy(30, 40, kNx)};
        const RefPlan ref_ep = reference_plan(empty_pbox, small_tree, decode_xy);
        const TreePlan got_ep = plan_connection_tree(empty_pbox, small_tree, decode_xy, &ref_ep.tb, dist_scratch, near_tree);
        CHECK(got_ep.forward == ref_ep.forward);
        CHECK(boxes_equal(got_ep.tb, ref_ep.tb));
    }
}

TEST_CASE("route_connection: randomized long-tree and small-net parity plus scratch reuse", "[route-connection]") {
    constexpr int kNx = 4000;
    auto decode_xy = [](int n, int& x, int& y) {
        x = n % kNx;
        y = n / kNx;
    };

    std::mt19937 rng(0x52c2cafeu);
    std::vector<double> dist_scratch;
    std::vector<int> near_tree;
    dist_scratch.reserve(4096);
    near_tree.reserve(4096);
    const double* const dist_ptr0 = dist_scratch.data();
    const int* const near_ptr0 = near_tree.data();

    int n_forward = 0, n_backward = 0;
    const int sizes[] = {1, 2, 5, 17, 64, 300, 1500, 3500};
    for (int trial = 0; trial < 160; ++trial) {
        const int sz = sizes[trial % (sizeof(sizes) / sizeof(sizes[0]))];
        const bool sprawling = (trial % 3) != 0;
        Box pbox;
        const int px = static_cast<int>(rng() % 1000) + 1000;
        const int py = static_cast<int>(rng() % 1000) + 1000;
        pbox.add(Vec2{static_cast<double>(px), static_cast<double>(py)});
        pbox.add(Vec2{static_cast<double>(px + static_cast<int>(rng() % 6)),
                      static_cast<double>(py + static_cast<int>(rng() % 6))});

        std::vector<int> tree;
        tree.reserve(static_cast<std::size_t>(sz));
        for (int i = 0; i < sz; ++i) {
            int x, y;
            if (sprawling) {
                // Place nodes on a ring around pbox so some trials are backward (dmin >= 80, box_d == 0).
                const int ring = (trial % 2 == 0) ? 140 : 50;
                const int side = static_cast<int>(rng() % 4);
                const int off = static_cast<int>(rng() % (2 * ring + 1)) - ring;
                if (side == 0) {
                    x = px - ring;
                    y = py + off;
                } else if (side == 1) {
                    x = px + ring;
                    y = py + off;
                } else if (side == 2) {
                    x = px + off;
                    y = py - ring;
                } else {
                    x = px + off;
                    y = py + ring;
                }
            } else {
                const int ox = static_cast<int>(rng() % 400) + 200;
                const int oy = static_cast<int>(rng() % 400) + 200;
                x = px + ox;
                y = py + oy;
            }
            tree.push_back(pack_xy(x, y, kNx));
        }

        const RefPlan ref = reference_plan(pbox, tree, decode_xy);
        const bool use_tb = (trial % 2) == 0;
        const TreePlan got =
            plan_connection_tree(pbox, tree, decode_xy, use_tb ? &ref.tb : nullptr, dist_scratch, near_tree);
        REQUIRE(got.forward == ref.forward);
        REQUIRE(boxes_equal(got.tb, ref.tb));
        if (got.forward) {
            ++n_forward;
        } else {
            ++n_backward;
            REQUIRE(near_tree == ref.near_tree);
            REQUIRE(boxes_equal(got.sb, ref.sb));
        }
    }
    CHECK(n_forward > 0);
    CHECK(n_backward > 0);
    // Scratch buffers were reused across all 160 calls without reallocating.
    CHECK(dist_scratch.data() == dist_ptr0);
    CHECK(near_tree.data() == near_ptr0);
}

TEST_CASE("route_connection: end-to-end mixed forward/backward net and multi-thread determinism", "[route-connection]") {
    // An 18-pad sprawling power/GND ring plus interior pads (exercising forward -> backward -> forward
    // transitions and incremental goal_synced state) alongside 2-pin and 4-pin crossing signal nets.
    BoardSpec s;
    s.layers = 2;
    s.w = 60000;
    s.h = 44000;
    const double cx = 30000, cy = 22000, half = 12000;
    NetDef gnd{"GND", {}};
    int idx = 0;
    for (int k = 0; k < 4; ++k) {
        const std::string r0 = "G" + std::to_string(idx++);
        const std::string r1 = "G" + std::to_string(idx++);
        const std::string r2 = "G" + std::to_string(idx++);
        const std::string r3 = "G" + std::to_string(idx++);
        s.comps.push_back({"TP1", r0, cx - half + k * (half / 2), cy - half});
        s.comps.push_back({"TP1", r1, cx + half, cy - half + k * (half / 2)});
        s.comps.push_back({"TP1", r2, cx + half - k * (half / 2), cy + half});
        s.comps.push_back({"TP1", r3, cx - half, cy + half - k * (half / 2)});
        gnd.pins.push_back(r0 + "-1");
        gnd.pins.push_back(r1 + "-1");
        gnd.pins.push_back(r2 + "-1");
        gnd.pins.push_back(r3 + "-1");
    }
    // Center pad > 80 cells from the ring (triggers backward branch), plus a nearby sibling pad
    // that connects after it (triggers forward branch again after backward reset goal_synced).
    s.comps.push_back({"TP1", "GC1", cx, cy});
    s.comps.push_back({"TP1", "GC2", cx + 1800, cy});
    gnd.pins.push_back("GC1-1");
    gnd.pins.push_back("GC2-1");
    s.nets.push_back(gnd);

    // Small 2-pin and 4-pin nets routed alongside in parallel batches.
    for (int k = 0; k < 4; ++k) {
        const std::string a = "A" + std::to_string(k), b = "B" + std::to_string(k);
        s.comps.push_back({"TP1", a, 6000.0 + k * 3500, 4000.0});
        s.comps.push_back({"TP1", b, 42000.0 + k * 3500, 40000.0});
        s.nets.push_back({"S" + std::to_string(k), {a + "-1", b + "-1"}});
    }
    s.comps.push_back({"TP1", "Q0", 5000.0, 14000.0});
    s.comps.push_back({"TP1", "Q1", 5000.0, 20000.0});
    s.comps.push_back({"TP1", "Q2", 5000.0, 26000.0});
    s.comps.push_back({"TP1", "Q3", 5000.0, 32000.0});
    s.nets.push_back({"BUS4", {"Q0-1", "Q1-1", "Q2-1", "Q3-1"}});

    Board board = read_dsn(make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.grid_um = 100;

    o.threads = 1;
    RouteResult r1 = route_board(board, o);
    const std::string ses1 = session_text(board, r1);
    REQUIRE(r1.connections_routed == r1.connections);
    CHECK(verify_routes(board, r1, o).empty());
    for (std::size_t ni = 0; ni < r1.nets.size(); ++ni) {
        if (r1.nets[ni].complete()) CHECK(copper_connected(board, r1, static_cast<int>(ni)));
    }

    for (int threads : {2, 4}) {
        o.threads = threads;
        RouteResult rn = route_board(board, o);
        CHECK(rn.connections_routed == r1.connections_routed);
        CHECK(rn.expansions == r1.expansions);
        CHECK(rn.searches == r1.searches);
        CHECK(session_text(board, rn) == ses1);
    }
}
