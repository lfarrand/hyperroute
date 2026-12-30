// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 10: the static tests of the nets outside the default class, remembered (the exact
// check of a grid edge per class, the disk test per disk, the occupancy under a disk per
// thread). Each must give the answer the test gave when it was done afresh every time, so the
// routes may not change: RouterOptions::self_check compares every answer with the fresh one.
#include <catch2/catch_test_macros.hpp>

#include <random>
#include <sstream>
#include <string>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/estimate.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "c", "c.dsn");
    return os.str();
}

// A dense random board with a wide class, a high-clearance class and default-class nets.
Board class_board(int seed) {
    std::mt19937 rng(static_cast<unsigned>(seed + 4100));
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.layers = 1 + seed % 2;
    const int nnets = 8 + static_cast<int>(rng() % 5);
    int k = 0;
    for (int n = 0; n < nnets; ++n) {
        const int np = 2 + static_cast<int>(rng() % 3);
        krtest::NetDef nd{"N" + std::to_string(n), {}};
        for (int p = 0; p < np; ++p) {
            const std::string ref = "P" + std::to_string(k++);
            const double x = 1500 + static_cast<double>(rng() % 30) * 500, y = 1500 + static_cast<double>(rng() % 18) * 500;
            s.comps.push_back({"SMD1", ref, x, y});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    s.classes = "    (class wide N0 N3 (rule (width 500) (clearance 250)))\n"
                "    (class hv N1 (rule (width 250) (clearance 700)))\n";
    return read_dsn(make_dsn(s));
}

// A wide net that necks down at a fine-pitch part, between two signals.
Board neck_board() {
    BoardSpec s;
    s.width = 200;
    s.clearance = 150;
    s.extra_library =
        "    (image FP3 (pin Fine[T]Pad 1 -500 0) (pin Fine[T]Pad 2 0 0) (pin Fine[T]Pad 3 500 0))\n"
        "    (padstack Fine[T]Pad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n";
    s.comps = {{"FP3", "U1", 6000, 5000}, {"THT2", "J1", 14000, 5000}, {"TP1", "T1", 6000, 1500}, {"TP1", "T3", 6000, 8500}};
    s.nets = {{"PWR", {"U1-2", "J1-1"}}, {"S1", {"U1-1", "T1-1"}}, {"S3", {"U1-3", "T3-1"}}};
    s.classes = "    (class power PWR (rule (width 600) (clearance 200)))\n";
    return read_dsn(make_dsn(s));
}

void check_sound(const Board& b, const RouteResult& r) {
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].complete() && r.nets[n].connections > 0) CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
}
}  // namespace

