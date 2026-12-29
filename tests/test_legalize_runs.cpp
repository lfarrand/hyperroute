// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <future>
#include <limits>
#include <string>
#include <vector>

#include "kr/legalize_runs.hpp"

namespace {

using namespace kr;

// Deterministic SplitMix64 PRNG for seeded synthetic boards (never std::uniform_real_distribution).
struct TestRng {
    std::uint64_t state = 0;

    explicit TestRng(std::uint64_t seed) : state(seed) {}

    std::uint64_t next_u64() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    double next_unit() {
        return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    }

    double range(double lo, double hi) { return lo + (hi - lo) * next_unit(); }

    int range_int(int lo, int hi) {
        return lo + static_cast<int>(next_u64() % static_cast<std::uint64_t>(hi - lo + 1));
    }
};

PlacerPart make_part(const std::string& ref, double w_um, double h_um, Vec2 pos_um,
                     bool locked = false, const std::string& net1 = "",
                     const std::string& net2 = "", bool through_hole = false) {
    PlacerPart p;
    p.ref = ref;
    p.uuid = "uuid-" + ref;
    p.local_courtyard_um = {-0.5 * w_um, -0.5 * h_um, 0.5 * w_um, 0.5 * h_um};
    p.pos_um = pos_um;
    p.angle_deg = 0.0;
    p.side = PlacerSide::Front;
    p.locked = locked;
    p.allow_side_flip = true;

    PlacerPin pin1;
    pin1.name = "1";
    pin1.net_name = net1;
    pin1.local_pos_um = {-0.25 * w_um, 0.0};
    pin1.pad_radius_um = std::min(150.0, 0.15 * std::min(w_um, h_um));
    pin1.through_hole = through_hole;
    p.pins.push_back(pin1);

    PlacerPin pin2;
    pin2.name = "2";
    pin2.net_name = net2;
    pin2.local_pos_um = {0.25 * w_um, 0.0};
    pin2.pad_radius_um = std::min(150.0, 0.15 * std::min(w_um, h_um));
    pin2.through_hole = through_hole;
    p.pins.push_back(pin2);
    return p;
}

PlacerBoard make_rect_board(const std::string& name, double w_um, double h_um) {
    PlacerBoard b;
    b.name = name;
    b.outline_um = {{0.0, 0.0}, {w_um, 0.0}, {w_um, h_um}, {0.0, h_um}};
    return b;
}

std::uint64_t bits(double value) { return std::bit_cast<std::uint64_t>(value); }

void require_poses_bit_identical(const PlacerBoard& a, const PlacerBoard& b) {
    REQUIRE(a.parts.size() == b.parts.size());
    for (std::size_t i = 0; i < a.parts.size(); ++i) {
        INFO("Part index " << i << " ref " << a.parts[i].ref);
        REQUIRE(bits(a.parts[i].pos_um.x) == bits(b.parts[i].pos_um.x));
        REQUIRE(bits(a.parts[i].pos_um.y) == bits(b.parts[i].pos_um.y));
        REQUIRE(bits(a.parts[i].angle_deg) == bits(b.parts[i].angle_deg));
        REQUIRE(a.parts[i].side == b.parts[i].side);
    }
}

void require_pose_bit_identical(const LegalizePose& a, const LegalizePose& b) {
    REQUIRE(a.found == b.found);
    if (!a.found) return;
    REQUIRE(a.pos_um.x == b.pos_um.x);
    REQUIRE(a.pos_um.y == b.pos_um.y);
    REQUIRE(a.angle_deg == b.angle_deg);
    REQUIRE(a.side == b.side);
    REQUIRE(a.key == b.key);
}

// Build a synthetic dense board with `part_count` parts (fixed + movable), obstacles, cutouts,
// keepouts, and nets sized cleanly for 150, 300, or 600 parts.
PlacerBoard make_synthetic_dense_board(int part_count, std::uint64_t seed) {
    TestRng rng(seed);
    const int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(part_count))));
    const int rows = (part_count + cols - 1) / cols;
    const double pitch_um = 4000.0;
    const double board_w = (cols + 4) * pitch_um;
    const double board_h = (rows + 4) * pitch_um;
    PlacerBoard board = make_rect_board("dense_" + std::to_string(part_count), board_w, board_h);

    // Add one interior cutout and one board keepout near the center.
    const double cx = 0.5 * board_w;
    const double cy = 0.5 * board_h;
    board.cutouts_um.push_back({{cx - 1800.0, cy - 1200.0},
                                {cx + 1800.0, cy - 1200.0},
                                {cx + 1800.0, cy + 1200.0},
                                {cx - 1800.0, cy + 1200.0}});
    board.keepouts.push_back(PlacerKeepout::from_box(
        "KO_CENTER", {cx + 3500.0, cy - 1500.0, cx + 6500.0, cy + 1500.0},
        PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Front));

    const int fixed_count = std::max(4, part_count / 15);
    const int net_count = std::max(8, part_count / 3);
    for (int ni = 0; ni < net_count; ++ni) {
        board.nets.push_back({"N" + std::to_string(ni), 1.0 + 0.25 * (ni % 4), 0.0});
    }

    // Place fixed parts safely away from the center cutout/keepout.
    for (int i = 0; i < fixed_count; ++i) {
        const double fx = 3000.0 + static_cast<double>(i % cols) * pitch_um;
        const double fy = (i / cols == 0) ? 2500.0 : (board_h - 2500.0);
        const std::string n1 = "N" + std::to_string(i % net_count);
        const std::string n2 = "N" + std::to_string((i + 1) % net_count);
        board.parts.push_back(
            make_part("FIX" + std::to_string(i), 2200.0, 1600.0, {fx, fy}, true, n1, n2));
    }

    // Add movable parts with clustered targets (forcing real overlap resolution and covered runs).
    for (int i = fixed_count; i < part_count; ++i) {
        const int idx = i - fixed_count;
        const double w = (idx % 7 == 0) ? 2400.0 : ((idx % 3 == 0) ? 1800.0 : 1400.0);
        const double h = (idx % 5 == 0) ? 1600.0 : 1200.0;
        // Cluster targets near the middle band of the board to stress run pruning.
        const double tx = rng.range(0.18 * board_w, 0.82 * board_w);
        const double ty = rng.range(0.18 * board_h, 0.82 * board_h);
        const std::string n1 = "N" + std::to_string(idx % net_count);
        const std::string n2 = "N" + std::to_string((idx * 3 + 1) % net_count);
        PlacerPart p = make_part("U" + std::to_string(i), w, h, {tx, ty}, false, n1, n2);
        p.allowed_rotations_deg = {0, 90};
        board.parts.push_back(std::move(p));
    }
    return board;
}

}  // namespace

