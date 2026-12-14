// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Issue #139 part 1 (Step H5): bounded memory and exact equivalence of clearance disks,
// track/via/neck stamp tables, and spread_history() for large, valid design rules.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using kr::grid_router::ClearanceStorageStats;
using kr::grid_router::DiskSpans;
using kr::grid_router::GridRouter;
using kr::grid_router::Offset;
using kr::grid_router::RowSpan;
using kr::grid_router::StampRow;
using kr::grid_router::TrackStampClass;
using kr::grid_router::ViaStampClass;
using kr::grid_router::disk_offsets;
using kr::grid_router::len2;
using kr::grid_router::make_disk_spans;
using kr::grid_router::make_track_stamp_class;
using kr::grid_router::make_via_spacing_spans;
using kr::grid_router::make_via_stamp_class;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

RouterOptions base_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string session_text(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "c", "c.dsn");
    return os.str();
}

std::vector<Offset> expand_disk(const DiskSpans& ds) {
    std::vector<Offset> out;
    for (const auto& sp : ds.spans)
        for (int dx = sp.dx0; dx <= sp.dx1; ++dx) out.push_back({dx, sp.dy});
    return out;
}

std::vector<Offset> ref_disk(double r, double g, int nx, int ny) {
    std::vector<Offset> out;
    if (r <= 0.0 || g <= 0.0 || nx <= 0 || ny <= 0) {
        out.push_back({0, 0});
        return out;
    }
    const int rc = detail::ceil_to_cell(r / g);
    const int rx = std::min(rc, nx - 1);
    const int ry = std::min(rc, ny - 1);
    for (int dy = -ry; dy <= ry; ++dy)
        for (int dx = -rx; dx <= rx; ++dx)
            if (len2(dx * g, dy * g) <= r + 1e-9) out.push_back({dx, dy});
    return out;
}

std::vector<Offset> ref_via_spacing(double spacing, double g, int nx, int ny) {
    std::vector<Offset> out;
    if (spacing <= 1e-9 || g <= 0.0 || nx <= 0 || ny <= 0) return out;
    const int rc = detail::ceil_to_cell(spacing / g);
    const int rx = std::min(rc, nx - 1);
    const int ry = std::min(rc, ny - 1);
    for (int dy = -ry; dy <= ry; ++dy)
        for (int dx = -rx; dx <= rx; ++dx)
            if (len2(dx * g, dy * g) <= spacing + 1e-9 && len2(dx, dy) * g < spacing - 1e-9) out.push_back({dx, dy});
    return out;
}

// Reconstruct exact and margin cell sets for any step (sdx, sdy) in {-1, 0, 1}^2 using the
// exact reflection mapping GridRouter::visit_stamp_state() applies.
void expand_track_step(const TrackStampClass& tc, int sdx, int sdy, std::set<std::pair<int, int>>& exact,
                       std::set<std::pair<int, int>>& margin) {
    static constexpr int kCanonShape[9] = {
        TrackStampClass::kDiag,  TrackStampClass::kVert,  TrackStampClass::kDiag,
        TrackStampClass::kHoriz, TrackStampClass::kZero,  TrackStampClass::kHoriz,
        TrackStampClass::kDiag,  TrackStampClass::kVert,  TrackStampClass::kDiag,
    };
    static constexpr bool kFlipX[9] = {true, false, false, true, false, false, true, false, false};
    static constexpr bool kFlipY[9] = {true, true, true, false, false, false, false, false, false};
    const int s = (sdy + 1) * 3 + (sdx + 1);
    const auto& rows = tc.rows[static_cast<std::size_t>(kCanonShape[s])];
    const bool fx = kFlipX[s], fy = kFlipY[s];
    for (const auto& r : rows) {
        REQUIRE(r.m0 <= r.m1);
        const int dy = fy ? -r.dy : r.dy;
        const int m0 = fx ? -r.m1 : r.m0;
        const int m1 = fx ? -r.m0 : r.m1;
        if (r.e0 <= r.e1) {
            REQUIRE(r.m0 <= r.e0);
            REQUIRE(r.e1 <= r.m1);
            const int e0 = fx ? -r.e1 : r.e0;
            const int e1 = fx ? -r.e0 : r.e1;
            for (int dx = m0; dx < e0; ++dx) REQUIRE(margin.insert({dx, dy}).second);
            for (int dx = e0; dx <= e1; ++dx) REQUIRE(exact.insert({dx, dy}).second);
            for (int dx = e1 + 1; dx <= m1; ++dx) REQUIRE(margin.insert({dx, dy}).second);
        } else {
            for (int dx = m0; dx <= m1; ++dx) REQUIRE(margin.insert({dx, dy}).second);
        }
    }
}

}  // namespace