TEST_CASE("class tests: twelve widths allocate answers only along the routes", "[router][classes][item532]") {
    BoardSpec s;
    s.w = 120000;
    s.h = 60000;
    // The narrowest routable net sets the default width. Keep all twelve
    // overrides above it so they need twelve distinct edge tables.
    s.comps = {{"SMD1", "A", 3000, 54000}, {"SMD1", "B", 10000, 54000}};
    s.nets = {{"REF", {"A-1", "B-1"}}};
    std::vector<RuleFloor> widths;
    for (int i = 0; i < 12; ++i) {
        const std::string id = std::to_string(i);
        const double y = 3000 + 4000 * i;
        s.comps.push_back({"SMD1", "L" + id, 3000, y});
        s.comps.push_back({"SMD1", "R" + id, 10000, y});
        s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
        widths.push_back({RuleFloor::Target::Net, "N" + id, 500.0 + 25 * i, 0});
    }
    // Give all 16 workers a net. Three pairs of nets share their width tables.
    for (int i = 0; i < 3; ++i) {
        const std::string id = std::to_string(i);
        const double y = 3000 + 4000 * i;
        s.comps.push_back({"SMD1", "X" + id, 18000, y});
        s.comps.push_back({"SMD1", "Y" + id, 25000, y});
        s.nets.push_back({"M" + id, {"X" + id + "-1", "Y" + id + "-1"}});
        widths.push_back({RuleFloor::Target::Net, "M" + id, 500.0 + 25 * i, 0});
    }
    Board board = read_dsn(make_dsn(s));
    REQUIRE(apply_rule_floors(board, widths).empty());
    RouterOptions o = opts();
    o.grid_um = 100;
    o.large_pages = true;  // Report the directory and the blocks, even on ordinary pages.
    std::string expected;
    const auto estimate = estimate_route_resources(board, o);
    for (int threads : {1, 4, 16}) {
        o.threads = threads;
        const auto routed = route_board(board, o);
        REQUIRE(routed.connections_routed == 16);
        CHECK(routed.workers == threads);
        check_sound(board, routed);
        long long slots = 0, bytes = 0, edges = 0, disks = 0;
        for (const auto& a : routed.large_pages.arrays) {
            if (a.name == "class_slot") slots = a.bytes;
            if (a.name == "class_edge") edges = a.blocks;
            if (a.name == "class_disk") disks = a.blocks;
            if (a.name == "class_edge" || a.name == "class_disk" ||
                a.name == "class_edge_values" || a.name == "class_disk_values")
                bytes += a.bytes;
        }
        CAPTURE(threads, slots, bytes, edges, disks, routed.expansions);
        CHECK(edges == 12);
        CHECK(disks > 1);
        REQUIRE(routed.work.class_edge_misses > 0);
        REQUIRE(routed.work.class_disk_misses > 0);
        // Include the shared index. A single dense disk would need over 5 MiB.
        CHECK(estimate.cols == routed.grid_nx);
        CHECK(estimate.rows == routed.grid_ny);
        CHECK(slots == ((estimate.cells + 31) / 32) * 8);
        CHECK(bytes > 0);
        CHECK(slots + bytes < 1024 * 1024);
        // Each straight connection took 63 expansions before the index changed.
        CHECK(routed.expansions == 16 * 63);
        if (threads == 1) expected = session(board, routed);
        CHECK(session(board, routed) == expected);
    }
}

TEST_CASE("Class edges use the near endpoint when the table fits in one block", "[router][classes][item532]") {
    BoardSpec s;
    s.w = 10000;
    s.h = 6000;
    s.layers = 1;
    s.comps = {{"SMD1", "A", 1000, 1000}, {"SMD1", "B", 9000, 1000},
               {"SMD1", "C", 1000, 3000}, {"SMD1", "D", 9000, 3000}};
    s.nets = {{"REF", {"A-1", "B-1"}}, {"PWR", {"C-1", "D-1"}}};
    s.classes = "    (class power PWR (rule (width 500) (clearance 200)))\n";
    const Board board = read_dsn(make_dsn(s));
    auto o = opts();
    o.grid_um = 1000;
    o.large_pages = true;
    const auto cached = route_board(board, o);
    REQUIRE(cached.connections_routed == 2);
    check_sound(board, cached);
    long long bytes = 0;
    for (const auto& a : cached.large_pages.arrays)
        if (a.name == "class_edge_values") bytes = a.bytes;
    REQUIRE(bytes > 0);
    REQUIRE(bytes < 4096);
    o.self_check = true;
    const auto checked = route_board(board, o);
    CHECK(checked.work.self_check.class_compared > 0);
    CHECK(checked.work.self_check.failures() == 0);
    CHECK(cached.expansions == checked.expansions);
    CHECK(session(board, cached) == session(board, checked));
}

TEST_CASE("SpatialIndex: coarser buckets preserve the first hit and break ties by item", "[spatial][item532]") {
    detail::SpatialIndex index;
    index.build({{40, 2, 60, 5}, {1, 1, 50, 4}, {1000, 1000, 1001, 1001}}, 1);
    REQUIRE(index.bucket_count() <= 64);
    std::vector<int> hits;
    index.query({10, 0, 60, 7}, [&](int i) {
        hits.push_back(i);
        return false;
    });
    CHECK(hits == std::vector<int>{1});
    hits.clear();
    // Both intersections now start in the same original bucket.
    index.query({45, 3, 60, 7}, [&](int i) { hits.push_back(i); });
    CHECK(hits == std::vector<int>{0, 1});
}