TEST_CASE("CoveredRunSet merges overlapping runs and skips ascending, descending, and uniform grids",
          "[legalize_runs]") {
    CoveredRunSet runs;
    runs.reserve(6);
    runs.add_run(std::numeric_limits<double>::quiet_NaN(), 5.0);
    runs.add_run(10.0, 10.0);
    runs.add_run(20.0, 15.0);
    runs.add_run(10.0, 20.0);
    runs.add_run(15.0, 25.0);
    runs.add_run(25.0, 35.0);  // Touching at 25.0 keeps 25.0 uncovered.
    runs.add_run(50.0, 60.0);
    runs.finalize();

    REQUIRE_FALSE(runs.empty());
    REQUIRE(runs.run_count() == 3);
    REQUIRE(runs.runs()[0].lo == 10.0);
    REQUIRE(runs.runs()[0].hi == 25.0);
    REQUIRE(runs.runs()[1].lo == 25.0);
    REQUIRE(runs.runs()[1].hi == 35.0);
    REQUIRE(runs.runs()[2].lo == 50.0);
    REQUIRE(runs.runs()[2].hi == 60.0);

    REQUIRE_FALSE(runs.contains(10.0));
    REQUIRE(runs.contains(10.5));
    REQUIRE_FALSE(runs.contains(25.0));
    REQUIRE(runs.contains(30.0));
    REQUIRE_FALSE(runs.contains(35.0));
    REQUIRE(runs.next_uncovered_right(12.0) == 25.0);
    REQUIRE(runs.next_uncovered_right(25.0) == 25.0);
    REQUIRE(runs.next_uncovered_left(30.0) == 25.0);
    REQUIRE(runs.next_uncovered_left(40.0) == 40.0);

    // Ascending skip across a sorted coordinate vector.
    const std::vector<double> xs = {5.0, 10.0, 12.0, 18.0, 24.0, 25.0, 28.0, 34.0, 35.0, 55.0, 70.0};
    std::size_t cursor_r = 0;
    std::uint64_t pruned_r = 0;
    std::vector<double> visited_r;
    for (std::size_t idx = 0; idx < xs.size();) {
        idx = runs.skip_covered_ascending(xs, idx, cursor_r, &pruned_r);
        if (idx >= xs.size()) break;
        visited_r.push_back(xs[idx]);
        ++idx;
    }
    REQUIRE(visited_r == std::vector<double>{5.0, 10.0, 25.0, 35.0, 70.0});
    REQUIRE(pruned_r == 6);

    // Descending skip across the same sorted coordinate vector.
    std::size_t cursor_l = runs.run_count();
    std::uint64_t pruned_l = 0;
    std::vector<double> visited_l;
    for (std::size_t cnt = xs.size(); cnt > 0;) {
        cnt = runs.skip_covered_descending(xs, cnt, cursor_l, &pruned_l);
        if (cnt == 0) break;
        visited_l.push_back(xs[cnt - 1]);
        --cnt;
    }
    REQUIRE(visited_l == std::vector<double>{70.0, 35.0, 25.0, 10.0, 5.0});
    REQUIRE(pruned_l == 6);

    // Uniform grid skipping in both directions.
    std::size_t gcur_r = 0;
    std::uint64_t gpruned_r = 0;
    std::vector<std::int64_t> grid_right;
    for (std::int64_t ix = 0; ix <= 14;) {
        ix = runs.skip_grid_right(0.0, 5.0, ix, 14, gcur_r, &gpruned_r);
        if (ix > 14) break;
        grid_right.push_back(ix);
        ++ix;
    }
    // 0, 5, 10, 25, 35, 40, 45, 50, 60, 65, 70 -> indices 0,1,2,5,7,8,9,10,12,13,14
    REQUIRE(grid_right == std::vector<std::int64_t>{0, 1, 2, 5, 7, 8, 9, 10, 12, 13, 14});
    REQUIRE(gpruned_r == 4);

    std::size_t gcur_l = runs.run_count();
    std::uint64_t gpruned_l = 0;
    std::vector<std::int64_t> grid_left;
    for (std::int64_t ix = 14; ix >= 0;) {
        ix = runs.skip_grid_left(0.0, 5.0, ix, 0, gcur_l, &gpruned_l);
        if (ix < 0) break;
        grid_left.push_back(ix);
        --ix;
    }
    REQUIRE(grid_left == std::vector<std::int64_t>{14, 13, 12, 10, 9, 8, 7, 5, 2, 1, 0});
    REQUIRE(gpruned_l == 4);

    // Defensive non-positive step check.
    std::size_t bad_cur = 0;
    REQUIRE(runs.skip_grid_right(0.0, 0.0, 3, 10, bad_cur) == 3);
    REQUIRE(runs.skip_grid_left(0.0, -1.0, 3, 0, bad_cur) == 3);

    // Clear resets to empty.
    runs.clear();
    REQUIRE(runs.empty());
    REQUIRE_FALSE(runs.contains(15.0));
}

TEST_CASE("Blocked-run projections cover box, non-convex cutout, and L-shaped outline soundly",
          "[legalize_runs]") {
    const Box cw{-500.0, -500.0, 500.0, 500.0};
    const Box obs{2000.0, 2000.0, 4000.0, 4000.0};

    // Overlapping Y with zero gap and positive gap.
    REQUIRE_FALSE(blocked_run_for_box(cw, 3000.0, -1.0, obs).has_value());
    const auto r0 = blocked_run_for_box(cw, 3000.0, 0.0, obs);
    REQUIRE(r0.has_value());
    REQUIRE(r0->covers(3000.0));
    REQUIRE_FALSE(r0->covers(1500.0));
    REQUIRE_FALSE(r0->covers(4500.0));

    const auto r_gap = blocked_run_for_box(cw, 3000.0, 250.0, obs);
    REQUIRE(r_gap.has_value());
    REQUIRE(r_gap->covers(1300.0));
    REQUIRE(r_gap->covers(4700.0));
    REQUIRE_FALSE(r_gap->covers(1250.0));

    // Near-corner Y within gap radius (dy = 150 < 250 => dx < 200).
    const auto r_corner = blocked_run_for_box(cw, 4650.0, 250.0, obs);
    REQUIRE(r_corner.has_value());
    REQUIRE(r_corner->covers(1350.0));
    REQUIRE_FALSE(r_corner->covers(1299.0));

    // Far Y outside gap radius.
    REQUIRE_FALSE(blocked_run_for_box(cw, 5000.0, 250.0, obs).has_value());

    // Non-convex triangle obstacle with positive edge rule.
    const std::vector<Vec2> tri = {{2000.0, 2000.0}, {5000.0, 2000.0}, {3500.0, 5000.0}};
    CoveredRunSet tri_runs;
    append_blocked_runs_for_polygon_obstacle(cw, 3000.0, 200.0, tri, tri_runs);
    tri_runs.finalize();
    REQUIRE(tri_runs.contains(3500.0));
    REQUIRE_FALSE(tri_runs.contains(500.0));

    // L-shaped board outline: top-right quadrant [5000..10000] x [5000..10000] is cut away.
    const std::vector<Vec2> l_outline = {
        {0.0, 0.0}, {10000.0, 0.0}, {10000.0, 5000.0},
        {5000.0, 5000.0}, {5000.0, 10000.0}, {0.0, 10000.0},
    };
    CoveredRunSet out_runs;
    append_blocked_runs_for_outline_outside(cw, 7500.0, 250.0, l_outline, out_runs);
    out_runs.finalize();
    REQUIRE(out_runs.contains(7500.0));   // In missing upper-right notch.
    REQUIRE(out_runs.contains(500.0));    // Too close to left edge (500 - 500 < 250).
    REQUIRE_FALSE(out_runs.contains(2500.0));

    // Row completely outside outline Y bounds blocks the entire row.
    CoveredRunSet oob_row;
    append_blocked_runs_for_outline_outside(cw, 12000.0, 250.0, l_outline, oob_row);
    oob_row.finalize();
    REQUIRE(oob_row.contains(2500.0));
}

