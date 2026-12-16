// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit tests for fixed-tree Region-Based Net Decomposition (RND) and exact-clearance portals
// (plan item 81 / Step MC9, PR 1 of 2).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/rnd_tree.hpp"
#include "kr/router.hpp"
#include "route_checks.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::Comp;
using krtest::NetDef;
using krtest::make_dsn;

namespace {

// Helper: make a small 1-pin SMD pad image & padstack for dense clean fixtures.
std::string small_pad_lib(int layers) {
    std::ostringstream o;
    o << "    (image P1 (pin SmallPad 1 0 0))\n";
    o << "    (padstack SmallPad";
    for (int l = 0; l < layers; ++l) o << " (shape (circle " << krtest::layer_name(l, layers) << " 400))";
    o << " (attach off))\n";
    return o.str();
}

// Build a clean 2x2 or 4x2 multi-region board with local nets in every tile, crossing buses,
// and an optional keepout + cutout placed right on the central vertical cut seam.
Board make_multi_region_board(int cols, int rows, int layers, bool add_seam_obstacles, bool add_diagonal_nets) {
    const double tile_w = 20000.0;
    const double tile_h = 20000.0;
    BoardSpec s;
    s.w = cols * tile_w;
    s.h = rows * tile_h;
    s.layers = layers;
    s.width = 200.0;
    s.clearance = 200.0;
    s.extra_library = small_pad_lib(layers);

    int comp_id = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "U" + std::to_string(++comp_id);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // Add 4 local 2-pad nets inside each tile so Median cuts align cleanly along tile boundaries.
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const double bx = c * tile_w;
            const double by = r * tile_h;
            for (int k = 0; k < 4; ++k) {
                const double y = by + 2500.0 + k * 1400.0;
                const std::string p1 = add_pad(bx + 2500.0, y);
                const std::string p2 = add_pad(bx + 5500.0, y);
                s.nets.push_back({"LOC_" + std::to_string(r) + "_" + std::to_string(c) + "_" + std::to_string(k),
                                  {p1, p2}});
            }
        }
    }

    // Horizontal bus crossing every vertical seam between column c and c+1.
    for (int r = 0; r < rows; ++r) {
        const double by = r * tile_h;
        for (int c = 0; c + 1 < cols; ++c) {
            const double x_left = c * tile_w + 15000.0;
            const double x_right = (c + 1) * tile_w + 5000.0;
            for (int b = 0; b < 5; ++b) {
                const double y = by + 9500.0 + b * 1500.0;
                const std::string pa = add_pad(x_left, y);
                const std::string pb = add_pad(x_right, y);
                s.nets.push_back(
                    {"HBUS_" + std::to_string(r) + "_" + std::to_string(c) + "_" + std::to_string(b), {pa, pb}});
            }
        }
    }

    // Vertical bus crossing horizontal seams between row r and r+1.
    for (int r = 0; r + 1 < rows; ++r) {
        const double y_bot = r * tile_h + 17000.0;
        const double y_top = (r + 1) * tile_h + 2200.0;
        for (int c = 0; c < cols; ++c) {
            const double bx = c * tile_w;
            for (int b = 0; b < 3; ++b) {
                const double x = bx + 8000.0 + b * 1800.0;
                const std::string pa = add_pad(x, y_bot);
                const std::string pb = add_pad(x, y_top);
                s.nets.push_back(
                    {"VBUS_" + std::to_string(r) + "_" + std::to_string(c) + "_" + std::to_string(b), {pa, pb}});
            }
        }
    }

    // Diagonal multi-hop crossing across both X and Y seams (including a 4-way corner ray).
    if (add_diagonal_nets && cols >= 2 && rows >= 2) {
        const std::string p0 = add_pad(13000.0, 14000.0);
        const std::string p1 = add_pad(27000.0, 26000.0);
        s.nets.push_back({"DIAG_CORNER", {p0, p1}});

        // 3-terminal net spanning 3 tiles to exercise multi-terminal MST decomposition.
        const std::string m0 = add_pad(3000.0, 14500.0);
        const std::string m1 = add_pad(16000.0, 18000.0);
        const std::string m2 = add_pad(24000.0, 18000.0);
        s.nets.push_back({"MULTI3", {m0, m1, m2}});
    }

    Board b = read_dsn(make_dsn(s));
    if (add_seam_obstacles) {
        // Place a keepout right on the central vertical seam x = tile_w at y in [9000, 11800]
        // (blocking HBUS_0_0_0 and HBUS_0_0_1's ideal positions on layer 0 and all layers).
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = -1;
        ko.shape = Shape::rect(tile_w - 600.0, 9000.0, tile_w + 600.0, 11800.0);
        ko.name = "seam_keepout";
        b.keepouts.push_back(ko);

        // Place a board cutout right on the central vertical seam x = tile_w at y in [13200, 14800].
        b.cutouts.push_back(Shape::rect(tile_w - 500.0, 13200.0, tile_w + 500.0, 14800.0));
    }
    return b;
}

// Create a copy of `board` with `nets` reversed and every net's `pads` list reversed,
// updating `pad.net` indices to match.
Board permute_board_nets(const Board& src) {
    Board dst = src;
    const std::size_t n = src.nets.size();
    dst.nets.clear();
    dst.nets.reserve(n);
    std::vector<int> old_to_new(n, -1);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t old_i = n - 1 - i;
        old_to_new[old_i] = static_cast<int>(i);
        Net net = src.nets[old_i];
        std::reverse(net.pads.begin(), net.pads.end());
        dst.nets.push_back(std::move(net));
    }
    for (auto& pad : dst.pads) {
        if (pad.net >= 0 && pad.net < static_cast<int>(n)) pad.net = old_to_new[static_cast<std::size_t>(pad.net)];
    }
    return dst;
}

}  // namespace

TEST_CASE("rnd_tree: fixed-tree and portal determinism across repeats and permuted net order", "[rnd][rnd_tree]") {
    Board b = make_multi_region_board(2, 2, 4, /*add_seam_obstacles=*/true, /*add_diagonal_nets=*/true);
    Board b_perm = permute_board_nets(b);

    RouterOptions ropt;
    ropt.edge_clearance_um = 400.0;
    ropt.clearance_margin_um = 10.0;

    RndOptions rnd_opt;
    rnd_opt.force_enable = true;
    rnd_opt.max_depth = 2;
    rnd_opt.cut_strategy = RndCutStrategy::Median;

    const RndDecomposition d1 = decompose_board_rnd(b, ropt, rnd_opt);
    const RndDecomposition d2 = decompose_board_rnd(b, ropt, rnd_opt);
    const RndDecomposition dp = decompose_board_rnd(b_perm, ropt, rnd_opt);

    REQUIRE(d1.activated);
    REQUIRE(d2.activated);
    REQUIRE(dp.activated);
    CHECK(d1.tree.leaf_count == 4);
    CHECK(d1.tree.max_depth_reached == 2);
    CHECK(d1.tree.bottom_up_levels.size() == 3);  // leaves, depth-1 internal, root
    CHECK(d1.tree.bottom_up_levels.back() == std::vector<int>{0});
    CHECK(std::string(rnd_cut_axis_name(RndCutAxis::Vertical)) == "vertical");
    CHECK(std::string(rnd_cut_axis_name(RndCutAxis::Horizontal)) == "horizontal");
    CHECK(std::string(rnd_cut_axis_name(RndCutAxis::None)) == "none");

    // Repeated run and permuted-net run produce identical tree geometry, portals, and fragment assignments.
    REQUIRE(d1.tree.nodes.size() == d2.tree.nodes.size());
    REQUIRE(d1.tree.nodes.size() == dp.tree.nodes.size());
    for (std::size_t i = 0; i < d1.tree.nodes.size(); ++i) {
        CHECK(d1.tree.nodes[i].cut_axis == d2.tree.nodes[i].cut_axis);
        CHECK(d1.tree.nodes[i].cut_coord == d2.tree.nodes[i].cut_coord);
        CHECK(d1.tree.nodes[i].bbox.x0 == dp.tree.nodes[i].bbox.x0);
        CHECK(d1.tree.nodes[i].bbox.x1 == dp.tree.nodes[i].bbox.x1);
        CHECK(d1.tree.nodes[i].bbox.y0 == dp.tree.nodes[i].bbox.y0);
        CHECK(d1.tree.nodes[i].bbox.y1 == dp.tree.nodes[i].bbox.y1);
        CHECK(d1.tree.nodes[i].cut_axis == dp.tree.nodes[i].cut_axis);
        CHECK(d1.tree.nodes[i].cut_coord == dp.tree.nodes[i].cut_coord);
    }

    REQUIRE(d1.portals.size() == d2.portals.size());
    REQUIRE(d1.portals.size() == dp.portals.size());
    REQUIRE_FALSE(d1.portals.empty());
    for (std::size_t i = 0; i < d1.portals.size(); ++i) {
        CHECK(d1.portals[i].net_name == dp.portals[i].net_name);
        CHECK(d1.portals[i].layer == dp.portals[i].layer);
        CHECK(d1.portals[i].pos.x == dp.portals[i].pos.x);
        CHECK(d1.portals[i].pos.y == dp.portals[i].pos.y);
        CHECK(d1.portals[i].seam_node == dp.portals[i].seam_node);
        CHECK(d1.portals[i].left_leaf == dp.portals[i].left_leaf);
        CHECK(d1.portals[i].right_leaf == dp.portals[i].right_leaf);
    }

    REQUIRE(d1.fragments.size() == dp.fragments.size());
    for (std::size_t i = 0; i < d1.fragments.size(); ++i) {
        CHECK(d1.fragments[i].net_name == dp.fragments[i].net_name);
        CHECK(d1.fragments[i].leaf_id == dp.fragments[i].leaf_id);
        CHECK(d1.fragments[i].start.pos.x == dp.fragments[i].start.pos.x);
        CHECK(d1.fragments[i].start.pos.y == dp.fragments[i].start.pos.y);
        CHECK(d1.fragments[i].end.pos.x == dp.fragments[i].end.pos.x);
        CHECK(d1.fragments[i].end.pos.y == dp.fragments[i].end.pos.y);
    }

    CHECK(d1.stats.to_json() == dp.stats.to_json());
    CHECK(d1.stats.seam_inversions == 0);

    std::vector<std::string> errors;
    CHECK(verify_rnd_portals(b, d1, ropt, &errors));
    CHECK(errors.empty());
    CHECK(verify_rnd_portals(b_perm, dp, ropt, &errors));
    CHECK(errors.empty());

    // Midpoint cut strategy on 4x2 board with depth 3 yields 8 leaves cleanly.
    Board b42 = make_multi_region_board(4, 2, 4, /*add_seam_obstacles=*/true, /*add_diagonal_nets=*/true);
    RndOptions mp_opt;
    mp_opt.force_enable = true;
    mp_opt.max_depth = 3;
    mp_opt.cut_strategy = RndCutStrategy::Midpoint;
    const RndDecomposition d42 = decompose_board_rnd(b42, ropt, mp_opt);
    REQUIRE(d42.activated);
    CHECK(d42.tree.leaf_count == 8);
    CHECK(d42.stats.seam_inversions == 0);
    CHECK(verify_rnd_portals(b42, d42, ropt, &errors));
    CHECK(errors.empty());
}