TEST_CASE("clearance memory: DiskSpans and via-spacing spans match Euclidean reference", "[grid][clearance-memory]") {
    const std::pair<int, int> grids[] = {{1, 1}, {1, 7}, {7, 1}, {15, 11}, {25, 25}};
    const double radii[] = {-5.0, 0.0, 10.0, 50.0, 125.0, 380.0, 2000.0, 2147483.647};
    const double g = 50.0;
    for (const auto& [nx, ny] : grids) {
        for (double r : radii) {
            const DiskSpans ds = make_disk_spans(r, g, nx, ny);
            const std::vector<Offset> got = expand_disk(ds);
            const std::vector<Offset> want = ref_disk(r, g, nx, ny);
            CHECK(got == want);
            CHECK(disk_offsets(r, g, nx, ny) == want);
            int want_reach = 0;
            for (const auto& o : want) want_reach = std::max({want_reach, std::abs(o.dx), std::abs(o.dy)});
            CHECK(ds.reach == want_reach);
            CHECK(ds.single == (want.size() == 1 && want[0].dx == 0 && want[0].dy == 0));

            const DiskSpans sp = make_via_spacing_spans(r, g, nx, ny);
            const std::vector<Offset> got_sp = expand_disk(sp);
            const std::vector<Offset> want_sp = ref_via_spacing(r, g, nx, ny);
            CHECK(got_sp == want_sp);
            int sp_reach = 0;
            for (const auto& o : want_sp) sp_reach = std::max({sp_reach, std::abs(o.dx), std::abs(o.dy)});
            CHECK(sp.reach == sp_reach);
        }
    }
    // Degenerate zero-dimension, zero-pitch, or NaN inputs stay safe.
    const double qnan = std::numeric_limits<double>::quiet_NaN();
    CHECK(make_disk_spans(100.0, 0.0, 10, 10).single);
    CHECK(make_disk_spans(100.0, 50.0, 0, 10).single);
    CHECK(make_disk_spans(qnan, 50.0, 10, 10).single);
    CHECK(make_via_spacing_spans(100.0, 0.0, 10, 10).spans.empty());
    CHECK(make_via_spacing_spans(100.0, 50.0, 10, 0).spans.empty());
    CHECK(make_via_spacing_spans(qnan, 50.0, 10, 10).spans.empty());
    CHECK(make_via_stamp_class(qnan, 0.5, 0.0, 10, 10).rows.empty());
    CHECK(make_track_stamp_class(qnan, 0.5, 0.0, 10, 10).rows[0].empty());
}