TEST_CASE("Outward contact-site generator sorts deterministically by displacement and fixed tie-break",
          "[legalize_runs]") {
    PlacerBoard board = make_rect_board("contact_sites", 20000.0, 20000.0);
    board.parts.push_back(make_part("FIX1", 3000.0, 3000.0, {10000.0, 10000.0}, true));
    board.parts.push_back(make_part("U1", 2000.0, 2000.0, {10000.0, 10000.0}, false));
    board.keepouts.push_back(PlacerKeepout::from_box("KO1", {3000.0, 3000.0, 5000.0, 5000.0}));
    board.cutouts_um.push_back({{15000.0, 3000.0}, {17000.0, 3000.0}, {17000.0, 5000.0}, {15000.0, 5000.0}});

    FloorplanSpec fp;
    FloorplanBlock blk;
    blk.name = "EXCL";
    blk.refs = {"FIX1"};
    blk.hard_fence_um = FloorplanBox{8000.0, 8000.0, 12000.0, 12000.0};
    blk.hard_fence_exclusive = true;
    fp.blocks.push_back(blk);

    PlacerOptions opts;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 1000.0;

    const std::vector<std::uint8_t> active = {1, 0};
    const ContactSiteGrid grid =
        build_contact_site_grid(board, fp, opts, 1, {10000.0, 10000.0}, 0.0, PlacerSide::Front, active);
    REQUIRE(grid.valid);
    REQUIRE_FALSE(grid.sorted_xs.empty());
    REQUIRE_FALSE(grid.sorted_ys.empty());

    // Exact contact edge around FIX1 (right edge = 10000 + 1500 + 250 + 1000 = 12750).
    REQUIRE(std::find(grid.sorted_xs.begin(), grid.sorted_xs.end(), 12750.0) != grid.sorted_xs.end());

    const auto sites = generate_outward_contact_sites(grid, {10000.0, 10000.0});
    REQUIRE(sites.size() == grid.sorted_xs.size() * grid.sorted_ys.size());
    for (std::size_t i = 1; i < sites.size(); ++i) {
        REQUIRE_FALSE(sites[i] < sites[i - 1]);
    }
    REQUIRE(sites.front().pos_um.x == 10000.0);
    REQUIRE(sites.front().pos_um.y == 10000.0);
    REQUIRE(sites.front().disp_nm == 0);

    // Bounded top-K sites match prefix of full outward list.
    const auto top10 = generate_outward_contact_sites(grid, {10000.0, 10000.0}, 10);
    REQUIRE(top10.size() == 10);
    for (std::size_t i = 0; i < 10; ++i) {
        REQUIRE(top10[i] == sites[i]);
    }
}