TEST_CASE("rnd_tree: portals avoid seam obstacles/cutouts, honor layer alternation, and stitch into legal connected copper",
          "[rnd][rnd_tree]") {
    // 2x2 board with a keepout and cutout right on the vertical cut line, plus crossing buses.
    BoardSpec s;
    s.w = 40000.0;
    s.h = 30000.0;
    s.layers = 4;
    s.width = 200.0;
    s.clearance = 200.0;
    s.extra_library = small_pad_lib(4);

    // 4 horizontal bus nets crossing the vertical midline x = 20000 in the lower half,
    // and 2 vertical bus nets crossing the horizontal midline y = 15000 in the left/right halves.
    for (int i = 0; i < 4; ++i) {
        const double y = 4000.0 + i * 2500.0;  // 4000, 6500, 9000, 11500
        s.comps.push_back({"P1", "HL" + std::to_string(i), 8000.0, y});
        s.comps.push_back({"P1", "HR" + std::to_string(i), 32000.0, y});
        s.nets.push_back({"HNET_" + std::to_string(i), {"HL" + std::to_string(i) + "-1", "HR" + std::to_string(i) + "-1"}});
    }
    for (int i = 0; i < 2; ++i) {
        const double x = 10000.0 + i * 20000.0;  // 10000 (left), 30000 (right)
        s.comps.push_back({"P1", "VB" + std::to_string(i), x, 13000.0});
        s.comps.push_back({"P1", "VT" + std::to_string(i), x, 24000.0});
        s.nets.push_back({"VNET_" + std::to_string(i), {"VB" + std::to_string(i) + "-1", "VT" + std::to_string(i) + "-1"}});
    }

    Board b = read_dsn(make_dsn(s));
    // Place a keepout right on x = 20000 blocking y in [6000, 7200] (hits HNET_1's ideal y = 6500)
    // and a board cutout right on x = 20000 blocking y in [8600, 9400] (hits HNET_2's ideal y = 9000).
    Keepout ko;
    ko.kind = Keepout::Kind::All;
    ko.layer = -1;
    ko.shape = Shape::rect(19400.0, 6000.0, 20600.0, 7200.0);
    b.keepouts.push_back(ko);
    b.cutouts.push_back(Shape::rect(19500.0, 8600.0, 20500.0, 9400.0));

    RouterOptions ropt;
    ropt.edge_clearance_um = 400.0;
    ropt.clearance_margin_um = 10.0;

    RndOptions rnd_opt;
    rnd_opt.force_enable = true;
    rnd_opt.max_depth = 2;
    rnd_opt.cut_strategy = RndCutStrategy::Midpoint;

    const RndDecomposition decomp = decompose_board_rnd(b, ropt, rnd_opt);
    REQUIRE(decomp.activated);
    CHECK(decomp.tree.leaf_count == 4);
    CHECK(decomp.stats.split_connections == 6);
    CHECK(decomp.stats.fallback_direct_connections == 0);
    CHECK(decomp.stats.seam_inversions == 0);

    std::vector<std::string> portal_errors;
    REQUIRE(verify_rnd_portals(b, decomp, ropt, &portal_errors));
    CHECK(portal_errors.empty());

    // Check layer-direction alternation: vertical cut portals use even layer (0),
    // horizontal cut portals use odd layer (1).
    std::vector<const RndPortal*> vcut_portals;
    for (const auto& p : decomp.portals) {
        if (p.cut_axis == RndCutAxis::Vertical) {
            CHECK((p.layer % 2) == 0);
            vcut_portals.push_back(&p);
        } else {
            CHECK((p.layer % 2) == 1);
        }
    }
    // Check monotonic crossing order on the vertical cut seam (zero inversions) and exact spacing.
    std::sort(vcut_portals.begin(), vcut_portals.end(),
              [](const RndPortal* a, const RndPortal* b) { return a->ideal_coord < b->ideal_coord; });
    REQUIRE(vcut_portals.size() == 4);
    for (std::size_t i = 0; i + 1 < vcut_portals.size(); ++i) {
        CHECK(vcut_portals[i]->pos.y < vcut_portals[i + 1]->pos.y);
        const double need = 0.5 * vcut_portals[i]->width + 0.5 * vcut_portals[i + 1]->width +
                            std::max(vcut_portals[i]->clearance, vcut_portals[i + 1]->clearance);
        CHECK(norm(vcut_portals[i + 1]->pos - vcut_portals[i]->pos) >= need - 1e-3);
    }

    // Construct legal dogleg routes for every fragment meeting at its portal, deliberately
    // shuffling fragment order and injecting a duplicate via at one portal to verify deduplication.
    std::vector<RndFragmentRoute> froutes;
    for (const auto& frag : decomp.fragments) {
        RndFragmentRoute fr;
        fr.fragment_id = frag.id;
        fr.net = frag.net;
        fr.routed = true;

        const bool is_hnet = frag.net_name.rfind("HNET_", 0) == 0;
        const int portal_id = (frag.start.kind == RndTerminal::Kind::Portal) ? frag.start.portal_id : frag.end.portal_id;
        const RndPortal& p = decomp.portals[static_cast<std::size_t>(portal_id)];

        RoutedWire w;
        w.layer = p.layer;
        w.width = b.default_width;
        const Vec2 a = frag.start.pos;
        const Vec2 c = frag.end.pos;
        if (is_hnet) {
            // Route horizontally to a clean jog column away from seam obstacles, then vertically to portal.y.
            const double jog_x = (a.x < p.pos.x || c.x < p.pos.x) ? 14000.0 : 26000.0;
            if (frag.start.kind == RndTerminal::Kind::Pad) {
                w.pts = {a, {jog_x, a.y}, {jog_x, c.y}, c};
            } else {
                // Deliberately reverse segment orientation on the right side to exercise reverse-stitching.
                w.pts = {c, {jog_x, c.y}, {jog_x, a.y}, a};
            }
            // Inject a duplicate via at the portal on both halves of HNET_0 to test via deduplication.
            if (frag.net_name == "HNET_0") {
                fr.vias.push_back({0, p.pos});
            }
        } else {
            w.pts = {a, c};
        }
        fr.wires.push_back(std::move(w));
        froutes.push_back(std::move(fr));
    }

    // Reverse submission order to confirm stitch order-independence.
    std::vector<RndFragmentRoute> froutes_rev(froutes.rbegin(), froutes.rend());
    const RndStitchResult s1 = stitch_rnd_fragments(b, decomp, froutes);
    const RndStitchResult s2 = stitch_rnd_fragments(b, decomp, froutes_rev);

    CHECK(s1.fragments_merged == static_cast<int>(decomp.fragments.size()));
    CHECK(s1.portals_stitched == static_cast<int>(decomp.portals.size()));
    CHECK(s1.duplicate_vias_removed == 1);  // HNET_0 had 2 co-located portal vias -> merged to 1
    CHECK(s1.dangling_stubs_removed == 0);
    CHECK(s1.incomplete_portal_chains_dropped == 0);
    CHECK(s1.route_result.connections_routed == 6);
    CHECK(s1.route_result.nets_complete == 6);

    // Order-independent stitching produces identical wires and vias.
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        REQUIRE(s1.route_result.nets[ni].wires.size() == s2.route_result.nets[ni].wires.size());
        CHECK(s1.route_result.nets[ni].wires.size() == 1);  // stitched across portal into a single continuous polyline!
        CHECK(s1.route_result.nets[ni].vias.size() == s2.route_result.nets[ni].vias.size());
        CHECK(krtest::copper_connected(b, s1.route_result, static_cast<int>(ni)));
    }

    // Exact clearance verification must pass with ZERO violations!
    const auto violations = verify_routes(b, s1.route_result, ropt);
    CHECK(violations.empty());
}