TEST_CASE("SpatialIndex: a remote track on a three-pad board has a small bucket table", "[router][spatial][item532]") {
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 8000}};
    s.nets = {{"N", {"A-1", "B-1"}}, {"C", {"C-1"}}};
    const Board plain = read_dsn(make_dsn(s));
    Board far = plain;
    const int n = plain.net_index("N"), c = plain.net_index("C");
    REQUIRE(n >= 0);
    REQUIRE(c >= 0);
    far.fixed_wires.push_back({c, 0, 250, {{25002000, 25002000}, {25003000, 25002000}}});
    RouterOptions o = opts();
    o.incremental = 0;
    std::vector<Box> boxes;
    for (const auto& item : detail::build_static_items(far, o)) boxes.push_back(item.shape.bbox());
    detail::SpatialIndex index;
    // A prior build must not keep the larger board's boxes and item lists alive.
    index.build(std::vector<Box>(4096, Box{0, 0, 1, 1}), 2000);
    index.build(boxes, 2000);
    CAPTURE(index.bucket_count(), boxes.size(), index.storage_bytes());
    CHECK(index.bucket_count() <= 16 * boxes.size());
    int hits = 0;
    index.query({25002500, 25001900, 25002600, 25002100}, [&](int) { ++hits; });
    CHECK(hits == 1);
    CHECK(index.storage_bytes() < 2048);
    o.threads = 1;
    const auto reference = route_board(plain, o);
    REQUIRE(reference.connections_routed == 1);
    CHECK(reference.expansions == 113);
    std::string expected;
    for (int threads : {1, 4, 16}) {
        CAPTURE(threads);
        o.threads = threads;
        const auto routed = route_board(far, o);
        REQUIRE(routed.connections_routed == 1);
        CHECK(verify_routes(far, routed, o).empty());
        CHECK(krtest::copper_connected(far, routed, n));
        CHECK(routed.expansions == reference.expansions);
        CHECK(routed.nets[c].wires.empty());
        CHECK(session(plain, routed) == session(plain, reference));
        // Compare the complete output too, including the retained track.
        if (threads == 1) expected = session(far, routed);
        CHECK(session(far, routed) == expected);
    }
}

TEST_CASE("Pull-tight visits sparse buckets in row order across a page boundary", "[smooth][spatial][item532]") {
    detail::DynamicBuckets buckets({0, 0, 25003000, 25003000}, 2000);
    const auto empty = buckets.storage_bytes();
    std::vector<int> ids;
    auto collect = [&](const auto& cell) { ids.insert(ids.end(), cell.begin(), cell.end()); };
    buckets.query({0, 0, 25003000, 25003000}, collect);
    CHECK(ids.empty());
    CHECK(buckets.storage_bytes() == empty);
    // The original pitch doubles three times to keep this grid below four million cells.
    constexpr int pitch = 16000;
    buckets.add({256 * pitch, 0, 256 * pitch, 0}, 2);
    buckets.add({255 * pitch, 0, 256 * pitch, 0}, 1);
    buckets.add({255 * pitch, pitch, 255 * pitch, pitch}, 3);
    buckets.query({255 * pitch, 0, 256 * pitch, pitch}, collect);
    CHECK(ids == std::vector<int>{1, 2, 1, 3});
    CAPTURE(empty, buckets.storage_bytes());
    CHECK(buckets.storage_bytes() < 160 * 1024);
}