TEST_CASE("Pruned legalizer matches unpruned reference bit-for-bit across randomized layouts with obstacles, cutouts, keepouts, and tight corridors",
          "[legalize_runs]") {
    for (std::uint64_t seed = 101; seed <= 108; ++seed) {
        TestRng rng(seed);
        PlacerBoard board;
        board.name = "rand_" + std::to_string(seed);
        if (seed % 2 == 0) {
            // Rectangular outline.
            board.outline_um = {{0.0, 0.0}, {32000.0, 0.0}, {32000.0, 26000.0}, {0.0, 26000.0}};
        } else {
            // Non-convex L-shaped outline.
            board.outline_um = {{0.0, 0.0}, {32000.0, 0.0}, {32000.0, 14000.0},
                                {18000.0, 14000.0}, {18000.0, 26000.0}, {0.0, 26000.0}};
        }

        // Add rectangular and triangular cutouts plus board keepouts.
        board.cutouts_um.push_back(
            {{6000.0, 5000.0}, {9500.0, 5000.0}, {9500.0, 8500.0}, {6000.0, 8500.0}});
        if (seed % 3 == 0) {
            board.cutouts_um.push_back({{22000.0, 3000.0}, {26000.0, 3000.0}, {24000.0, 6500.0}});
        }
        board.keepouts.push_back(PlacerKeepout::from_box(
            "KO_FRONT", {12000.0, 9000.0, 16000.0, 12500.0}, PlacerKeepoutKind::FootprintForbid,
            PlacerSidePreference::Front));
        // Keepout with an internal window cutout (valid pocket inside keepout).
        PlacerKeepout ko_win = PlacerKeepout::from_box(
            "KO_WIN", {2000.0, 16000.0, 9000.0, 23000.0}, PlacerKeepoutKind::FootprintForbid,
            PlacerSidePreference::Any);
        ko_win.cutouts_um.push_back(
            {{3500.0, 17500.0}, {7500.0, 17500.0}, {7500.0, 21500.0}, {3500.0, 21500.0}});
        board.keepouts.push_back(std::move(ko_win));

        board.nets.push_back({"SIG0", 1.5, 0.0});
        board.nets.push_back({"SIG1", 1.0, 150.0});
        board.nets.push_back({"PWR", 2.0, 0.0});

        // Two fixed parts creating a tight corridor around x = 14000.
        PlacerPart f1 = make_part("F1", 3000.0, 3000.0, {12000.0, 3500.0}, true, "PWR", "SIG0");
        f1.local_keepouts_um.push_back({1500.0, -500.0, 2000.0, 500.0});
        board.parts.push_back(std::move(f1));
        board.parts.push_back(make_part("F2", 3000.0, 3000.0, {18000.0, 3500.0}, true, "SIG0", "SIG1"));

        const int movable_count = 10 + static_cast<int>(seed % 5);
        for (int i = 0; i < movable_count; ++i) {
            const double w = (i % 3 == 0) ? 2600.0 : 1800.0;
            const double h = (i % 2 == 0) ? 1600.0 : 1200.0;
            const double tx = rng.range(2000.0, 29000.0);
            const double ty = rng.range(2000.0, 23000.0);
            const std::string n1 = (i % 2 == 0) ? "SIG0" : "SIG1";
            const std::string n2 = (i % 3 == 0) ? "PWR" : "SIG1";
            PlacerPart p = make_part("M" + std::to_string(i), w, h, {tx, ty}, false, n1, n2,
                                     i == 0 && (seed % 2 == 0));
            p.allowed_rotations_deg = {0, 90};
            board.parts.push_back(std::move(p));
        }

        FloorplanSpec fp;
        if (seed % 2 == 1) {
            FloorplanBlock blk;
            blk.name = "ANALOG";
            blk.refs = {"M1"};
            blk.hard_fence_um = FloorplanBox{1000.0, 1000.0, 16000.0, 13000.0};
            blk.hard_fence_exclusive = false;
            blk.preferred_side = PlacerSidePreference::Front;
            blk.hard_side = true;
            fp.blocks.push_back(blk);

            FloorplanBlock blk2;
            blk2.name = "DIGITAL";
            blk2.refs = {"M2"};
            fp.blocks.push_back(blk2);

            FloorplanKeepAway ka;
            ka.block_a = "ANALOG";
            ka.block_b = "DIGITAL";
            ka.min_distance_um = 1500.0;
            ka.hard = true;
            fp.keep_away.push_back(ka);
        }

        PlacerOptions opts;
        opts.courtyard_margin_um = 250.0;
        opts.placement_grid_um = 1000.0;
        opts.outline_margin_um = (seed % 2 == 0) ? 300.0 : 0.0;
        opts.allow_side_flip = (seed % 4 == 0);

        LegalizeRunOptions run_opts;
        run_opts.hpwl_weight = (seed % 2 == 0) ? 0.35 : 0.0;
        run_opts.max_grid_steps_per_axis = 40;

        const PlacerBoard initial = board;
        PlacerBoard board_ref = board;
        PlacerBoard board_pruned = board;

        const LegalizeBoardResult ref_res =
            legalize_board_reference(board_ref, fp, opts, run_opts);
        const LegalizeBoardResult pruned_res =
            legalize_board_pruned(board_pruned, fp, opts, run_opts);

        INFO("Seed " << seed);
        REQUIRE(pruned_res.ok == ref_res.ok);
        REQUIRE(pruned_res.movable_parts == ref_res.movable_parts);
        REQUIRE(pruned_res.placed_parts == ref_res.placed_parts);
        REQUIRE(pruned_res.unplaced_parts == ref_res.unplaced_parts);
        require_poses_bit_identical(board_ref, board_pruned);

        REQUIRE(pruned_res.ok);
        REQUIRE(pruned_res.stats.coordinates_pruned_by_runs > 0);
        REQUIRE(pruned_res.stats.legality_checks_run < ref_res.stats.legality_checks_run);

        const PlacerLegalityReport leg = verify_placement_legality(board_pruned, fp, opts, &initial);
        REQUIRE(leg.ok);
    }
}

TEST_CASE("Tight corridor pocket only reachable via exact contact site matches reference bit-for-bit",
          "[legalize_runs]") {
    // Two fixed obstacles leave a 2500 um wide corridor between x = 5000 and x = 7500.
    // A 2000 um part with 250 um courtyard gap on both sides fits ONLY at x = 6250,
    // which is off the 1000 um grid and found solely via neighbor contact edges.
    PlacerBoard board = make_rect_board("tight_corridor", 14000.0, 10000.0);
    board.parts.push_back(make_part("LEFT", 4000.0, 9000.0, {3000.0, 5000.0}, true));
    board.parts.push_back(make_part("RIGHT", 4000.0, 9000.0, {9500.0, 5000.0}, true));
    PlacerPart m = make_part("FIT", 2000.0, 2000.0, {6100.0, 5000.0}, false);
    m.allowed_rotations_deg = {0};
    board.parts.push_back(std::move(m));

    FloorplanSpec fp;
    PlacerOptions opts;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 1000.0;

    LegalizeRunOptions run_opts;
    run_opts.include_neighbor_contact_edges = true;
    run_opts.include_grid_lines = true;

    const std::vector<std::uint8_t> active = {1, 1, 0};
    LegalizeRunStats ref_stats{};
    LegalizeRunStats pruned_stats{};
    const LegalizePose ref_pose = find_best_legal_pose_reference(
        board, fp, opts, 2, {6100.0, 5000.0}, 0.0, PlacerSide::Front, active, run_opts, &ref_stats);
    const LegalizePose pruned_pose = find_best_legal_pose_pruned(
        board, fp, opts, 2, {6100.0, 5000.0}, 0.0, PlacerSide::Front, active, run_opts,
        &pruned_stats);

    REQUIRE(ref_pose.found);
    require_pose_bit_identical(ref_pose, pruned_pose);
    REQUIRE(pruned_pose.pos_um.x == Catch::Approx(6250.0).margin(1e-6));
    REQUIRE(is_legalize_pose_valid(board, fp, opts, 2, pruned_pose.pos_um, pruned_pose.angle_deg,
                                   pruned_pose.side, active));
    REQUIRE(pruned_stats.coordinates_pruned_by_runs > 0);
}