TEST_CASE("rnd_tree: blocked seam falls back cleanly to DirectCrossRegion with zero illegal portals", "[rnd][rnd_tree]") {
    BoardSpec s;
    s.w = 24000.0;
    s.h = 12000.0;
    s.layers = 2;
    s.width = 250.0;
    s.clearance = 200.0;
    s.extra_library = small_pad_lib(2);

    // Two local nets (left & right) and two seam-crossing nets across x = 12000.
    s.comps = {
        {"P1", "L1", 3000.0, 3000.0}, {"P1", "L2", 5000.0, 3000.0},
        {"P1", "R1", 19000.0, 3000.0}, {"P1", "R2", 21000.0, 3000.0},
        {"P1", "C1A", 4000.0, 6000.0}, {"P1", "C1B", 20000.0, 6000.0},
        {"P1", "C2A", 4000.0, 9000.0}, {"P1", "C2B", 20000.0, 9000.0},
    };
    s.nets = {
        {"LOC_L", {"L1-1", "L2-1"}},
        {"LOC_R", {"R1-1", "R2-1"}},
        {"CROSS_1", {"C1A-1", "C1B-1"}},
        {"CROSS_2", {"C2A-1", "C2B-1"}},
    };
    Board b = read_dsn(make_dsn(s));

    // Completely block the entire vertical cut seam x = 12000 from y = 0 to y = 12000 on all layers!
    Keepout wall;
    wall.kind = Keepout::Kind::All;
    wall.layer = -1;
    wall.shape = Shape::rect(11200.0, 0.0, 12800.0, 12000.0);
    b.keepouts.push_back(wall);

    RouterOptions ropt;
    RndOptions rnd_opt;
    rnd_opt.force_enable = true;
    rnd_opt.max_depth = 1;
    rnd_opt.cut_strategy = RndCutStrategy::Midpoint;

    const RndDecomposition decomp = decompose_board_rnd(b, ropt, rnd_opt);
    REQUIRE(decomp.activated);
    CHECK(decomp.tree.leaf_count == 2);
    CHECK(decomp.portals.empty());
    CHECK(decomp.stats.split_connections == 0);
    CHECK(decomp.stats.fallback_direct_connections == 2);
    CHECK(decomp.stats.local_connections == 2);
    REQUIRE(decomp.node_direct_conns.size() == decomp.tree.nodes.size());
    CHECK(decomp.node_direct_conns[0].size() == 2);  // scheduled at root LCA node 0

    std::vector<std::string> errors;
    CHECK(verify_rnd_portals(b, decomp, ropt, &errors));
    CHECK(errors.empty());

    // Multi-hop rollback test: 2x2 board where horizontal seam is open, vertical seam is 100% blocked.
    // Diagonal connection must roll back its tentative horizontal portal and become DirectCrossRegion.
    Board b22 = make_multi_region_board(2, 2, 2, /*add_seam_obstacles=*/false, /*add_diagonal_nets=*/true);
    RndOptions opt22;
    opt22.force_enable = true;
    opt22.max_depth = 2;
    opt22.cut_strategy = RndCutStrategy::Midpoint;
    const RndRegionTree t22 = build_rnd_tree(b22, opt22);
    REQUIRE_FALSE(t22.empty());
    // Block the exact root cut line (vertical or horizontal) completely across the board.
    Keepout full_wall;
    full_wall.kind = Keepout::Kind::All;
    full_wall.layer = -1;
    if (t22.nodes[0].cut_axis == RndCutAxis::Vertical) {
        const double cx = t22.nodes[0].cut_coord;
        full_wall.shape = Shape::rect(cx - 1000.0, 0.0, cx + 1000.0, 40000.0);
    } else {
        const double cy = t22.nodes[0].cut_coord;
        full_wall.shape = Shape::rect(0.0, cy - 1000.0, 40000.0, cy + 1000.0);
    }
    b22.keepouts.push_back(full_wall);

    const RndDecomposition d22 = decompose_board_rnd(b22, ropt, opt22);
    REQUIRE(d22.activated);
    bool found_diag_direct = false;
    for (const auto& c : d22.connections) {
        if (c.net_name == "DIAG_CORNER") {
            CHECK(c.kind == RndConnKind::DirectCrossRegion);
            CHECK(c.portal_ids.empty());
            found_diag_direct = true;
        }
    }
    CHECK(found_diag_direct);
    // Zero orphaned portals belonging to DIAG_CORNER!
    for (const auto& p : d22.portals) {
        CHECK(p.net_name != "DIAG_CORNER");
    }
    CHECK(verify_rnd_portals(b22, d22, ropt, &errors));
    CHECK(errors.empty());
}