TEST_CASE("class tests: every remembered answer is the fresh one, on boards with wide and high-clearance classes",
          "[router][classes][selfcheck]") {
    long long compared = 0, edges = 0, disks = 0, occ = 0, occ_kept = 0, zone = 0, free_ends = 0;
    for (int seed = 0; seed < 6; ++seed) {
        const Board b = class_board(seed);
        RouterOptions o = opts();
        o.threads = 1;
        const RouteResult plain = route_board(b, o);
        check_sound(b, plain);
        o.self_check = true;
        const RouteResult checked = route_board(b, o);
        INFO("seed " << seed);
        CHECK(checked.work.self_check.class_tests == 0);
        CHECK(checked.work.self_check.failures() == 0);
        CHECK(plain.work.self_check.class_compared == 0);
        // The check changes no route and no count of work.
        CHECK(session(b, plain) == session(b, checked));
        CHECK(plain.expansions == checked.expansions);
        CHECK(plain.work.exact_edge_checks == checked.work.exact_edge_checks);
        CHECK(plain.work.class_disk_lookups == checked.work.class_disk_lookups);
        CHECK(plain.work.class_occupancy_lookups == checked.work.class_occupancy_lookups);
        CHECK(plain.work.class_occupancy_misses == checked.work.class_occupancy_misses);
        // The counts hang together.
        const WorkProfile& w = plain.work;
        CHECK(w.class_edge_misses <= w.exact_edge_checks);
        CHECK(w.class_disk_misses <= w.class_disk_lookups);
        CHECK(w.class_occupancy_misses <= w.class_occupancy_lookups);
        compared += checked.work.self_check.class_compared;
        edges += w.class_edge_misses;
        disks += w.class_disk_lookups - w.class_disk_misses;
        occ += w.class_occupancy_lookups;
        occ_kept += w.class_occupancy_lookups - w.class_occupancy_misses;
        zone += w.class_zone_skips;
        free_ends += w.class_free_skips;
        CHECK(plain.work.class_zone_skips == checked.work.class_zone_skips);
        CHECK(plain.work.class_free_skips == checked.work.class_free_skips);

        // Any thread count: the same routes, and the same deterministic counts.
        o.self_check = false;
        o.threads = 4;
        const RouteResult four = route_board(b, o);
        CHECK(session(b, four) == session(b, plain));
        CHECK(four.expansions == plain.expansions);
        CHECK(four.work.exact_edge_checks == w.exact_edge_checks);
        CHECK(four.work.class_disk_lookups == w.class_disk_lookups);
        CHECK(four.work.class_occupancy_lookups == w.class_occupancy_lookups);
        CHECK(four.work.class_occupancy_misses == w.class_occupancy_misses);
    }
    // The boards reach what is tested: answers were remembered and used again, of each kind.
    CHECK(compared > 10000);
    CHECK(edges > 0);
    CHECK(disks > 0);
    CHECK(occ_kept > 0);
    CHECK(occ_kept < occ);
    // Both ways a move inside the board-wide zone goes without the exact check were taken (and
    // the self-check above compared each with the exact check it stood for).
    CHECK(zone > 0);
    CHECK(free_ends > 0);
}

TEST_CASE("class tests: a diagonal can pass too close to a point outside both free disks", "[router][classes]") {
    // The diagonal from (0,0) to (g,g) has length 2m. The point is on its perpendicular bisector.
    const double g = 100, m = g / std::sqrt(2.0), r = 1.001 * m, e = 1.1 * m;
    const Vec2 q{(1 + 2.099) * g / 2, (1 - 2.099) * g / 2};
    REQUIRE(dist_point_segment(q, {0, 0}, {g, g}) < r + e - 1e-6);
    const auto disk = grid_router::make_disk_spans(e + 2 * m, g, 10, 10);
    for (double end : {0.0, g})
        for (const auto& row : disk.spans)
            for (int x = row.dx0; x <= row.dx1; ++x)
                REQUIRE(norm(q - Vec2{end + x * g, end + row.dy * g}) > r);

    // With zero edge clearance, the outline radius is 125 um. Here m is about 120 um.
    const Board b = class_board(0);
    RouterOptions o = opts();
    o.grid_um = 170;
    o.threads = 1;
    o.self_check = true;
    o.edge_clearance_um = 0;
    const RouteResult checked = route_board(b, o);
    CHECK(checked.work.class_edge_misses > 0);
    CHECK(checked.work.class_free_skips == 0);
    CHECK(checked.work.self_check.failures() == 0);
    CHECK(verify_routes(b, checked, o).empty());
    for (std::size_t n = 0; n < checked.nets.size(); ++n)
        if (checked.nets[n].complete()) CHECK(krtest::copper_connected(b, checked, static_cast<int>(n)));
}