TEST_CASE("TrialMoveStaging performs zero shared-state writes on rejected multi-part proposals and commits atomically on accept",
          "[legalize_runs]") {
    PlacerBoard board = make_rect_board("staging_test", 24000.0, 16000.0);
    board.nets.push_back({"NET_A", 2.0, 0.0});
    board.nets.push_back({"NET_B", 1.5, 0.0});
    board.nets.push_back({"NET_C", 1.0, 0.0});

    // Fixed anchor on left, three movable parts in a row, fixed blocker on right.
    board.parts.push_back(make_part("FIX1", 2000.0, 2000.0, {3000.0, 8000.0}, true, "NET_A", "NET_C"));
    board.parts.push_back(make_part("U1", 2000.0, 2000.0, {16000.0, 8000.0}, false, "NET_A", "NET_B"));
    board.parts.push_back(make_part("U2", 2000.0, 2000.0, {8000.0, 8000.0}, false, "NET_B", "NET_C"));
    board.parts.push_back(make_part("U3", 2000.0, 2000.0, {12000.0, 8000.0}, false, "NET_C", "NET_A"));
    board.parts.push_back(make_part("FIX2", 2000.0, 2000.0, {21000.0, 8000.0}, true));

    board.keepouts.push_back(PlacerKeepout::from_box("KO_TOP", {10000.0, 12000.0, 14000.0, 15000.0}));

    FloorplanSpec fp;
    PlacerOptions opts;
    opts.courtyard_margin_um = 250.0;
    const std::vector<std::uint8_t> active(board.parts.size(), std::uint8_t{1});

    PlacementSharedState shared = PlacementSharedState::build(board, opts);
    REQUIRE(shared.counters().total_writes() == 0);
    REQUIRE(shared.counters().commits == 0);
    const double initial_hpwl = shared.total_weighted_hpwl();
    REQUIRE(initial_hpwl == Catch::Approx(compute_weighted_hpwl(board)).margin(1e-9));

    TrialMoveStaging staging;
    staging.reset_for_state(shared);

    // 1. Rejected multi-part trial: P1 collides with WALL, P2 enters keepout.
    staging.begin_trial();
    staging.stage_part(shared, board, 1, {{20500.0, 8000.0}, 0.0, PlacerSide::Front});
    staging.stage_part(shared, board, 2, {{12000.0, 13000.0}, 0.0, PlacerSide::Front});
    REQUIRE(staging.is_staged(1));
    REQUIRE(staging.is_staged(2));
    REQUIRE_FALSE(staging.is_staged(3));
    const TrialMoveEvaluation rej_obs = staging.evaluate(shared, board, fp, opts, active);
    REQUIRE_FALSE(rej_obs.legal);
    staging.discard();
    REQUIRE(shared.counters().pose_writes == 0);
    REQUIRE(shared.counters().spatial_grid_writes == 0);
    REQUIRE(shared.counters().net_state_writes == 0);
    REQUIRE(shared.counters().total_writes() == 0);
    REQUIRE(shared.counters().commits == 0);
    REQUIRE(shared.pose(1).pos_um.x == 16000.0);
    REQUIRE(shared.pose(2).pos_um.x == 8000.0);
    REQUIRE(shared.total_weighted_hpwl() == initial_hpwl);

    // 2. Rejected multi-part trial: two staged parts collide with each other at their new poses.
    staging.begin_trial();
    staging.stage_part(shared, board, 1, {{10000.0, 4000.0}, 0.0, PlacerSide::Front});
    staging.stage_part(shared, board, 2, {{10500.0, 4000.0}, 0.0, PlacerSide::Front});
    const TrialMoveEvaluation rej_pair = staging.evaluate(shared, board, fp, opts, active);
    REQUIRE_FALSE(rej_pair.legal);
    staging.discard();
    REQUIRE(shared.counters().total_writes() == 0);

    // 3. Rejected trial: moving a locked part is illegal and writes nothing.
    staging.begin_trial();
    staging.stage_part(shared, board, 0, {{5000.0, 4000.0}, 0.0, PlacerSide::Front});
    const TrialMoveEvaluation rej_locked = staging.evaluate(shared, board, fp, opts, active);
    REQUIRE_FALSE(rej_locked.legal);
    staging.discard();
    REQUIRE(shared.counters().total_writes() == 0);

    // 4. Legal swap of P1 (at 16000) and P2 (at 8000): verify zero writes BEFORE commit,
    //    exact HPWL delta prediction, and atomic commit updates.
    staging.begin_trial();
    staging.stage_swap(shared, board, 1, 2, true);
    REQUIRE(staging.staged_moves().size() == 2);
    REQUIRE(staging.effective_pose(shared, 1).pos_um.x == 8000.0);
    REQUIRE(staging.effective_pose(shared, 2).pos_um.x == 16000.0);
    REQUIRE(staging.effective_courtyard(shared, 1).x0 == Catch::Approx(7000.0));
    const TrialMoveEvaluation acc_swap = staging.evaluate(shared, board, fp, opts, active);
    REQUIRE(acc_swap.legal);
    REQUIRE(acc_swap.nets_evaluated > 0);
    REQUIRE(shared.counters().total_writes() == 0);

    // Predict expected HPWL by checking an independent copy of the board.
    PlacerBoard expected_board = board;
    expected_board.parts[1].pos_um = {8000.0, 8000.0};
    expected_board.parts[2].pos_um = {16000.0, 8000.0};
    const double expected_hpwl = compute_weighted_hpwl(expected_board);
    REQUIRE(acc_swap.new_total_hpwl_um == Catch::Approx(expected_hpwl).margin(1e-9));
    REQUIRE(acc_swap.hpwl_delta_um == Catch::Approx(expected_hpwl - initial_hpwl).margin(1e-9));

    REQUIRE(staging.commit(shared, &board));
    REQUIRE(shared.counters().commits == 1);
    REQUIRE(shared.counters().pose_writes == 2);
    REQUIRE(shared.counters().spatial_grid_writes == 2);
    REQUIRE(shared.counters().net_state_writes == acc_swap.nets_evaluated);
    REQUIRE(shared.total_weighted_hpwl() == Catch::Approx(expected_hpwl).margin(1e-9));
    REQUIRE(shared.recompute_exact_total_hpwl() == Catch::Approx(expected_hpwl).margin(1e-9));
    REQUIRE(board.parts[1].pos_um.x == 8000.0);
    REQUIRE(board.parts[2].pos_um.x == 16000.0);
    REQUIRE(verify_placement_legality(board, fp, opts).ok);

    // 5. Commit without prior evaluate() (3-way cyclic relocation with overwrite in same trial).
    staging.begin_trial();
    staging.stage_part(shared, board, 3, {{12000.0, 4500.0}, 0.0, PlacerSide::Front});
    staging.stage_part(shared, board, 3, {{12000.0, 5000.0}, 90.0, PlacerSide::Front});
    REQUIRE(staging.staged_moves().size() == 1);
    REQUIRE(staging.commit(shared, &board));
    REQUIRE(shared.counters().commits == 2);
    REQUIRE(board.parts[3].pos_um.y == 5000.0);
    REQUIRE(board.parts[3].angle_deg == 90.0);
    REQUIRE(shared.total_weighted_hpwl() == Catch::Approx(compute_weighted_hpwl(board)).margin(1e-9));

    // Empty commit returns false; sync_to_board and query_y_band work cleanly.
    REQUIRE_FALSE(staging.commit(shared, &board));
    PlacerBoard synced = board;
    synced.parts[3].pos_um = {0.0, 0.0};
    shared.sync_to_board(synced);
    REQUIRE(synced.parts[3].pos_um.y == 5000.0);
    std::vector<std::size_t> band_hits;
    shared.query_y_band(4000.0, 6000.0, band_hits);
    REQUIRE(std::find(band_hits.begin(), band_hits.end(), std::size_t{3}) != band_hits.end());
}