TEST_CASE("rnd_tree: incomplete portal chains drop dangling stubs, and direct routes + edge cases stitch cleanly",
          "[rnd][rnd_tree]") {
    BoardSpec s;
    s.w = 24000.0;
    s.h = 12000.0;
    s.layers = 2;
    s.width = 250.0;
    s.clearance = 200.0;
    s.extra_library = small_pad_lib(2);
    s.comps = {
        {"P1", "A1", 4000.0, 4000.0}, {"P1", "A2", 20000.0, 4000.0},
        {"P1", "B1", 4000.0, 8000.0}, {"P1", "B2", 20000.0, 8000.0},
        {"P1", "L1", 3000.0, 2000.0}, {"P1", "L2", 6000.0, 2000.0},
    };
    s.nets = {
        {"NET_A", {"A1-1", "A2-1"}},
        {"NET_B", {"B1-1", "B2-1"}},
        {"NET_L", {"L1-1", "L2-1"}},
    };
    Board b = read_dsn(make_dsn(s));

    RouterOptions ropt;
    RndOptions rnd_opt;
    rnd_opt.force_enable = true;
    rnd_opt.max_depth = 1;
    rnd_opt.cut_strategy = RndCutStrategy::Midpoint;

    const RndDecomposition decomp = decompose_board_rnd(b, ropt, rnd_opt);
    REQUIRE(decomp.activated);
    REQUIRE(decomp.stats.split_connections == 2);

    std::vector<RndFragmentRoute> froutes;
    for (const auto& frag : decomp.fragments) {
        RndFragmentRoute fr;
        fr.fragment_id = frag.id;
        fr.net = frag.net;
        if (frag.net_name == "NET_A") {
            // Only the left fragment routes; right fragment fails -> must drop left stub!
            if (frag.start.kind == RndTerminal::Kind::Pad) {
                fr.routed = true;
                fr.wires.push_back({decomp.portals[static_cast<std::size_t>(frag.end.portal_id)].layer, 250.0,
                                    {frag.start.pos, frag.end.pos}});
            } else {
                fr.routed = false;
            }
        } else if (frag.net_name == "NET_B") {
            // Both fragments claim routed, but right fragment misses the portal -> drop chain!
            fr.routed = true;
            if (frag.start.kind == RndTerminal::Kind::Pad) {
                fr.wires.push_back({decomp.portals[static_cast<std::size_t>(frag.end.portal_id)].layer, 250.0,
                                    {frag.start.pos, frag.end.pos}});
            } else {
                fr.wires.push_back({decomp.portals[static_cast<std::size_t>(frag.start.portal_id)].layer, 250.0,
                                    {{15000.0, 8000.0}, frag.end.pos}});
            }
        } else {
            // Local net with collinear midpoint + backtrack + degenerate 1-point stub to test cleanup.
            fr.routed = true;
            fr.wires.push_back({0, 250.0, {frag.start.pos, {4500.0, 2000.0}, {5000.0, 2000.0}, {4500.0, 2000.0}, frag.end.pos}});
            fr.wires.push_back({0, 250.0, {{3000.0, 2000.0}}});  // degenerate 1-point wire
        }
        froutes.push_back(std::move(fr));
    }

    const RndStitchResult st = stitch_rnd_fragments(b, decomp, froutes);
    CHECK(st.incomplete_portal_chains_dropped == 2);
    CHECK(st.dangling_stubs_removed == 4);  // 1 (NET_A left) + 2 (NET_B both) + 1 (degenerate dot on NET_L)
    CHECK(st.route_result.nets[0].wires.empty());
    CHECK(st.route_result.nets[1].wires.empty());
    REQUIRE(st.route_result.nets[2].wires.size() == 1);
    CHECK(st.route_result.nets[2].wires[0].pts.size() == 2);  // simplified to straight segment!
    CHECK(krtest::copper_connected(b, st.route_result, 2));
    CHECK(verify_routes(b, st.route_result, ropt).empty());

    // Also verify verify_rnd_portals catches tampered portals cleanly.
    RndDecomposition bad = decomp;
    REQUIRE_FALSE(bad.portals.empty());
    bad.portals[0].pos.x += 500.0;  // off seam
    std::vector<std::string> errs;
    CHECK_FALSE(verify_rnd_portals(b, bad, ropt, &errs));
    CHECK_FALSE(errs.empty());

    bad = decomp;
    bad.portals[0].layer = 99;
    errs.clear();
    CHECK_FALSE(verify_rnd_portals(b, bad, ropt, &errs));
    CHECK_FALSE(errs.empty());

    bad = decomp;
    bad.portals[0].seam_node = 999;
    errs.clear();
    CHECK_FALSE(verify_rnd_portals(b, bad, ropt, &errs));
    CHECK_FALSE(errs.empty());

    bad = decomp;
    bad.portals[1].pos = bad.portals[0].pos;  // pairwise clearance collision
    bad.portals[1].layer = bad.portals[0].layer;
    errs.clear();
    CHECK_FALSE(verify_rnd_portals(b, bad, ropt, &errs));
    CHECK_FALSE(errs.empty());
}

TEST_CASE("rnd_tree: adaptive size thresholds gate small boards with zero overhead", "[rnd][rnd_tree]") {
    Board small = make_multi_region_board(2, 2, 2, false, false);
    RouterOptions ropt;
    RndOptions def_opt;  // default min_nets_for_rnd = 500, min_spanning_conns = 16

    // Small board (< 500 nets) returns activated == false with zero portals and zero fragments.
    const RndDecomposition d_small = decompose_board_rnd(small, ropt, def_opt);
    CHECK_FALSE(d_small.activated);
    CHECK(d_small.stats.deactivation_reason == "below_min_nets");
    CHECK(d_small.portals.empty());
    CHECK(d_small.fragments.empty());
    CHECK(d_small.stats.to_json().find("\"activated\":false") != std::string::npos);

    // Below min_spanning_conns gate.
    RndOptions span_opt;
    span_opt.min_nets_for_rnd = 1;
    span_opt.min_spanning_conns = 9999;
    const RndDecomposition d_span = decompose_board_rnd(small, ropt, span_opt);
    CHECK_FALSE(d_span.activated);
    CHECK(d_span.stats.deactivation_reason == "below_min_spanning_conns");

    // Cannot subdivide when min_region_extent_um exceeds board size.
    RndOptions ext_opt;
    ext_opt.force_enable = true;
    ext_opt.min_region_extent_um = 1e6;
    const RndDecomposition d_ext = decompose_board_rnd(small, ropt, ext_opt);
    CHECK_FALSE(d_ext.activated);
    CHECK(d_ext.stats.deactivation_reason == "cannot_subdivide");

    // No signal layers when all layers are marked power.
    Board power_only = small;
    for (auto& l : power_only.layers) l.power = true;
    const RndDecomposition d_pwr = decompose_board_rnd(power_only, ropt, ext_opt);
    CHECK_FALSE(d_pwr.activated);
    CHECK(d_pwr.stats.deactivation_reason == "no_signal_layers");
}

TEST_CASE("rnd_tree: synthetic 4x grid stress test balances leaves with zero clearance violations or inversions",
          "[rnd][rnd_tree]") {
    // 4x4 grid of tiles (640 routable nets total: 512 local + 128 spanning buses across seams),
    // crossing the default min_nets_for_rnd = 500 and min_spanning_conns = 16 thresholds naturally!
    const int cols = 4;
    const int rows = 4;
    const double tile_w = 25000.0;
    const double tile_h = 25000.0;
    BoardSpec s;
    s.w = cols * tile_w;
    s.h = rows * tile_h;
    s.layers = 4;
    s.width = 200.0;
    s.clearance = 200.0;
    s.extra_library = small_pad_lib(4);

    int cid = 0;
    auto add_pad = [&](double x, double y) -> std::string {
        const std::string ref = "S" + std::to_string(++cid);
        s.comps.push_back({"P1", ref, x, y});
        return ref + "-1";
    };

    // 32 local nets per tile (16 * 32 = 512 local nets).
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const double bx = c * tile_w;
            const double by = r * tile_h;
            for (int k = 0; k < 32; ++k) {
                const int sub_c = k % 4;
                const int sub_r = k / 4;
                const double x = bx + 2000.0 + sub_c * 4800.0;
                const double y = by + 2000.0 + sub_r * 2200.0;
                const std::string p1 = add_pad(x, y);
                const std::string p2 = add_pad(x + 1600.0, y);
                s.nets.push_back({"L_" + std::to_string(r) + "_" + std::to_string(c) + "_" + std::to_string(k),
                                  {p1, p2}});
            }
        }
    }

    // 64 horizontal spanning nets across the vertical midline + 64 vertical spanning nets across horizontal midline.
    for (int i = 0; i < 64; ++i) {
        const double y = 3000.0 + i * 1450.0;
        const std::string p1 = add_pad(42000.0, y);
        const std::string p2 = add_pad(58000.0, y);
        s.nets.push_back({"SPAN_H_" + std::to_string(i), {p1, p2}});
    }
    for (int i = 0; i < 64; ++i) {
        const double x = 3000.0 + i * 1450.0;
        const std::string p1 = add_pad(x, 42000.0);
        const std::string p2 = add_pad(x, 58000.0);
        s.nets.push_back({"SPAN_V_" + std::to_string(i), {p1, p2}});
    }

    Board b = read_dsn(make_dsn(s));
    RouterOptions ropt;
    ropt.edge_clearance_um = 400.0;
    ropt.clearance_margin_um = 10.0;

    // Default options (auto depth = 2 -> 4 leaves for 640 nets >= 500).
    const RndDecomposition d4 = decompose_board_rnd(b, ropt, RndOptions{});
    REQUIRE(d4.activated);
    CHECK(d4.stats.routable_nets == 640);
    CHECK(d4.tree.leaf_count == 4);
    CHECK(d4.stats.split_connections == 128);
    CHECK(d4.stats.fallback_direct_connections == 0);
    CHECK(d4.stats.portals_allocated >= 128);
    CHECK(d4.stats.seam_inversions == 0);
    CHECK(d4.stats.balance_ratio <= 1.35);

    std::vector<std::string> errors;
    CHECK(verify_rnd_portals(b, d4, ropt, &errors));
    CHECK(errors.empty());

    // Also exercise max_depth = 4 (16 leaves) on the same 4x4 grid!
    RndOptions d16_opt;
    d16_opt.max_depth = 4;
    const RndDecomposition d16 = decompose_board_rnd(b, ropt, d16_opt);
    REQUIRE(d16.activated);
    CHECK(d16.tree.leaf_count == 16);
    CHECK(d16.tree.max_depth_reached == 4);
    CHECK(d16.stats.seam_inversions == 0);
    CHECK(d16.stats.balance_ratio <= 1.5);
    CHECK(verify_rnd_portals(b, d16, ropt, &errors));
    CHECK(errors.empty());

    const std::string json = d16.stats.to_json();
    CHECK(json.find("\"leaf_count\":16") != std::string::npos);
    CHECK(json.find("\"seam_inversions\":0") != std::string::npos);
    CHECK(json.find("\"fragments_per_leaf\":[") != std::string::npos);
}