TEST_CASE("clearance memory: TrackStampClass and ViaStampClass match Euclidean reference for all 9 steps",
          "[grid][clearance-memory]") {
    const double mc = kr::grid_router::kSqrt2 / 2.0;
    const std::pair<int, int> grids[] = {{1, 1}, {1, 9}, {9, 1}, {13, 9}, {21, 17}};
    const double radii[] = {0.0, 0.35, 1.0, 2.5, 5.7, 12.4, 50.0, 1e9};
    for (const auto& [nx, ny] : grids) {
        for (double rs : radii) {
            const TrackStampClass tc = make_track_stamp_class(rs, mc, 0.0, nx, ny);
            int ref_reach = 0;
            const int r = std::min(detail::ceil_to_cell(rs + mc), std::max(nx, ny));
            for (int sdy = -1; sdy <= 1; ++sdy)
                for (int sdx = -1; sdx <= 1; ++sdx) {
                    std::set<std::pair<int, int>> got_exact, got_margin, want_exact, want_margin;
                    expand_track_step(tc, sdx, sdy, got_exact, got_margin);
                    const int dy0 = std::max(-(ny - 1), std::min(0, sdy) - r);
                    const int dy1 = std::min(ny - 1, std::max(0, sdy) + r);
                    const int dx0 = std::max(-(nx - 1), std::min(0, sdx) - r);
                    const int dx1 = std::min(nx - 1, std::max(0, sdx) + r);
                    for (int dy = dy0; dy <= dy1; ++dy)
                        for (int dx = dx0; dx <= dx1; ++dx) {
                            const double d = dist_point_segment({static_cast<double>(dx), static_cast<double>(dy)},
                                                                {0.0, 0.0},
                                                                {static_cast<double>(sdx), static_cast<double>(sdy)});
                            if (d > rs + mc + 1e-9) continue;
                            ref_reach = std::max({ref_reach, std::abs(dx), std::abs(dy)});
                            if (d <= rs + 1e-9) want_exact.insert({dx, dy});
                            else want_margin.insert({dx, dy});
                        }
                    CHECK(got_exact == want_exact);
                    CHECK(got_margin == want_margin);
                }
            CHECK(tc.reach == ref_reach);

            const ViaStampClass vc = make_via_stamp_class(rs, mc, 0.0, nx, ny);
            std::set<std::pair<int, int>> v_got_e, v_got_m, v_want_e, v_want_m;
            for (const auto& row : vc.rows) {
                REQUIRE(row.m0 <= row.m1);
                if (row.e0 <= row.e1) {
                    REQUIRE(row.m0 <= row.e0);
                    REQUIRE(row.e1 <= row.m1);
                    for (int dx = row.m0; dx < row.e0; ++dx) REQUIRE(v_got_m.insert({dx, row.dy}).second);
                    for (int dx = row.e0; dx <= row.e1; ++dx) REQUIRE(v_got_e.insert({dx, row.dy}).second);
                    for (int dx = row.e1 + 1; dx <= row.m1; ++dx) REQUIRE(v_got_m.insert({dx, row.dy}).second);
                } else {
                    for (int dx = row.m0; dx <= row.m1; ++dx) REQUIRE(v_got_m.insert({dx, row.dy}).second);
                }
            }
            int v_reach = 0;
            const int dy0 = std::max(-(ny - 1), -r), dy1 = std::min(ny - 1, r);
            const int dx0 = std::max(-(nx - 1), -r), dx1 = std::min(nx - 1, r);
            for (int dy = dy0; dy <= dy1; ++dy)
                for (int dx = dx0; dx <= dx1; ++dx) {
                    const double d = len2(dx, dy);
                    if (d > rs + mc + 1e-9) continue;
                    v_reach = std::max({v_reach, std::abs(dx), std::abs(dy)});
                    if (d <= rs + 1e-9) v_want_e.insert({dx, dy});
                    else v_want_m.insert({dx, dy});
                }
            CHECK(v_got_e == v_want_e);
            CHECK(v_got_m == v_want_m);
            CHECK(vc.reach == v_reach);
        }
    }
    // Degenerate zero-dimension grid stays empty and safe.
    CHECK(make_track_stamp_class(5.0, mc, 0.0, 0, 10).rows[0].empty());
    CHECK(make_via_stamp_class(5.0, mc, 0.0, 10, 0).rows.empty());
}