TEST_CASE("Synthetic dense 150-, 300-, and 600-part boards legalize cleanly with high covered-run pruning, reference equivalence, and 1-thread vs 4-thread staging determinism",
          "[legalize_runs]") {
    FloorplanSpec fp;
    PlacerOptions opts;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 1000.0;

    for (int count : {150, 300, 600}) {
        PlacerBoard board = make_synthetic_dense_board(count, 51000ULL + static_cast<std::uint64_t>(count));
        const PlacerBoard initial = board;

        LegalizeRunOptions run_opts;
        run_opts.hpwl_weight = 0.0;
        run_opts.include_grid_lines = true;
        run_opts.include_neighbor_contact_edges = true;
        run_opts.max_grid_steps_per_axis = 48;
        run_opts.contact_search_radius_um = 8000.0;

        PlacerBoard board_run1 = board;
        PlacerBoard board_run2 = board;
        const LegalizeBoardResult res1 = legalize_board_pruned(board_run1, fp, opts, run_opts);
        const LegalizeBoardResult res2 = legalize_board_pruned(board_run2, fp, opts, run_opts);

        INFO("Dense part count = " << count
             << ", total_sites = " << res1.stats.total_grid_sites
             << ", pruned_by_runs = " << res1.stats.coordinates_pruned_by_runs
             << ", pruned_by_bound = " << res1.stats.coordinates_pruned_by_bound
             << ", legality_checks = " << res1.stats.legality_checks_run
             << ", pruned_fraction = " << res1.stats.pruned_fraction());

        REQUIRE(res1.ok);
        REQUIRE(res1.placed_parts == res1.movable_parts);
        REQUIRE(res1.unplaced_parts.empty());
        REQUIRE(res1.stats.coordinates_pruned_by_runs > 0);
        REQUIRE(res1.stats.pruned_fraction() > 0.5);

        // Repeat-run determinism.
        require_poses_bit_identical(board_run1, board_run2);
        REQUIRE(res1.stats.total_grid_sites == res2.stats.total_grid_sites);
        REQUIRE(res1.stats.coordinates_pruned_by_runs == res2.stats.coordinates_pruned_by_runs);
        REQUIRE(res1.stats.legality_checks_run == res2.stats.legality_checks_run);

        // Full board legality check via HyperRoute's exact verifier.
        const PlacerLegalityReport leg = verify_placement_legality(board_run1, fp, opts, &initial);
        REQUIRE(leg.ok);

        // Verify exact bit-for-bit pose equivalence against unpruned reference on sampled
        // movable parts in the dense finalized state (removing one part and re-legalizing it).
        const std::vector<std::size_t> sample_indices = {
            static_cast<std::size_t>(count / 4),
            static_cast<std::size_t>(count / 2),
            static_cast<std::size_t>((3 * count) / 4),
        };
        for (std::size_t idx : sample_indices) {
            if (board_run1.parts[idx].locked) continue;
            std::vector<std::uint8_t> active(board_run1.parts.size(), std::uint8_t{1});
            active[idx] = 0;
            const Vec2 target = initial.parts[idx].pos_um;
            LegalizeRunStats ref_s{};
            LegalizeRunStats prn_s{};
            const LegalizePose ref_p = find_best_legal_pose_reference(
                board_run1, fp, opts, idx, target, 0.0, PlacerSide::Front, active, run_opts,
                &ref_s);
            const LegalizePose prn_p = find_best_legal_pose_pruned(
                board_run1, fp, opts, idx, target, 0.0, PlacerSide::Front, active, run_opts,
                &prn_s);
            require_pose_bit_identical(ref_p, prn_p);
            REQUIRE(prn_p.found);
            REQUIRE(prn_s.legality_checks_run < ref_s.legality_checks_run);
        }

        // All workers read the same committed grid and net values.
        {
            PlacementSharedState shared = PlacementSharedState::build(board_run1, opts);
            const std::vector<std::uint8_t> all_active(board_run1.parts.size(), std::uint8_t{1});

            // Collect first movable indices to generate 48 multi-part swap & shift proposals.
            std::vector<std::size_t> movs;
            for (std::size_t i = 0; i < board_run1.parts.size(); ++i) {
                if (!board_run1.parts[i].locked) movs.push_back(i);
            }
            std::vector<TrialMoveProposal> proposals;
            proposals.reserve(48);
            for (std::size_t k = 0; k < 48 && 2 * k + 1 < movs.size(); ++k) {
                const std::size_t a = movs[2 * k];
                const std::size_t b = movs[2 * k + 1];
                TrialMoveProposal prop;
                if (k % 3 == 0) {
                    // Swap positions of a and b.
                    PartPoseState pa = shared.pose(a);
                    PartPoseState pb = shared.pose(b);
                    std::swap(pa.pos_um, pb.pos_um);
                    prop.moves = {{a, pa}, {b, pb}};
                } else if (k % 3 == 1) {
                    // Small nudge of a + rotation of b.
                    PartPoseState pa = shared.pose(a);
                    PartPoseState pb = shared.pose(b);
                    pa.pos_um.x += 500.0;
                    pb.angle_deg = (pb.angle_deg == 0.0) ? 90.0 : 0.0;
                    prop.moves = {{a, pa}, {b, pb}};
                } else {
                    // Deliberate collision proposal (a moved onto b's pose while b stays near).
                    PartPoseState pa = shared.pose(a);
                    pa.pos_um = shared.pose(b).pos_um;
                    prop.moves = {{a, pa}};
                }
                proposals.push_back(std::move(prop));
            }

            const auto eval_1t = evaluate_trial_proposals_parallel(
                shared, board_run1, fp, opts, all_active, proposals, 1);
            const auto eval_4t = evaluate_trial_proposals_parallel(
                shared, board_run1, fp, opts, all_active, proposals, 4);

            const auto eval_8t = evaluate_trial_proposals_parallel(
                shared, board_run1, fp, opts, all_active, proposals, 8);
            REQUIRE(eval_8t.size() == proposals.size());
            REQUIRE(shared.counters().total_writes() == 0);
            REQUIRE(eval_1t.size() == proposals.size());
            REQUIRE(eval_4t.size() == proposals.size());
            bool saw_legal = false;
            bool saw_illegal = false;
            for (std::size_t k = 0; k < proposals.size(); ++k) {
                REQUIRE(eval_1t[k].legal == eval_4t[k].legal);
                REQUIRE(bits(eval_1t[k].hpwl_delta_um) == bits(eval_4t[k].hpwl_delta_um));
                REQUIRE(bits(eval_1t[k].new_total_hpwl_um) == bits(eval_4t[k].new_total_hpwl_um));
                REQUIRE(eval_1t[k].nets_evaluated == eval_4t[k].nets_evaluated);
                REQUIRE(eval_1t[k].legal == eval_8t[k].legal);
                REQUIRE(bits(eval_1t[k].hpwl_delta_um) == bits(eval_8t[k].hpwl_delta_um));
                REQUIRE(bits(eval_1t[k].new_total_hpwl_um) == bits(eval_8t[k].new_total_hpwl_um));
                REQUIRE(eval_1t[k].nets_evaluated == eval_8t[k].nets_evaluated);
                saw_legal |= eval_1t[k].legal;
                saw_illegal |= !eval_1t[k].legal;
            }
            REQUIRE(saw_legal);
            REQUIRE(saw_illegal);
        }
    }
}