TEST_CASE("rnd_tree: layer-spill, X-crossing ties, direct-route stitching, via-portal reach, and edge cases", "[rnd][rnd_tree]") {
    // 1. Layer-0-only keepout on vertical seam forces spill to layer 1; X-crossing nets share ideal_coord.
    BoardSpec s;
    s.w = 24000.0;
    s.h = 16000.0;
    s.layers = 2;
    s.width = 250.0;
    s.clearance = 200.0;
    s.extra_library = small_pad_lib(2);
    s.comps = {
        // X-crossing pair: both cross x = 12000 at ideal y = 8000!
        {"P1", "X1A", 4000.0, 4000.0}, {"P1", "X1B", 20000.0, 12000.0},
        {"P1", "X2A", 4000.0, 12000.0}, {"P1", "X2B", 20000.0, 4000.0},
        // Single-pad net (non-routable) to exercise 0-connection accounting.
        {"P1", "SOLO1", 2000.0, 2000.0},
    };
    s.nets = {
        {"XC_1", {"X1A-1", "X1B-1"}},
        {"XC_2", {"X2A-1", "X2B-1"}},
        {"SOLO", {"SOLO1-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    // Block ONLY layer 0 across the whole vertical seam x = 12000 -> portals must spill to layer 1!
    Keepout l0_wall;
    l0_wall.kind = Keepout::Kind::All;
    l0_wall.layer = 0;
    l0_wall.shape = Shape::rect(11200.0, 0.0, 12800.0, 16000.0);
    b.keepouts.push_back(l0_wall);

    RouterOptions ropt;
    RndOptions rnd_opt;
    rnd_opt.force_enable = true;
    rnd_opt.max_depth = 1;
    rnd_opt.cut_strategy = RndCutStrategy::Midpoint;

    const RndDecomposition decomp = decompose_board_rnd(b, ropt, rnd_opt);
    REQUIRE(decomp.activated);
    REQUIRE(decomp.portals.size() == 2);
    CHECK(decomp.portals[0].layer == 1);
    CHECK(decomp.portals[1].layer == 1);
    CHECK(decomp.stats.seam_inversions == 0);
    std::vector<std::string> errs;
    CHECK(verify_rnd_portals(b, decomp, ropt, &errs));
    CHECK(errs.empty());

    // Tamper portal 0 onto layer 0 (still on seam cut_coord) -> verify_rnd_portals catches static violation.
    RndDecomposition bad_static = decomp;
    bad_static.portals[0].layer = 0;
    errs.clear();
    CHECK_FALSE(verify_rnd_portals(b, bad_static, ropt, &errs));
    CHECK_FALSE(errs.empty());

    // Stitch XC_1 using a via at the portal on one side + L-bend backtrack on a wire + front-front / back-back merge.
    std::vector<RndFragmentRoute> froutes;
    for (const auto& frag : decomp.fragments) {
        if (frag.net_name != "XC_1") continue;
        RndFragmentRoute fr;
        fr.fragment_id = frag.id;
        fr.net = frag.net;
        fr.routed = true;
        if (frag.start.kind == RndTerminal::Kind::Pad) {
            // Reaches portal via a layer-0 wire + via at portal.pos (exercises via-based portal reach).
            const Vec2 mid{8000.0, frag.end.pos.y};
            // Include a non-collinear backtrack mid -> (8000, mid.y + 500) -> mid.
            fr.wires.push_back({1, 250.0, {frag.start.pos, mid, {8000.0, mid.y + 500.0}, mid}});
            fr.wires.push_back({1, 250.0, {mid, frag.end.pos}});
            fr.vias.push_back({0, frag.end.pos});
        } else {
            // Right half splits into two wires meeting front-to-front at an intermediate bend.
            const Vec2 bend{16000.0, frag.end.pos.y};
            fr.wires.push_back({1, 250.0, {bend, frag.start.pos}});
            fr.wires.push_back({1, 250.0, {bend, frag.end.pos}});
        }
        froutes.push_back(std::move(fr));
    }
    const RndStitchResult st = stitch_rnd_fragments(b, decomp, froutes);
    CHECK(st.portals_stitched == 1);
    CHECK(krtest::copper_connected(b, st.route_result, 0));

    // 2. DirectCrossRegion route stitching on a fully blocked seam.
    Keepout l1_wall = l0_wall;
    l1_wall.layer = 1;
    b.keepouts.push_back(l1_wall);
    const RndDecomposition blocked = decompose_board_rnd(b, ropt, rnd_opt);
    REQUIRE(blocked.activated);
    CHECK(blocked.stats.fallback_direct_connections == 2);
    RndDirectRoute dr;
    dr.conn_id = blocked.connections[0].id;
    dr.net = blocked.connections[0].net;
    dr.routed = true;
    dr.wires.push_back({1, 250.0, {b.pads[blocked.connections[0].pad_a].pos, b.pads[blocked.connections[0].pad_b].pos}});
    const RndStitchResult st_dir = stitch_rnd_fragments(b, blocked, {}, {dr});
    CHECK(st_dir.route_result.connections_routed == 1);
    CHECK(krtest::copper_connected(b, st_dir.route_result, dr.net));

    // 3. Empty board, outline-only board, and collinear pads (second_axis fallback + exact 4-way corner ray).
    Board empty_board;
    CHECK(build_rnd_tree(empty_board, rnd_opt).empty());
    CHECK(build_rnd_tree(empty_board, rnd_opt).locate_leaf({0.0, 0.0}) == -1);
    CHECK(build_rnd_tree(empty_board, rnd_opt).lca_node(0, 1) == -1);

    Board outline_only;
    outline_only.boundaries.push_back({{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}});
    const RndRegionTree t_out = build_rnd_tree(outline_only, rnd_opt);
    CHECK(t_out.leaf_count == 2);

    // Collinear horizontal pads (all y == 5000): forces Median strategy onto Vertical even on tall board,
    // and tests second_axis fallback when primary axis has identical coordinates.
    BoardSpec col_s;
    col_s.w = 10000.0;
    col_s.h = 30000.0;
    col_s.layers = 2;
    col_s.extra_library = small_pad_lib(2);
    col_s.comps = {{"P1", "C1", 2000.0, 15000.0}, {"P1", "C2", 4000.0, 15000.0},
                   {"P1", "C3", 6000.0, 15000.0}, {"P1", "C4", 8000.0, 15000.0}};
    col_s.nets = {{"N1", {"C1-1", "C4-1"}}, {"N2", {"C2-1", "C3-1"}}};
    Board col_b = read_dsn(make_dsn(col_s));
    RndOptions col_opt;
    col_opt.force_enable = true;
    col_opt.max_depth = 1;
    col_opt.cut_strategy = RndCutStrategy::Median;
    const RndRegionTree col_t = build_rnd_tree(col_b, col_opt);
    CHECK(col_t.leaf_count == 2);
    CHECK(col_t.nodes[0].cut_axis == RndCutAxis::Vertical);
}

TEST_CASE("rnd_tree regressions: DSN-representable cuts, seam-interval clamp safety, capsule corner clearance, and stub verification",
          "[rnd][rnd_tree]") {
    // Regression 1 (Thread 1): coarse DSN resolution (100 um per unit, upu = 0.01) with adjacent
    // pads 1 DSN unit apart must never retain an unrepresentable half-unit cut coordinate.
    {
        BoardSpec s;
        s.w = 10000.0;
        s.h = 6000.0;
        s.layers = 2;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library = small_pad_lib(2);
        // Pads at x = 2000, 4900, 5000, 8000 -> median gap is [4900, 5000] (1 DSN unit = 100 um!).
        s.comps = {
            {"P1", "A1", 2000.0, 2000.0}, {"P1", "A2", 4900.0, 2000.0},
            {"P1", "B1", 5000.0, 4000.0}, {"P1", "B2", 8000.0, 4000.0},
            {"P1", "C1", 2000.0, 4000.0}, {"P1", "C2", 8000.0, 2000.0},
        };
        s.nets = {{"N1", {"A1-1", "A2-1"}}, {"N2", {"B1-1", "B2-1"}}, {"NC", {"C1-1", "C2-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.resolution_unit = "um";
        b.resolution_value = 0.01;  // 100 um per DSN unit -> upu = 0.01
        REQUIRE(std::abs(b.units_per_um() - 0.01) < 1e-12);

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Median;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        const double upu = b.units_per_um();
        const double cut = d.tree.nodes[0].cut_coord;
        CHECK(std::abs(std::round(cut * upu) / upu - cut) <= 1e-6);
        REQUIRE_FALSE(d.portals.empty());
        for (const auto& p : d.portals) {
            CHECK(std::abs(std::round(p.pos.x * upu) / upu - p.pos.x) <= 1e-6);
            CHECK(std::abs(std::round(p.pos.y * upu) / upu - p.pos.y) <= 1e-6);
        }
        std::vector<std::string> errs;
        CHECK(verify_rnd_portals(b, d, ropt, &errs));
        CHECK(errs.empty());

        // Tampering a portal to an unrepresentable half-unit coordinate must fail verification.
        RndDecomposition bad = d;
        bad.portals[0].pos.y += 50.0;
        errs.clear();
        CHECK_FALSE(verify_rnd_portals(b, bad, ropt, &errs));
        CHECK_FALSE(errs.empty());
    }

    // Regression 2 (Thread 9): seam face completely inside the board-edge inset (`seg_lo > seg_hi`)
    // must validate the interval before clamping and fall back cleanly to DirectCrossRegion.
    {
        BoardSpec s;
        s.w = 20000.0;
        s.h = 20000.0;
        s.layers = 2;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library = small_pad_lib(2);
        // Bottom row pads sit near y = 1200; top row near y = 18800.
        s.comps = {
            {"P1", "BL", 4000.0, 1200.0}, {"P1", "BR", 16000.0, 1200.0},
            {"P1", "TL", 4000.0, 18800.0}, {"P1", "TR", 16000.0, 18800.0},
            {"P1", "ML", 4000.0, 3000.0}, {"P1", "MR", 16000.0, 3000.0},
        };
        s.nets = {
            {"BOT", {"BL-1", "BR-1"}},
            {"TOP", {"TL-1", "TR-1"}},
            {"MID", {"ML-1", "MR-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        // Inset of 8000 um makes board_usable.y0 = 8010 > lower-left leaf dom_y1 (median y ~ 3000..10000).
        RouterOptions ropt;
        ropt.edge_clearance_um = 8000.0;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 2;
        rnd_opt.cut_strategy = RndCutStrategy::Median;
        rnd_opt.min_pads_to_split = 2;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        // BOT crosses a seam face wholly inside the edge-clearance inset -> clean DirectCrossRegion fallback!
        bool bot_direct = false;
        for (const auto& c : d.connections) {
            if (c.net_name == "BOT") bot_direct = (c.kind == RndConnKind::DirectCrossRegion);
        }
        CHECK(bot_direct);
        std::vector<std::string> errs;
        CHECK(verify_rnd_portals(b, d, ropt, &errs));
        CHECK(errs.empty());
    }

    // Regression 3 (Thread 6): perpendicular seam portal capsules meeting near a corner must check
    // exact capsule-to-capsule clearance, not only center-to-center spacing.
    {
        BoardSpec s;
        s.w = 20000.0;
        s.h = 20000.0;
        s.layers = 1;  // single layer forces both vertical & horizontal cut portals onto layer 0!
        s.with_via = false;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library = small_pad_lib(1);
        // Place two crossing connections aiming right beside the center corner (10000, 10000).
        s.comps = {
            {"P1", "V1", 5000.0, 10300.0}, {"P1", "V2", 15000.0, 10300.0},
            {"P1", "H1", 10300.0, 5000.0}, {"P1", "H2", 10300.0, 15000.0},
        };
        s.nets = {{"CROSS_V", {"V1-1", "V2-1"}}, {"CROSS_H", {"H1-1", "H2-1"}}};
        Board b = read_dsn(make_dsn(s));

        RouterOptions ropt;
        ropt.clearance_margin_um = 0.0;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 2;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        REQUIRE(d.portals.size() == 2);
        std::vector<std::string> errs;
        CHECK(verify_rnd_portals(b, d, ropt, &errs));
        CHECK(errs.empty());

        // Verify the exact counterexample from the review: portals at (cx, cy+300) and (cx+300, cy)
        // pass center distance (424.3 >= 400) but fail capsule clearance (82.8 < 200)!
        RndDecomposition bad = d;
        const double cx = d.tree.nodes[0].cut_coord;
        // Find the horizontal seam cut coord.
        double cy = 10000.0;
        for (const auto& p : bad.portals) {
            if (p.cut_axis == RndCutAxis::Horizontal) cy = d.tree.nodes[static_cast<std::size_t>(p.seam_node)].cut_coord;
        }
        for (auto& p : bad.portals) {
            if (p.cut_axis == RndCutAxis::Vertical)
                p.pos = {cx, cy + 300.0};
            else
                p.pos = {cx + 300.0, cy};
        }
        errs.clear();
        CHECK_FALSE(verify_rnd_portals(b, bad, ropt, &errs));
        CHECK_FALSE(errs.empty());
    }

    // Regression 4 (Thread 12): verify_rnd_portals must honor the configured portal_stub_um stored on
    // each portal rather than hardcoding 0.5 * width.
    {
        BoardSpec s;
        s.w = 24000.0;
        s.h = 12000.0;
        s.layers = 2;
        s.width = 1000.0;  // default stub = 500 um (radius 500 -> reaches 1000 um from cut line)
        s.clearance = 200.0;
        s.extra_library = small_pad_lib(2);
        s.comps = {{"P1", "A1", 4000.0, 6000.0}, {"P1", "A2", 20000.0, 6000.0}};
        s.nets = {{"WIDE", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Keepout 950 um to the right of x = 12000: blocks default stub (500 + 500 + 210 = 1210 > 950)
        // but clears a short configured stub of 100 um (100 + 500 + 210 = 810 < 950)!
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = -1;
        ko.shape = Shape::rect(12950.0, 0.0, 14500.0, 12000.0);
        b.keepouts.push_back(ko);

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;
        rnd_opt.portal_stub_um = 100.0;

        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        REQUIRE(d.portals.size() == 1);
        CHECK(d.portals[0].stub_um == 100.0);
        std::vector<std::string> errs;
        CHECK(verify_rnd_portals(b, d, ropt, &errs));
        CHECK(errs.empty());
    }
}

TEST_CASE("rnd_tree regressions: reachable no-via layers, subproblem region bounds, and skipped nets", "[rnd][rnd_tree]") {
    // Regression 5 (Thread 7): no-via SMD net crossing a horizontal cut (and multi-hop diagonal cut)
    // must only use common reachable layers (layer 0), never unreachable layer 1.
    {
        BoardSpec s;
        s.w = 24000.0;
        s.h = 24000.0;
        s.layers = 2;
        s.with_via = false;  // Net::via == -1 on every net!
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library =
            "    (image SMD_F (pin PadF 1 0 0))\n"
            "    (image SMD_B (pin PadB 1 0 0))\n"
            "    (padstack PadF (shape (circle F.Cu 400)) (attach off))\n"
            "    (padstack PadB (shape (circle B.Cu 400)) (attach off))\n";
        s.comps = {
            // Horizontal cut crossing on F.Cu only (would wrongly pick B.Cu=1 without reachability check!)
            {"SMD_F", "HB", 6000.0, 4000.0}, {"SMD_F", "HT", 6000.0, 20000.0},
            // Diagonal multi-hop crossing on F.Cu only (must use layer 0 on ALL hops!)
            {"SMD_F", "DB", 5000.0, 5000.0}, {"SMD_F", "DT", 19000.0, 19000.0},
            // Disjoint layers (F.Cu to B.Cu) with no via -> zero common layers -> DirectCrossRegion!
            {"SMD_F", "XF", 18000.0, 4000.0}, {"SMD_B", "XB", 18000.0, 20000.0},
        };
        s.nets = {
            {"HCUT_F", {"HB-1", "HT-1"}},
            {"DIAG_F", {"DB-1", "DT-1"}},
            {"IMPOSSIBLE", {"XF-1", "XB-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        for (const auto& net : b.nets) REQUIRE(net.via == -1);

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 2;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;

        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        for (const auto& p : d.portals) {
            CHECK(p.layer == 0);
            CHECK(p.net_name != "IMPOSSIBLE");
        }
        bool found_imp_direct = false;
        for (const auto& c : d.connections) {
            if (c.net_name == "IMPOSSIBLE") found_imp_direct = (c.kind == RndConnKind::DirectCrossRegion);
            if (c.net_name == "DIAG_F") {
                REQUIRE(c.kind == RndConnKind::PortalSplit);
                REQUIRE(c.portal_ids.size() >= 2);
                for (int pid : c.portal_ids) CHECK(d.portals[static_cast<std::size_t>(pid)].layer == 0);
            }
        }
        CHECK(found_imp_direct);
        std::vector<std::string> errs;
        CHECK(verify_rnd_portals(b, d, ropt, &errs));
        CHECK(errs.empty());

        // Tampering a no-via portal to unreachable layer 1 must be caught by verify_rnd_portals.
        RndDecomposition bad = d;
        REQUIRE_FALSE(bad.portals.empty());
        bad.portals[0].layer = 1;
        errs.clear();
        CHECK_FALSE(verify_rnd_portals(b, bad, ropt, &errs));
        CHECK_FALSE(errs.empty());
    }

    // Regression 6 (Thread 11): subproblem region_box must intersect cut domains with board bounds so
    // portals pushed outside the pad Y-band still lie inside both adjacent subproblems' region_box.
    {
        BoardSpec s;
        s.w = 40000.0;
        s.h = 20000.0;
        s.layers = 2;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library = small_pad_lib(2);
        // All pads sit in y in [8500, 11500].
        s.comps = {
            {"P1", "L1", 5000.0, 9000.0}, {"P1", "R1", 35000.0, 9000.0},
            {"P1", "L2", 5000.0, 11000.0}, {"P1", "R2", 35000.0, 11000.0},
        };
        s.nets = {{"N1", {"L1-1", "R1-1"}}, {"N2", {"L2-1", "R2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Block the entire pad Y-band [7500, 12500] on the vertical midline x = 20000!
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = -1;
        ko.shape = Shape::rect(19000.0, 7500.0, 21000.0, 12500.0);
        b.keepouts.push_back(ko);

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;

        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        REQUIRE(d.portals.size() == 2);
        for (const auto& p : d.portals) {
            CHECK((p.pos.y < 7500.0 || p.pos.y > 12500.0));
            CHECK(d.subproblems[static_cast<std::size_t>(p.left_leaf)].region_box.contains(p.pos));
            CHECK(d.subproblems[static_cast<std::size_t>(p.right_leaf)].region_box.contains(p.pos));
        }
        for (const auto& sp : d.subproblems) {
            for (int fid : sp.fragment_ids) {
                const auto& f = d.fragments[static_cast<std::size_t>(fid)];
                CHECK(sp.region_box.contains(f.start.pos));
                CHECK(sp.region_box.contains(f.end.pos));
            }
        }
    }

    // Regression 7 (Thread 13): nets in router_opt.skip_nets must be excluded from RouteResult totals
    // and counted in RouteResult::nets_skipped.
    {
        BoardSpec s;
        s.w = 24000.0;
        s.h = 12000.0;
        s.layers = 2;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library = small_pad_lib(2);
        s.comps = {
            {"P1", "G1", 3000.0, 3000.0}, {"P1", "G2", 21000.0, 3000.0},
            {"P1", "S1", 3000.0, 8000.0}, {"P1", "S2", 21000.0, 8000.0},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"S1-1", "S2-1"}}};
        Board b = read_dsn(make_dsn(s));

        RouterOptions ropt;
        ropt.skip_nets = {"GND"};
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;

        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        REQUIRE(d.skipped_nets.size() == 2);
        CHECK(d.skipped_nets[0] == 1u);
        CHECK(d.skipped_nets[1] == 0u);

        std::vector<RndFragmentRoute> froutes;
        for (const auto& f : d.fragments) {
            RndFragmentRoute fr;
            fr.fragment_id = f.id;
            fr.net = f.net;
            fr.routed = true;
            fr.wires.push_back({0, 200.0, {f.start.pos, f.end.pos}});
            froutes.push_back(std::move(fr));
        }
        const RndStitchResult st = stitch_rnd_fragments(b, d, froutes);
        CHECK(st.route_result.nets_skipped == 1);
        CHECK(st.route_result.nets_to_route == 1);
        CHECK(st.route_result.nets_complete == 1);
        CHECK(st.route_result.connections == 1);
        CHECK(st.route_result.connections_routed == 1);
        CHECK(st.route_result.nets[0].connections == 0);
    }
}

TEST_CASE("rnd_tree regressions: stitch spur preservation, blind/buried vias, fixed copper, overlapping vias, and off-board counts",
          "[rnd][rnd_tree]") {
    // Regression 8 (Thread 3 - Mandatory): stitching two fragments sharing a pad and final segment
    // (`P1 -> J -> P2` and `P2 -> J -> P3`) must preserve the spur to P2 so P2 stays connected!
    {
        BoardSpec s;
        s.w = 24000.0;
        s.h = 12000.0;
        s.layers = 2;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library = small_pad_lib(2);
        // P1=(4000,6000), P2=(8000,9000), P3=(8000,3000), shared escape junction J=(8000,6000).
        s.comps = {
            {"P1", "P1", 4000.0, 6000.0},
            {"P1", "P2", 8000.0, 9000.0},
            {"P1", "P3", 8000.0, 3000.0},
            {"P1", "R1", 18000.0, 6000.0},
            {"P1", "R2", 20000.0, 6000.0},
        };
        s.nets = {{"SPUR_NET", {"P1-1", "P2-1", "P3-1"}}, {"OTHER", {"R1-1", "R2-1"}}};
        Board b = read_dsn(make_dsn(s));

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);

        const Vec2 j{8000.0, 6000.0};
        std::vector<RndFragmentRoute> froutes;
        for (const auto& f : d.fragments) {
            if (f.net_name != "SPUR_NET") continue;
            RndFragmentRoute fr;
            fr.fragment_id = f.id;
            fr.net = f.net;
            fr.routed = true;
            // Route every SPUR_NET MST edge through shared junction J=(8000,6000) so two fragments
            // share pad P2 and final segment J <-> P2 (merged polyline becomes P1 -> J -> P2 -> J -> P3).
            fr.wires.push_back({0, 200.0, {f.start.pos, j, f.end.pos}});
            froutes.push_back(std::move(fr));
        }
        const RndStitchResult st = stitch_rnd_fragments(b, d, froutes);
        CHECK(st.route_result.nets[0].connections == 2);
        CHECK(st.route_result.nets[0].connections_routed == 2);
        CHECK(st.route_result.nets[0].complete());
        CHECK(krtest::copper_connected(b, st.route_result, 0));
        CHECK(verify_routes(b, st.route_result, ropt).empty());
    }

    // Regression 9 & 10 (Threads 2 & 4): blind/buried via layer spans must be checked both in
    // fragment_reaches_portal() and in union-find copper connectivity scoring.
    {
        BoardSpec s;
        s.w = 24000.0;
        s.h = 12000.0;
        s.layers = 4;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library =
            "    (image SMD_F (pin PadF 1 0 0))\n"
            "    (image SMD_B (pin PadB 1 0 0))\n"
            "    (padstack PadF (shape (circle F.Cu 400)) (attach off))\n"
            "    (padstack PadB (shape (circle B.Cu 400)) (attach off))\n";
        s.comps = {
            {"SMD_F", "A1", 4000.0, 4000.0}, {"SMD_F", "A2", 20000.0, 4000.0},
            {"SMD_F", "B1", 4000.0, 8000.0}, {"SMD_B", "B2", 8000.0, 8000.0},
        };
        s.nets = {{"PORTAL_VIA", {"A1-1", "A2-1"}}, {"BLIND_NET", {"B1-1", "B2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Add a buried via [1..2] and a blind via [0..1] beside the default through via [0..3] (index 0).
        ViaPadstack buried;
        buried.name = "Buried_1_2";
        buried.diameter = 600.0;
        buried.top = 1;
        buried.bot = 2;
        const int buried_idx = static_cast<int>(b.vias.size());
        b.vias.push_back(buried);

        ViaPadstack blind01;
        blind01.name = "Blind_0_1";
        blind01.diameter = 600.0;
        blind01.top = 0;
        blind01.bot = 1;
        const int blind01_idx = static_cast<int>(b.vias.size());
        b.vias.push_back(blind01);

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);
        REQUIRE(d.portals.size() == 1);
        REQUIRE(d.portals[0].layer == 0);

        // (a) PORTAL_VIA: right fragment places ONLY a buried [1..2] via at portal (layer 0) -> must NOT reach portal!
        // (b) BLIND_NET: wire on layer 0 + wire on layer 3 meet at a blind [0..1] via -> must score 0/1!
        std::vector<RndFragmentRoute> froutes;
        for (const auto& f : d.fragments) {
            RndFragmentRoute fr;
            fr.fragment_id = f.id;
            fr.net = f.net;
            fr.routed = true;
            if (f.net_name == "PORTAL_VIA") {
                if (f.start.kind == RndTerminal::Kind::Pad) {
                    fr.wires.push_back({0, 200.0, {f.start.pos, f.end.pos}});
                } else {
                    fr.wires.push_back({1, 200.0, {f.start.pos, f.end.pos}});
                    fr.vias.push_back({buried_idx, f.start.pos});  // [1..2] does NOT span portal layer 0!
                }
            } else {
                const Vec2 mid{6000.0, 8000.0};
                fr.wires.push_back({0, 200.0, {f.start.pos, mid}});
                fr.wires.push_back({3, 200.0, {mid, f.end.pos}});
                fr.vias.push_back({blind01_idx, mid});  // [0..1] does NOT span layer 3!
            }
            froutes.push_back(std::move(fr));
        }
        const RndStitchResult st_bad = stitch_rnd_fragments(b, d, froutes);
        CHECK(st_bad.incomplete_portal_chains_dropped == 1);
        CHECK(st_bad.portals_stitched == 0);
        CHECK(st_bad.route_result.nets[0].wires.empty());
        CHECK(st_bad.route_result.nets[1].connections_routed == 0);

        // Switching PORTAL_VIA's via to blind [0..1] (spans layer 0) and BLIND_NET's via to through [0..3] succeeds!
        for (auto& fr : froutes) {
            if (!fr.vias.empty()) {
                if (fr.net == 0)
                    fr.vias[0].padstack = blind01_idx;
                else
                    fr.vias[0].padstack = 0;  // through via [0..3]
            }
        }
        const RndStitchResult st_ok = stitch_rnd_fragments(b, d, froutes);
        CHECK(st_ok.portals_stitched == 1);
        CHECK(st_ok.route_result.nets[1].connections_routed == 1);
    }

    // Regression 11 (Thread 5): retained Board::fixed_wires and Board::fixed_vias count in connectivity scoring.
    {
        BoardSpec s;
        s.w = 24000.0;
        s.h = 12000.0;
        s.layers = 2;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library =
            "    (image SMD_F (pin PadF 1 0 0))\n"
            "    (image SMD_B (pin PadB 1 0 0))\n"
            "    (padstack PadF (shape (circle F.Cu 400)) (attach off))\n"
            "    (padstack PadB (shape (circle B.Cu 400)) (attach off))\n";
        s.comps = {
            {"SMD_F", "F1", 4000.0, 4000.0}, {"SMD_F", "F2", 20000.0, 4000.0},
            {"SMD_F", "V1", 4000.0, 8000.0}, {"SMD_B", "V2", 8000.0, 8000.0},
        };
        s.nets = {{"FIXED_WIRE_NET", {"F1-1", "F2-1"}}, {"FIXED_VIA_NET", {"V1-1", "V2-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.fixed_wires.push_back({0, 0, 200.0, {{4000.0, 4000.0}, {20000.0, 4000.0}}});
        b.fixed_wires.push_back({1, 0, 200.0, {{4000.0, 8000.0}, {6000.0, 8000.0}}});
        b.fixed_wires.push_back({1, 1, 200.0, {{6000.0, 8000.0}, {8000.0, 8000.0}}});
        b.fixed_vias.push_back({1, 0, {6000.0, 8000.0}});

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        // Submit zero new routed fragments: both pre-routed nets must report 1/1 routed & existing!
        const RndStitchResult st = stitch_rnd_fragments(b, d, {});
        CHECK(st.route_result.connections == 2);
        CHECK(st.route_result.connections_routed == 2);
        CHECK(st.route_result.connections_existing == 2);
        CHECK(st.route_result.nets_complete == 2);
        CHECK(krtest::copper_connected(b, st.route_result, 0, /*existing=*/true));
        CHECK(krtest::copper_connected(b, st.route_result, 1, /*existing=*/true));
    }

    // Regression 12 (Thread 8): distinct overlapping vias (1000 um diameter, 700 um apart) must NOT
    // be silently discarded, while exact co-located duplicate vias ARE deduplicated.
    {
        BoardSpec s;
        s.w = 24000.0;
        s.h = 12000.0;
        s.layers = 2;
        s.width = 200.0;
        s.clearance = 200.0;
        s.extra_library =
            "    (image SMD_F (pin PadF 1 0 0))\n"
            "    (image SMD_B (pin PadB 1 0 0))\n"
            "    (padstack PadF (shape (circle F.Cu 400)) (attach off))\n"
            "    (padstack PadB (shape (circle B.Cu 400)) (attach off))\n";
        s.comps = {
            {"SMD_F", "A", 4000.0, 6000.0}, {"SMD_B", "B", 10000.0, 6000.0},
            {"SMD_F", "C", 18000.0, 6000.0}, {"SMD_F", "D", 20000.0, 6000.0},
        };
        s.nets = {{"OV_VIA", {"A-1", "B-1"}}, {"OTHER", {"C-1", "D-1"}}};
        Board b = read_dsn(make_dsn(s));
        b.vias[0].diameter = 1000.0;  // radius = 500 um -> two vias 700 um apart have overlapping annuli!

        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        REQUIRE(d.activated);

        std::vector<RndFragmentRoute> froutes;
        for (const auto& f : d.fragments) {
            if (f.net_name != "OV_VIA") continue;
            RndFragmentRoute fr;
            fr.fragment_id = f.id;
            fr.net = f.net;
            fr.routed = true;
            // Track 1 (layer 0) ends at via 1 (6000, 6000); via 1 overlaps via 2 (6700, 6000) which
            // transitions to Track 2 (layer 1) starting at (6700, 6000) (does NOT reach via 1's disk!).
            // Also include an exact co-located duplicate of via 1 at (6000, 6000).
            fr.wires.push_back({0, 200.0, {{4000.0, 6000.0}, {6000.0, 6000.0}}});
            fr.wires.push_back({1, 200.0, {{6700.0, 6000.0}, {10000.0, 6000.0}}});
            fr.vias.push_back({0, {6000.0, 6000.0}});
            fr.vias.push_back({0, {6000.0, 6000.0}});  // exact duplicate -> removed
            fr.vias.push_back({0, {6700.0, 6000.0}});  // distinct overlapping via -> MUST be kept!
            froutes.push_back(std::move(fr));
        }
        const RndStitchResult st = stitch_rnd_fragments(b, d, froutes);
        CHECK(st.duplicate_vias_removed == 1);
        CHECK(st.route_result.nets[0].vias.size() == 2);
        CHECK(st.route_result.nets[0].connections_routed == 1);
        CHECK(krtest::copper_connected(b, st.route_result, 0));
    }

    // Regression 13 (Thread 10): connections_off_board counts omitted connections (orig - on_board),
    // matching tests/test_off_board.cpp:311-326.
    {
        BoardSpec s;
        s.w = 20000.0;
        s.h = 10000.0;
        s.layers = 2;
        s.comps = {
            {"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 2000},
            {"TP1", "X", 30000, 2000}, {"TP1", "Y", 30000, 5000},
            {"TP1", "Z", 30000, 8000}, {"TP1", "W", 35000, 5000},
            {"TP1", "Q", 35000, 8000},
        };
        s.nets = {
            {"ALLOFF", {"X-1", "Y-1"}},          // 2 off-board -> 1 omitted connection (not 2!)
            {"ONEON", {"C-1", "Z-1", "W-1"}},    // 1 on + 2 off -> 2 omitted connections
            {"SINGLEOFF", {"Q-1"}},              // 1 off-board -> 0 omitted connections (not 1!)
            {"OK", {"A-1", "B-1"}},              // 2 on-board -> 0 omitted connections
        };
        Board b = read_dsn(make_dsn(s));
        RouterOptions ropt;
        RndOptions rnd_opt;
        rnd_opt.force_enable = true;
        rnd_opt.max_depth = 1;
        rnd_opt.cut_strategy = RndCutStrategy::Midpoint;
        const RndDecomposition d = decompose_board_rnd(b, ropt, rnd_opt);
        const RndStitchResult st = stitch_rnd_fragments(b, d, {});
        CHECK(st.route_result.nets[0].connections == 0);
        CHECK(st.route_result.nets[0].connections_off_board == 1);
        CHECK(st.route_result.nets[1].connections == 0);
        CHECK(st.route_result.nets[1].connections_off_board == 2);
        CHECK(st.route_result.nets[2].connections == 0);
        CHECK(st.route_result.nets[2].connections_off_board == 0);
        CHECK(st.route_result.nets[3].connections == 1);
        CHECK(st.route_result.nets[3].connections_off_board == 0);
        CHECK(st.route_result.connections_off_board == 3);
    }
}