TEST_CASE("clearance memory: 1000x1000 builders stay O(r) (~KB, not hundreds of MB)", "[grid][clearance-memory]") {
    constexpr int kN = 1000;
    const double mc = kr::grid_router::kSqrt2 / 2.0;

    // Previously a single board-covering TrackStampClass stored ~36M StampOff entries (~432 MB),
    // and each per-net disk stored ~4M Offset entries (~32 MB). Row-span storage is O(ny).
    const DiskSpans disk = make_disk_spans(2147483.647, 10.0, kN, kN);
    CHECK(disk.spans.size() == static_cast<std::size_t>(2 * kN - 1));
    CHECK(disk.reach == kN - 1);
    CHECK(disk.spans.size() * sizeof(RowSpan) < 32 * 1024);

    const DiskSpans partial_disk = make_disk_spans(4000.0, 10.0, kN, kN);
    CHECK(partial_disk.spans.size() == 801);
    CHECK(partial_disk.reach == 400);

    const TrackStampClass tc = make_track_stamp_class(214748.0, mc, 0.0, kN, kN);
    std::size_t tc_rows = 0;
    for (const auto& r : tc.rows) tc_rows += r.size();
    CHECK(tc_rows == 4 * static_cast<std::size_t>(2 * kN - 1));
    CHECK(tc.reach == kN - 1);
    CHECK(tc_rows * sizeof(StampRow) < 200 * 1024);

    // Saturated cell cast (r > INT_MAX cells) must neither overflow nor exceed O(ny) rows.
    const TrackStampClass tc_sat = make_track_stamp_class(1e12, mc, 0.0, kN, kN);
    CHECK(tc_sat == tc);

    const ViaStampClass vc = make_via_stamp_class(214748.0, mc, 0.0, kN, kN);
    CHECK(vc.rows.size() == static_cast<std::size_t>(2 * kN - 1));
    CHECK(vc.reach == kN - 1);
    CHECK(vc.rows.size() * sizeof(StampRow) < 48 * 1024);
}

TEST_CASE("clearance memory: multi-net large clearances alongside a small default class are deduplicated and O(r)",
          "[router][clearance-memory]") {
    // 20 routable nets across a small default class, two distinct large partial-board classes,
    // and two distinct board-covering classes on a ~300x300 grid.
    BoardSpec s;
    s.w = 30000;
    s.h = 30000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 150;
    for (int i = 0; i < 20; ++i) {
        const double y = 2000.0 + i * 1300.0;
        const std::string r1 = "A" + std::to_string(i);
        const std::string r2 = "B" + std::to_string(i);
        s.comps.push_back({"SMD1", r1, 3000.0, y});
        s.comps.push_back({"SMD1", r2, 27000.0, y});
        s.nets.push_back({"N" + std::to_string(i), {r1 + "-1", r2 + "-1"}});
    }
    // N0..N3 default; N4..N7 large 6 mm; N8..N11 large 12 mm; N12..N15 & N16..N19 board-covering.
    s.classes =
        "    (class large6 N4 N5 N6 N7 (rule (width 400) (clearance 6000)))\n"
        "    (class large12 N8 N9 N10 N11 (rule (width 500) (clearance 12000)))\n"
        "    (class hugeA N12 N13 N14 N15 (rule (width 500) (clearance 500000)))\n"
        "    (class hugeB N16 N17 N18 N19 (rule (width 600) (clearance 1000000)))\n";
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = base_opts();
    o.grid_um = 100;  // 305 x 305 grid: O(r^2) would be >40 MB per class and >100 MB across 16 large nets.
    o.threads = 1;

    GridRouter router(b, detail::with_margin(o), o);
    RouteResult res;
    REQUIRE(router.prepare_for_test(res));
    REQUIRE(res.grid_nx == 305);
    REQUIRE(res.grid_ny == 305);

    const ClearanceStorageStats st = router.clearance_storage_stats();
    const std::size_t max_rows_per_disk = static_cast<std::size_t>(2 * res.grid_ny - 1);

    // Deduplication: 20 nets (80 per-net disks: track, neck, via, via-spacing) collapse to 10
    // distinct disks (default single + via + via-spacing = 3; large6 track/neck/via = 3;
    // large12 track/neck/via = 3; hugeA + hugeB all 24 board-covering disks = 1).
    CHECK(st.disk_classes == 10);
    CHECK(st.disk_spans <= st.disk_classes * max_rows_per_disk);
    CHECK(st.disk_bytes < 64 * 1024);

    // 20 nets (40 track/neck stamps) collapse to 6 (default + 2x large6 + 2x large12 + 1 shared full-board).
    CHECK(st.track_stamp_classes == 6);
    CHECK(st.track_stamp_rows <= st.track_stamp_classes * 4 * max_rows_per_disk);
    CHECK(st.track_stamp_bytes < 300 * 1024);

    // 20 nets collapse to 4 via stamp classes (default + large6 + large12 + 1 shared full-board).
    CHECK(st.via_stamp_classes == 4);
    CHECK(st.via_stamp_rows <= st.via_stamp_classes * max_rows_per_disk);
    CHECK(st.via_stamp_bytes < 64 * 1024);
}