TEST_CASE("Polygon hard fences, panel keepouts, local keepouts, and unplaceable boards match reference bit-for-bit",
          "[legalize_runs]") {
    // Exercise inline header helpers directly.
    const BlockedRun empty_run{10.0, 10.0};
    REQUIRE(empty_run.empty());
    const PartPoseState pose_a{{1000.0, 2000.0}, 0.0, PlacerSide::Front};
    const PartPoseState pose_b{{1000.0, 2000.0}, 0.0, PlacerSide::Front};
    REQUIRE(pose_a == pose_b);

    // Invalid outline returns ok == false cleanly for both reference and pruned.
    PlacerBoard invalid_board;
    invalid_board.name = "invalid";
    FloorplanSpec empty_fp;
    PlacerOptions opts;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 1000.0;
    REQUIRE_FALSE(legalize_board_reference(invalid_board, empty_fp, opts).ok);
    REQUIRE_FALSE(legalize_board_pruned(invalid_board, empty_fp, opts).ok);

    // Board with polygon hard fence (with cutout), box-only keepout, panel keepout,
    // movable part with local keepout and default rotations, plus an oversized unplaceable part.
    PlacerBoard board = make_rect_board("poly_fence_panel", 24000.0, 18000.0);

    // Box-only keepout (empty polygon_um).
    PlacerKeepout box_ko;
    box_ko.name = "BOX_ONLY";
    box_ko.kind = PlacerKeepoutKind::FootprintForbid;
    box_ko.side = PlacerSidePreference::Any;
    box_ko.box_um = {18000.0, 12000.0, 22000.0, 16000.0};
    board.keepouts.push_back(std::move(box_ko));

    // Panel body keepout.
    PlacerKeepout panel_ko;
    panel_ko.name = "PANEL_TAB";
    panel_ko.kind = PlacerKeepoutKind::PanelBody;
    panel_ko.side = PlacerSidePreference::Any;
    panel_ko.box_um = {0.0, 0.0, 3000.0, 3000.0};
    board.keepouts.push_back(std::move(panel_ko));

    // Fixed anchor and two movable parts: one member of polygon fence, one exclusive non-member
    // with its own local_keepouts_um and default (empty) allowed_rotations_deg.
    board.parts.push_back(make_part("FIX0", 2000.0, 2000.0, {15000.0, 4000.0}, true));

    PlacerPart m_in = make_part("MIN1", 1600.0, 1200.0, {6000.0, 9000.0}, false);
    m_in.allowed_rotations_deg.clear();  // Exercises default {0, 90, 180, 270}.
    board.parts.push_back(std::move(m_in));

    PlacerPart m_out = make_part("MOUT1", 1800.0, 1400.0, {12000.0, 9000.0}, false);
    m_out.local_keepouts_um.push_back({900.0, -400.0, 1400.0, 400.0});
    board.parts.push_back(std::move(m_out));

    FloorplanSpec fp;
    FloorplanBlock poly_blk;
    poly_blk.name = "POLY_ZONE";
    poly_blk.refs = {"MIN1"};
    poly_blk.hard_fence_polygon_um = {
        {2000.0, 4000.0}, {12000.0, 4000.0}, {12000.0, 15000.0}, {2000.0, 15000.0}};
    poly_blk.hard_fence_cutouts_um.push_back(
        {{5500.0, 8000.0}, {8500.0, 8000.0}, {8500.0, 11000.0}, {5500.0, 11000.0}});
    poly_blk.hard_fence_exclusive = true;
    fp.blocks.push_back(std::move(poly_blk));

    LegalizeRunOptions run_opts;
    run_opts.max_grid_steps_per_axis = 32;

    const PlacerBoard initial = board;
    PlacerBoard board_ref = board;
    PlacerBoard board_prn = board;
    const LegalizeBoardResult r_ref = legalize_board_reference(board_ref, fp, opts, run_opts);
    const LegalizeBoardResult r_prn = legalize_board_pruned(board_prn, fp, opts, run_opts);
    REQUIRE(r_ref.ok);
    REQUIRE(r_prn.ok);
    require_poses_bit_identical(board_ref, board_prn);
    REQUIRE(verify_placement_legality(board_prn, fp, opts, &initial).ok);

    // Shared state collision_box accessor + empty trial evaluate + empty parallel proposal vector.
    const PlacementSharedState shared = PlacementSharedState::build(board_prn, opts);
    REQUIRE_FALSE(shared.collision_box(0).empty());
    TrialMoveStaging empty_staging(shared.part_count(), shared.net_count());
    empty_staging.begin_trial();
    const std::vector<std::uint8_t> all_active(board_prn.parts.size(), std::uint8_t{1});
    REQUIRE(empty_staging.evaluate(shared, board_prn, fp, opts, all_active).legal);
    REQUIRE(evaluate_trial_proposals_parallel(shared, board_prn, fp, opts, all_active, {}, 2)
                .empty());

    // Unplaceable oversized part fails cleanly in both reference and pruned legalizers.
    PlacerBoard tiny = make_rect_board("tiny", 4000.0, 4000.0);
    tiny.parts.push_back(make_part("HUGE", 6000.0, 6000.0, {2000.0, 2000.0}, false));
    PlacerBoard tiny_ref = tiny;
    PlacerBoard tiny_prn = tiny;
    const LegalizeBoardResult tr = legalize_board_reference(tiny_ref, empty_fp, opts, run_opts);
    const LegalizeBoardResult tp = legalize_board_pruned(tiny_prn, empty_fp, opts, run_opts);
    REQUIRE_FALSE(tr.ok);
    REQUIRE_FALSE(tp.ok);
    REQUIRE(tr.unplaced_parts == std::vector<std::string>{"HUGE"});
    REQUIRE(tp.unplaced_parts == std::vector<std::string>{"HUGE"});
}

namespace {

struct Legalization {
    PlacerBoard board;
    PlacementPairCounts counts;
    std::vector<std::string> unplaced;
    std::string error;
    int relocated = 0;
    bool ok = false;
    double score = 0.0;
};

Legalization run_legalizer(const PlacerBoard& input, const PlacerOptions& options) {
    Legalization result;
    result.board = input;
    result.ok = legalize_placement(result.board, {}, options, input, &result.unplaced,
                                   &result.relocated, &result.error, &result.counts);
    result.score = compute_weighted_hpwl(result.board);
    return result;
}

void require_same_legalization(const Legalization& reference, const Legalization& fast) {
    REQUIRE(fast.ok == reference.ok);
    REQUIRE(fast.error == reference.error);
    REQUIRE(fast.unplaced == reference.unplaced);
    REQUIRE(fast.relocated == reference.relocated);
    REQUIRE(bits(fast.score) == bits(reference.score));
    require_poses_bit_identical(reference.board, fast.board);
}

}  // namespace