// Not run by default (ctest does not list hidden tests): `kr_tests "[.stress]"`. The same
// comparison on 300 boards, for the two skips that rest on geometry rather than on a table.
TEST_CASE("class tests: the zone per class and the free-disk skip agree with the exact check on 300 boards",
          "[.stress]") {
    long long compared = 0, zone = 0, free_ends = 0, bad = 0;
    for (int seed = 0; seed < 300; ++seed) {
        const Board b = class_board(seed + 1000);
        RouterOptions o = opts();
        o.self_check = true;
        o.threads = 1;
        if (seed % 3 == 1) o.edge_clearance_um = 0;
        if (seed % 5 == 2) o.grid_um = 80 + seed % 70;
        const RouteResult r = route_board(b, o);
        compared += r.work.self_check.class_compared;
        bad += r.work.self_check.class_tests;
        zone += r.work.class_zone_skips;
        free_ends += r.work.class_free_skips;
    }
    INFO("compared " << compared << ", zone skips " << zone << ", free-disk skips " << free_ends);
    CHECK(bad == 0);
    CHECK(zone > 100000);
    CHECK(free_ends > 100000);
}

TEST_CASE("class tests: a net that necks down asks at both widths, and every answer is the fresh one",
          "[router][classes][selfcheck]") {
    const Board b = neck_board();
    RouterOptions o = opts();
    const RouteResult plain = route_board(b, o);
    REQUIRE(plain.nets[0].complete());
    check_sound(b, plain);
    o.self_check = true;
    const RouteResult checked = route_board(b, o);
    CHECK(checked.work.self_check.class_tests == 0);
    CHECK(checked.work.self_check.class_compared > 0);
    CHECK(session(b, plain) == session(b, checked));
    CHECK(plain.work.class_disk_lookups > 0);
    CHECK(plain.work.class_occupancy_lookups > 0);
    CHECK(plain.work.class_edge_misses > 0);
    // Both of the net's disks and both of its widths have a table: which nets neck down is
    // found with the terminals, and the classes are made after that. (The report lists the
    // arrays when large pages are asked for, whatever the system gives.)
    o.self_check = false;
    o.large_pages = true;
    const RouteResult listed = route_board(b, o);
    CHECK(session(b, listed) == session(b, plain));
    long long disk_tables = 0, edge_tables = 0;
    for (const auto& a : listed.large_pages.arrays) {
        if (a.name == "class_disk") disk_tables = a.blocks;
        if (a.name == "class_edge") edge_tables = a.blocks;
    }
    CHECK(disk_tables == 2);  // the track disk (600 um wide) and the neck disk (200 um clearance)
    CHECK(edge_tables == 2);  // (600, 200) and (the default width, 200)
    // And answers at the narrow width are used again, not only made.
    CHECK(plain.work.class_disk_misses < plain.work.class_disk_lookups);
}

TEST_CASE("class tests: a board with the default class alone keeps nothing and counts nothing", "[router][classes]") {
    BoardSpec s;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}, {"SMD1", "U3", 10000, 2000}, {"SMD1", "U4", 10000, 8000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}};
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.self_check = true;
    o.large_pages = true;  // the report then lists every array the run sized
    const RouteResult r = route_board(b, o);
    check_sound(b, r);
    CHECK(r.work.class_edge_misses == 0);
    CHECK(r.work.class_disk_lookups == 0);
    CHECK(r.work.class_disk_misses == 0);
    CHECK(r.work.class_occupancy_lookups == 0);
    CHECK(r.work.class_occupancy_misses == 0);
    CHECK(r.work.self_check.class_compared == 0);
    for (const auto& a : r.large_pages.arrays) {
        CHECK(a.name != "class_slot");
        CHECK(a.name != "class_edge");
        CHECK(a.name != "class_disk");
        CHECK(a.name != "class_occ");
    }
    // And a board with classes sizes them, through the grid's allocator.
    const Board c = class_board(1);
    const RouteResult rc = route_board(c, o);
    int found = 0;
    for (const auto& a : rc.large_pages.arrays)
        found += a.name == "class_slot" || a.name == "class_edge" || a.name == "class_disk" || a.name == "class_occ";
    CHECK(found == 4);
}