TEST_CASE("clearance memory: spread_history matches Euclidean distance above 32 cells and on board-covering rules",
          "[router][clearance-memory][convergence]") {
    BoardSpec s;
    s.w = 11000;
    s.h = 8500;
    s.layers = 2;
    s.width = 200;
    s.clearance = 150;
    s.comps = {
        {"SMD1", "U1", 1500, 1500}, {"SMD1", "U2", 9500, 1500},
        {"SMD1", "U3", 1500, 4200}, {"SMD1", "U4", 9500, 4200},
        {"SMD1", "U5", 1500, 7000}, {"SMD1", "U6", 9500, 7000},
    };
    s.nets = {
        {"DEF", {"U1-1", "U2-1"}},
        {"BIG45", {"U3-1", "U4-1"}},
        {"FULL", {"U5-1", "U6-1"}},
    };
    // On g=100 um (115 x 90 grid):
    // - DEF has stamp_r ~ 351 um (~3.5 cells)
    // - BIG45 has stamp_r ~ 4501 um (~45 cells, well above the removed 32-cell cutoff)
    // - FULL has stamp_r ~ 500001 um (covers the whole board)
    s.classes =
        "    (class big45 BIG45 (rule (width 400) (clearance 4200)))\n"
        "    (class full FULL (rule (width 400) (clearance 500000)))\n";
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = base_opts();
    o.grid_um = 100;
    o.threads = 1;

    const RouterOptions wm = detail::with_margin(o);
    GridRouter router(b, wm, o);
    RouteResult res;
    const int nx = 115, ny = 90;
    const int layer_cells = nx * ny;
    auto node_id = [&](int l, int x, int y) { return l * layer_cells + y * nx + x; };

    // Put overlapping vertices on layer 0 (including DEF vertex inside BIG45's footprint) and a
    // board-covering vertex on layer 1 so both partial-board (>32 cells) and full-board are checked.
    const int v_def = node_id(0, 20, 20);
    const int v_big_a = node_id(0, 35, 35);
    const int v_big_b = node_id(0, 50, 40);
    const int v_full = node_id(1, 55, 45);
    const std::vector<std::pair<int, std::vector<int>>> found = {
        {0, {v_def}},
        {1, {v_big_a, v_big_b}},
        {2, {v_full}},
    };
    const float step = 0.75f;
    std::vector<float> got_hist;
    REQUIRE(router.probe_spread_history(res, found, step, got_hist));
    REQUIRE(res.grid_nx == nx);
    REQUIRE(res.grid_ny == ny);
    REQUIRE(got_hist.size() == static_cast<std::size_t>(2 * layer_cells));

    // Direct Euclidean reference matching TrackStampClass::exact[4] (d <= stamp_r / g + 1e-9).
    const double g = res.grid_um;
    const double w_def = 200.0;
    const double stamp_r[3] = {
        b.nets[0].width / 2.0 + detail::routed_clearance(b, 0, wm) + w_def / 2.0,
        b.nets[1].width / 2.0 + detail::routed_clearance(b, 1, wm) + w_def / 2.0,
        b.nets[2].width / 2.0 + detail::routed_clearance(b, 2, wm) + w_def / 2.0,
    };
    // Sanity check that BIG45 genuinely exceeds 32 cells and FULL covers the grid diagonal.
    REQUIRE(stamp_r[1] / g > 40.0);
    REQUIRE(stamp_r[2] / g > len2(nx - 1, ny - 1));

    const std::set<int> excluded = {v_def, v_big_a, v_big_b, v_full};
    std::vector<float> want_hist(static_cast<std::size_t>(2 * layer_cells), 0.0f);
    for (const auto& [net, verts] : found) {
        const double rs = stamp_r[net] / g;
        for (int v : verts) {
            const int l = v / layer_cells;
            const int rem = v % layer_cells;
            const int vx = rem % nx, vy = rem / nx;
            for (int yy = 0; yy < ny; ++yy)
                for (int xx = 0; xx < nx; ++xx) {
                    const int id = node_id(l, xx, yy);
                    if (excluded.count(id)) continue;
                    if (len2(xx - vx, yy - vy) <= rs + 1e-9) want_hist[static_cast<std::size_t>(id)] = step;
                }
        }
    }

    CHECK(got_hist == want_hist);
    // Verify both layers actually received spread history (never silently dropped).
    int l0_nonzero = 0, l1_nonzero = 0;
    for (int i = 0; i < layer_cells; ++i) {
        if (got_hist[static_cast<std::size_t>(i)] > 0.0f) ++l0_nonzero;
        if (got_hist[static_cast<std::size_t>(layer_cells + i)] > 0.0f) ++l1_nonzero;
    }
    CHECK(l0_nonzero > 5000);                // > 45-cell radius footprint on layer 0
    CHECK(l1_nonzero == layer_cells - 1);    // full layer 1 except the conflicting vertex itself
}