TEST_CASE("Fast placement matches every target and obstacle mask on a three by three board",
          "[placer][item510]") {
    PlacerOptions options;
    REQUIRE_FALSE(options.fast_legalize);
    options.placement_grid_um = 500;
    options.courtyard_margin_um = 0;
    const auto cell = [](int i) { return Vec2{500.0 + (i % 3) * 1000, 500.0 + (i / 3) * 1000}; };
    std::uint64_t pruned = 0;
    for (int mask = 0; mask < 512; ++mask) {
        auto input = make_rect_board("small", 3000, 3000);
        for (int i = 0; i < 9; ++i) {
            if (mask & (1 << i))
                input.parts.push_back(make_part("F" + std::to_string(i), 1000, 1000, cell(i), true));
        }
        input.parts.push_back(make_part("U", 1000, 1000, {}, false, "N"));
        input.parts.back().allowed_rotations_deg = {0};
        for (int target = 0; target < 9; ++target) {
            CAPTURE(mask, target);
            input.parts.back().pos_um = cell(target);
            options.fast_legalize = false;
            const auto reference = run_legalizer(input, options);
            REQUIRE(reference.counts.sites_pruned == 0);
            REQUIRE(reference.ok == (mask != 511));
            options.fast_legalize = true;
            const auto fast = run_legalizer(input, options);
            require_same_legalization(reference, fast);
            pruned += fast.counts.sites_pruned;
        }
    }
    CHECK(pruned > 0);
}

TEST_CASE("Fast placement preserves near ties and exact keepout boundaries", "[placer][item510]") {
    TestRng rng(510);
    for (int i = 0; i < 100; ++i) {
        CAPTURE(i);
        auto input = make_rect_board("ties", 12000, 12000);
        const auto side = i % 2 ? PlacerSidePreference::Back : PlacerSidePreference::Front;
        auto ko = PlacerKeepout::from_box("center", {3500, 3000, 8500, 9000},
                                          PlacerKeepoutKind::FootprintForbid, side);
        if (i % 4 == 0) ko.cutouts_um.push_back({{4500, 4500}, {7500, 4500}, {7500, 7500}, {4500, 7500}});
        if (i % 4 == 1) ko.polygon_um = {{3000, 5000}, {7000, 2500}, {9000, 8000}, {5000, 6500}};
        if (i % 4 == 2) ko.kind = PlacerKeepoutKind::PanelCopper;
        input.keepouts.push_back(ko);
        input.cutouts_um.push_back({{750, 9000}, {2500, 9000}, {1250, 10500}});
        input.nets.push_back({"N", i % 2 ? 0.0 : 1.0, 200});
        auto fixed = make_part("J", 1500, 1500, {6000, 6000}, true, "N", "A", i % 5 == 0);
        fixed.local_keepouts_um.push_back({750, -500, 1800, 500});
        input.parts.push_back(fixed);
        for (int k = 0; k < 3; ++k) {
            const double delta = rng.range(-1e-6, 1e-6);
            auto p = make_part("R" + std::to_string(k), 1000, 500 * rng.range_int(1, 3),
                               {6000 + delta, 6000 - delta}, false, "N", "B");
            p.side = rng.range_int(0, 1) ? PlacerSide::Front : PlacerSide::Back;
            p.angle_deg = 90 * rng.range_int(0, 3);
            p.local_courtyard_um.x0 -= rng.range_int(0, 1) * 125;
            input.parts.push_back(p);
        }
        PlacerOptions options;
        options.allow_side_flip = i % 3 != 0;
        options.placement_grid_um = i % 3 == 0 ? 333.3 : 250;
        options.courtyard_margin_um = 250 * rng.range_int(0, 2);
        const auto reference = run_legalizer(input, options);
        options.fast_legalize = true;
        require_same_legalization(reference, run_legalizer(input, options));
    }
}

TEST_CASE("Fast placement stages successful and refused blocker moves", "[placer][item510]") {
    for (double width : {8000.0, 10000.0}) {
        CAPTURE(width);
        auto input = make_rect_board("blockers", width, 6000);
        for (const auto* ref : {"U1", "U2"}) {
            input.parts.push_back(make_part(ref, 4000, 4000, {width / 2, 3000}, false, "N", "B"));
        }
        PlacerOptions options;
        options.placement_grid_um = options.courtyard_margin_um = 500;
        const auto reference = run_legalizer(input, options);
        REQUIRE(reference.ok == (width == 10000));
        REQUIRE(reference.relocated == (reference.ok ? 1 : 0));
        options.fast_legalize = true;
        require_same_legalization(reference, run_legalizer(input, options));
    }
}

TEST_CASE("Production legalization agrees on dense boards with one four and eight workers",
          "[placer][item510]") {
    for (int count : {150, 300, 600}) {
        CAPTURE(count);
        const auto input = make_synthetic_dense_board(count, 51000 + count);
        PlacerOptions options;
        options.placement_grid_um = 1000;
        const auto reference = run_legalizer(input, options);
        REQUIRE(reference.ok);
        REQUIRE(verify_placement_legality(reference.board, {}, options, &input).ok);
        options.fast_legalize = true;
        // A CPU start is serial. Run independent starts on the same read-only input.
        for (int workers : {1, 4, 8}) {
            CAPTURE(workers);
            std::vector<std::future<Legalization>> starts;
            for (int i = 0; i < workers; ++i) {
                starts.push_back(std::async(std::launch::async, [&] { return run_legalizer(input, options); }));
            }
            for (auto& start : starts) {
                const auto fast = start.get();
                require_same_legalization(reference, fast);
                REQUIRE(fast.counts.sites_pruned > 0);
                REQUIRE(fast.counts.legalizer < reference.counts.legalizer);
            }
        }
    }
}

TEST_CASE("Fast placement checks a courtyard that spans more than 64 grid bins", "[placer][item510]") {
    auto input = make_rect_board("wide", 20000, 20000);
    for (int i = 0; i < 100; ++i) {
        const Vec2 pos{500.0 + 1900 * (i % 10), 500.0 + 1900 * (i / 10)};
        auto fixed = make_part("J" + std::to_string(i), 500, 500, pos, true);
        fixed.side = PlacerSide::Back;
        input.parts.push_back(fixed);
    }
    input.parts.push_back(make_part("U", 18000, 18000, {10000, 10000}, false, "N"));
    PlacerOptions options;
    const auto reference = run_legalizer(input, options);
    REQUIRE(reference.ok);
    options.fast_legalize = true;
    require_same_legalization(reference, run_legalizer(input, options));
}