TEST_CASE("clearance memory: multi-class large-clearance routing, neck-down, vias, wide-batch and spread are sound",
          "[router][clearance-memory]") {
    // 2-layer board combining:
    // - default-class crossing nets (need vias)
    // - a wide net that must neck down at a fine-pitch 3-pin part
    // - a large-clearance (> 32 cells) net that routes cleanly around the board
    // - a second large-clearance net with board-covering clearance (tests bounded tables + clean handling)
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 150;
    s.extra_library =
        "    (image FP3 (pin Fine[T]Pad 1 -500 0) (pin Fine[T]Pad 2 0 0) (pin Fine[T]Pad 3 500 0))\n"
        "    (padstack Fine[T]Pad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n";
    s.comps = {
        {"FP3", "U1", 6000, 8000},
        {"THT2", "J1", 12000, 8000},
        {"TP1", "T1", 6000, 5000},
        {"TP1", "T3", 6000, 11000},
        {"SMD1", "C1", 3000, 2500},
        {"SMD1", "C2", 14000, 2500},
        {"SMD1", "C3", 9000, 1500},
        {"SMD1", "C4", 9000, 4000},
        {"SMD1", "H1", 19000, 3000},
        {"SMD1", "H2", 19000, 13000},
    };
    s.nets = {
        {"PWR", {"U1-2", "J1-1"}},
        {"S1", {"U1-1", "T1-1"}},
        {"S3", {"U1-3", "T3-1"}},
        {"X1", {"C1-1", "C2-1"}},
        {"X2", {"C3-1", "C4-1"}},
        {"HV", {"H1-1", "H2-1"}},
    };
    // On g=100 um: HV has clearance 3500 um (35+ cells, >32 cutoff) while still fitting on the right side.
    s.classes =
        "    (class power PWR (rule (width 600) (clearance 200)))\n"
        "    (class hv HV (rule (width 400) (clearance 3500)))\n";
    const Board b = read_dsn(make_dsn(s));

    // 1. Self-check verifies stamped count_/count_m_/site_occ_/site_m_nz_/disk caches against
    //    exact Euclidean distance from scratch.
    {
        RouterOptions o = base_opts();
        o.grid_um = 100;
        o.threads = 1;
        o.self_check = true;
        const RouteResult r = route_board(b, o);
        CHECK(r.connections_routed == r.connections);
        CHECK(verify_routes(b, r, o).empty());
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.work.self_check.runs > 0);
        CHECK(r.work.self_check.occupancy == 0);
        CHECK(r.work.self_check.site_maps == 0);
        CHECK(r.work.self_check.conflict_counts == 0);
        CHECK(r.work.self_check.net_boxes == 0);
        CHECK(r.work.self_check.class_tests == 0);
        CHECK(r.work.self_check.forward_reverse == 0);
        CHECK(r.work.self_check.failures() == 0);
        for (std::size_t n = 0; n < r.nets.size(); ++n)
            if (r.nets[n].complete() && r.nets[n].connections > 0) CHECK(copper_connected(b, r, static_cast<int>(n)));
    }

    // 2. --converge spread stays deterministic across thread counts and produces zero violations.
    {
        RouterOptions o1 = base_opts();
        o1.grid_um = 100;
        o1.threads = 1;
        o1.convergence.history_spread = true;
        RouterOptions o4 = o1;
        o4.threads = 4;
        const RouteResult r1 = route_board(b, o1);
        const RouteResult r4 = route_board(b, o4);
        CHECK(r1.connections_routed == r1.connections);
        CHECK(session_text(b, r1) == session_text(b, r4));
        CHECK(r1.expansions == r4.expansions);
        CHECK(verify_routes(b, r1, o1).empty());
        for (std::size_t n = 0; n < r1.nets.size(); ++n)
            if (r1.nets[n].complete() && r1.nets[n].connections > 0) CHECK(copper_connected(b, r1, static_cast<int>(n)));
    }

    // 3. --wide-batch exercises mark_own_stamp / occupancy_ctx / occupancy_exact_ctx with row spans.
    {
        RouterOptions ow = base_opts();
        ow.grid_um = 100;
        ow.threads = 2;
        ow.wide_batch = true;
        ow.self_check = true;
        const RouteResult rw = route_board(b, ow);
        CHECK(rw.connections_routed == rw.connections);
        CHECK(verify_routes(b, rw, ow).empty());
        CHECK(rw.work.self_check.occupancy == 0);
        CHECK(rw.work.self_check.site_maps == 0);
        CHECK(rw.work.self_check.failures() == 0);
        for (std::size_t n = 0; n < rw.nets.size(); ++n)
            if (rw.nets[n].complete() && rw.nets[n].connections > 0) CHECK(copper_connected(b, rw, static_cast<int>(n)));
    }

    // 4. Long-step fallback in visit_stamp_state stays exact on a multi-class board.
    {
        RouterOptions ol = base_opts();
        ol.grid_um = 100;
        const SelfCheck sc = self_check_long_steps(b, ol);
        CHECK(sc.runs > 0);
        CHECK(sc.occupancy == 0);
        CHECK(sc.site_maps == 0);
        CHECK(sc.failures() == 0);
    }

    // 5. Multiple nets with large valid clearances (including board-covering rules) alongside
    //    default-class nets stay bounded, route the feasible nets, and produce zero violations.
    {
        BoardSpec lb;
        lb.w = 20000;
        lb.h = 14000;
        lb.layers = 2;
        lb.width = 200;
        lb.clearance = 150;
        lb.comps = {
            {"SMD1", "D1", 2000, 2000},  {"SMD1", "D2", 8000, 2000},
            {"SMD1", "D3", 2000, 5000},  {"SMD1", "D4", 8000, 5000},
            {"SMD1", "L1", 15000, 3000}, {"SMD1", "L2", 15000, 11000},
            {"SMD1", "H1", 2000, 11000, "back"}, {"SMD1", "H2", 8000, 11000, "back"},
        };
        lb.nets = {
            {"DEF1", {"D1-1", "D2-1"}},
            {"DEF2", {"D3-1", "D4-1"}},
            {"LARGE", {"L1-1", "L2-1"}},
            {"BOARD", {"H1-1", "H2-1"}},
        };
        lb.classes =
            "    (class large LARGE (rule (width 400) (clearance 4000)))\n"
            "    (class board BOARD (rule (width 400) (clearance 500000)))\n";
        const Board lboard = read_dsn(make_dsn(lb));
        RouterOptions lo = base_opts();
        lo.grid_um = 100;
        lo.threads = 1;
        lo.self_check = true;
        lo.convergence.history_spread = true;
        GridRouter router(lboard, detail::with_margin(lo), lo);
        const RouteResult lr = router.run();
        const ClearanceStorageStats lst = router.clearance_storage_stats();
        CHECK(lst.disk_bytes < 32 * 1024);
        CHECK(lst.track_stamp_bytes < 128 * 1024);
        CHECK(lst.via_stamp_bytes < 32 * 1024);
        CHECK(lr.nets[0].complete());
        CHECK(lr.nets[1].complete());
        CHECK(lr.nets[2].complete());
        CHECK(lr.nets[3].complete());
        CHECK(verify_routes(lboard, lr, lo).empty());
        CHECK(lr.nets_dropped_by_verifier == 0);
        CHECK(lr.work.self_check.failures() == 0);
        for (std::size_t n = 0; n < lr.nets.size(); ++n)
            if (lr.nets[n].complete() && lr.nets[n].connections > 0) CHECK(copper_connected(lboard, lr, static_cast<int>(n)));
    }
}
