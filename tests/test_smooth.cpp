// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/route_tidy.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}
int net_index(const Board& b, const std::string& name) {
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (b.nets[i].name == name) return static_cast<int>(i);
    return -1;
}
RoutedWire wire(std::vector<Vec2> pts, double width = 250, int layer = 0) {
    RoutedWire w;
    w.layer = layer;
    w.width = width;
    w.pts = std::move(pts);
    return w;
}
double length(const RoutedWire& w) {
    double s = 0;
    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) s += norm(w.pts[k + 1] - w.pts[k]);
    return s;
}
bool has_point(const RoutedWire& w, Vec2 p) {
    return std::any_of(w.pts.begin(), w.pts.end(), [&](Vec2 q) { return norm(q - p) < 1e-6; });
}
double dist_to(const RoutedWire& w, Vec2 p) {
    double d = 1e300;
    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) d = std::min(d, dist_point_shape(p, Shape::capsule(w.pts[k], w.pts[k + 1], 0)));
    return d;
}
// Pads A at (2000,5000) and B at (12000,5000) on net N, plus optional extras.
struct Fixture {
    Board b;
    RouteResult r;
    int n = -1;
    explicit Fixture(BoardSpec s) {
        s.comps.insert(s.comps.begin(), {{"TP1", "A", 2000, 5000}, {"TP1", "B", 12000, 5000}});
        b = read_dsn(make_dsn(s));
        n = net_index(b, "N");
        r.nets.resize(b.nets.size());
    }
};
BoardSpec spec(std::vector<std::string> extra_pins = {}) {
    BoardSpec s;
    std::vector<std::string> pins{"A-1", "B-1"};
    pins.insert(pins.end(), extra_pins.begin(), extra_pins.end());
    s.nets.push_back({"N", pins});
    return s;
}
}  // namespace

TEST_CASE("pull-tight: a staircase on an empty board becomes straight", "[smooth]") {
    Fixture f(spec());
    f.r.nets[f.n].wires.push_back(wire({{2000, 5000}, {4000, 5000}, {5000, 6000}, {7000, 6000}, {8000, 5000}, {12000, 5000}}));
    double before = length(f.r.nets[f.n].wires[0]);
    CHECK(detail::pull_tight(f.b, f.r, detail::with_margin(opts())) == 1);
    const auto& w = f.r.nets[f.n].wires[0];
    CHECK(w.pts.size() == 2);
    CHECK(length(w) < before);
    CHECK(verify_routes(f.b, f.r, opts()).empty());
    // Already tight: nothing more to do.
    CHECK(detail::pull_tight(f.b, f.r, detail::with_margin(opts())) == 0);
}

TEST_CASE("pull-tight: never cuts through another net's pad", "[smooth]") {
    BoardSpec s = spec();
    s.comps.push_back({"TP1", "X", 6000, 5000});
    s.nets.push_back({"OTHER", {"X-1"}});
    Fixture f(s);
    RoutedWire w0 = wire({{2000, 5000}, {3500, 5000}, {5500, 7000}, {6500, 7000}, {8500, 5000}, {12000, 5000}});
    f.r.nets[f.n].wires.push_back(w0);
    REQUIRE(verify_routes(f.b, f.r, opts()).empty());
    detail::pull_tight(f.b, f.r, detail::with_margin(opts()));
    const auto& w = f.r.nets[f.n].wires[0];
    CHECK(norm(w.pts.front() - w0.pts.front()) < 1e-9);
    CHECK(norm(w.pts.back() - w0.pts.back()) < 1e-9);
    CHECK(length(w) <= length(w0) + 1e-9);
    CHECK(verify_routes(f.b, f.r, opts()).empty());
}

TEST_CASE("pull-tight: junctions stay where other wires attach", "[smooth]") {
    BoardSpec s = spec({"C-1"});
    s.comps.push_back({"TP1", "C", 5500, 9000});
    Fixture g(s);
    g.r.nets[g.n].wires.push_back(wire({{2000, 5000}, {3500, 5000}, {5500, 7000}, {6500, 7000}, {8500, 5000}, {12000, 5000}}));
    g.r.nets[g.n].wires.push_back(wire({{5500, 7000}, {5500, 9000}}));
    detail::pull_tight(g.b, g.r, detail::with_margin(opts()));
    CHECK(has_point(g.r.nets[g.n].wires[0], {5500, 7000}));
    CHECK(verify_routes(g.b, g.r, opts()).empty());
}

TEST_CASE("pull-tight: keeps touching a same-net pad it passed over", "[smooth]") {
    BoardSpec s = spec({"D-1"});
    s.comps.push_back({"TP1", "D", 6000, 6000});
    Fixture f(s);
    f.r.nets[f.n].wires.push_back(wire({{2000, 5000}, {4000, 5000}, {5000, 6000}, {6000, 6000}, {7000, 5000}, {12000, 5000}}));
    detail::pull_tight(f.b, f.r, detail::with_margin(opts()));
    CHECK(dist_to(f.r.nets[f.n].wires[0], {6000, 6000}) <= 800 + 125);
    CHECK(verify_routes(f.b, f.r, opts()).empty());
}

TEST_CASE("pull-tight: a barely overlapping fixed-copper contact is kept (review)", "[smooth]") {
    // The run's detour overlaps a same-net fixed track by 2 nm (connected in KiCad 10.0.9).
    // Straightening the detour away (or down to edge-touch) would cut pad D off the net.
    const double end_y = 6000 + 125 + 125 - 2e-3;
    BoardSpec bs = spec({"D-1"});
    bs.comps.push_back({"TP1", "D", 6000, 8000});
    Fixture f(bs);
    f.b.fixed_wires.push_back({f.n, 0, 250, {{6000, end_y}, {6000, 8000}}});
    f.r.nets[f.n].wires.push_back(wire({{2000, 5000}, {4000, 5000}, {5000, 6000}, {6000, 6000}, {7000, 5000}, {12000, 5000}}));
    const Shape track = Shape::capsule({6000, end_y}, {6000, 8000}, 125);
    REQUIRE(shapes_connect(Shape::capsule({5000, 6000}, {6000, 6000}, 125), track));
    REQUIRE(krtest::copper_connected(f.b, f.r, f.n, true));
    detail::pull_tight(f.b, f.r, detail::with_margin(opts()));
    CHECK(dist_to(f.r.nets[f.n].wires[0], {6000, end_y}) < 250);
    CHECK(verify_routes(f.b, f.r, opts()).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n, true));  // D included, through the fixed track
}

TEST_CASE("pull-tight: a pad reached only through overlapping fixed copper stays connected (review)", "[smooth]") {
    // Pad D hangs on a same-net fixed track overlapping the run's detour by 1 um.
    // Straightening the detour would cut D off, and only the connectivity check would see it.
    BoardSpec s = spec({"D-1"});
    s.comps.push_back({"TP1", "D", 6000, 8000});
    Fixture f(s);
    f.b.fixed_wires.push_back({f.n, 0, 250, {{6000, 6249}, {6000, 8000}}});
    f.r.nets[f.n].wires.push_back(wire({{2000, 5000}, {4000, 5000}, {5000, 6000}, {6000, 6000}, {7000, 5000}, {12000, 5000}}));
    REQUIRE(shapes_connect(Shape::capsule({5000, 6000}, {6000, 6000}, 125), Shape::capsule({6000, 6249}, {6000, 8000}, 125)));
    REQUIRE(krtest::copper_connected(f.b, f.r, f.n, true));
    detail::pull_tight(f.b, f.r, detail::with_margin(opts()));
    CHECK(krtest::copper_connected(f.b, f.r, f.n, true));
    CHECK(verify_routes(f.b, f.r, opts()).empty());
}

namespace {
// No clearance and no margins at all: only touching is forbidden.
RouterOptions bare() {
    RouterOptions o = opts();
    o.clearance_margin_um = 0;
    o.routed_margin_um = 0;
    return o;
}
// Net N's pads as in Fixture, and pad X of another net O out of the way.
BoardSpec two_nets() {
    BoardSpec s = spec();
    s.clearance = 0;
    s.comps.push_back({"TP1", "X", 16000, 8000});
    s.nets.push_back({"O", {"X-1"}});
    return s;
}
}  // namespace

TEST_CASE("verify: copper of another net tangent to within rounding is touching (review)", "[smooth][verify]") {
    // With no clearance required only touching is forbidden. O's track ends 1e-9 um from N's:
    // tangent as far as arithmetic can say, and whether that computes as 0 depends on rounding.
    for (double gap : {1e-9, 1.0}) {
        CAPTURE(gap);
        Fixture f(two_nets());
        const int o = net_index(f.b, "O");
        f.r.nets[f.n].wires.push_back(wire({{2000, 5000}, {12000, 5000}}));
        f.r.nets[o].wires.push_back(wire({{16000, 8000}, {7000, 8000}, {7000, 5000 + 125 + 125 + gap}}));
        const double d = dist_shape_shape(Shape::capsule({2000, 5000}, {12000, 5000}, 125),
                                          Shape::capsule({7000, 8000}, {7000, 5000 + 125 + 125 + gap}, 125));
        REQUIRE(d > 0);
        const bool flagged = !verify_routes(f.b, f.r, bare()).empty();
        CHECK(flagged == (gap < 1e-6));  // a micrometre apart is apart; 1e-9 is touching
    }
}

TEST_CASE("pull-tight: will not straighten into copper of another net tangent to within rounding (review)", "[smooth]") {
    // O's fixed track lies 1e-9 um from where N's run would be if its detour were pulled straight.
    Fixture f(two_nets());
    const int o = net_index(f.b, "O");
    const double y = 5000 + 125 + 125 + 1e-9;
    f.b.fixed_wires.push_back({o, 0, 250, {{5500, y}, {7000, y}}});
    f.r.nets[f.n].wires.push_back(wire({{2000, 5000}, {4000, 5000}, {5000, 4000}, {7000, 4000}, {8000, 5000}, {12000, 5000}}));
    const Shape other = Shape::capsule({5500, y}, {7000, y}, 125);
    REQUIRE(dist_shape_shape(Shape::capsule({2000, 5000}, {12000, 5000}, 125), other) > 0);       // the straight run:
    REQUIRE(dist_shape_shape(Shape::capsule({2000, 5000}, {12000, 5000}, 125), other) < 1e-6);    // tangent
    detail::pull_tight(f.b, f.r, detail::with_margin(bare()));
    const RoutedWire& w = f.r.nets[f.n].wires[0];
    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
        CHECK(dist_shape_shape(Shape::capsule(w.pts[k], w.pts[k + 1], 125), other) > 1e-6);
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
}

TEST_CASE("pull-tight: a tangent pad's gap is within the contact tolerance however it rounds (review)", "[smooth]") {
    // A reviewer's case: a 101.023 um track with a corner at the origin and a round pad of the
    // same diameter at (9.785, 100.548). The centres are exactly two radii apart, and the gap
    // computes as 0 with std::hypot on glibc and as 1.4e-14 with sqrt.
    const double w = 101.023;
    const Shape pad = Shape::circle({9.785, 100.548}, w / 2);
    for (const Shape& seg : {Shape::capsule({-100, 0}, {0, 0}, w / 2), Shape::capsule({0, 0}, {0, -100}, w / 2)}) {
        const double gap = dist_shape_shape(seg, pad);
        CHECK(gap >= 0);
        CHECK(gap <= 1e-6);
    }
    CHECK(dist_shape_shape(Shape::capsule({-100, 0}, {0, -100}, w / 2), pad) > 40);  // the shortcut loses it
}

TEST_CASE("pull-tight: keeps touching same-net fixed copper it passed over", "[smooth]") {
    // The run detours over a via, or a track, of its own net that isn't a pad (say a reserved
    // escape): a path may have reached its pad through it, so straightening must keep contact.
    const RoutedWire w0 = wire({{2000, 5000}, {4000, 5000}, {5000, 6000}, {6000, 6000}, {7000, 5000}, {12000, 5000}});
    SECTION("a fixed via") {
        Fixture f(spec());
        REQUIRE(!f.b.vias.empty());
        f.b.fixed_vias.push_back({f.n, 0, {6000, 6000}});
        f.r.nets[f.n].wires.push_back(w0);
        detail::pull_tight(f.b, f.r, detail::with_margin(opts()));
        CHECK(dist_to(f.r.nets[f.n].wires[0], {6000, 6000}) <= f.b.vias[0].diameter / 2 + 125);
    }
    SECTION("a fixed track") {
        Fixture f(spec());
        f.b.fixed_wires.push_back({f.n, 0, 250, {{6000, 6000}, {6000, 8000}}});
        f.r.nets[f.n].wires.push_back(w0);
        detail::pull_tight(f.b, f.r, detail::with_margin(opts()));
        CHECK(dist_to(f.r.nets[f.n].wires[0], {6000, 6000}) <= 125 + 125);
    }
    SECTION("another net's fixed copper elsewhere doesn't hold it") {
        BoardSpec s = spec();
        s.comps.push_back({"TP1", "X", 6000, 9000});
        s.nets.push_back({"OTHER", {"X-1"}});
        Fixture f(s);
        f.b.fixed_wires.push_back({net_index(f.b, "OTHER"), 0, 250, {{6000, 9000}, {6000, 8500}}});
        f.r.nets[f.n].wires.push_back(w0);
        CHECK(detail::pull_tight(f.b, f.r, detail::with_margin(opts())) == 1);
        CHECK(f.r.nets[f.n].wires[0].pts.size() == 2);
    }
}

TEST_CASE("pull-tight: a dogleg replaces a non-octilinear staircase", "[smooth]") {
    // From P to a point up and to the right, through many small steps.
    BoardSpec s;
    s.comps = {{"TP1", "P", 2000, 2000}, {"TP1", "Q", 12000, 6000}};
    s.nets.push_back({"M", {"P-1", "Q-1"}});
    Board b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(b.nets.size());
    int m = net_index(b, "M");
    r.nets[m].wires.push_back(wire({{2000, 2000}, {3000, 2000}, {4000, 3000}, {6000, 3000}, {7000, 4000}, {9000, 4000},
                                    {10000, 5000}, {11000, 5000}, {12000, 6000}}));
    double before = length(r.nets[m].wires[0]);
    CHECK(detail::pull_tight(b, r, detail::with_margin(opts())) == 1);
    const auto& w = r.nets[m].wires[0];
    CHECK(w.pts.size() == 3);
    CHECK(length(w) < before);
    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
        double dx = std::abs(w.pts[k + 1].x - w.pts[k].x), dy = std::abs(w.pts[k + 1].y - w.pts[k].y);
        CHECK((dx < 1e-6 || dy < 1e-6 || std::abs(dx - dy) < 1e-6));
    }
    CHECK(verify_routes(b, r, opts()).empty());
}

TEST_CASE("pull-tight: a nearby via of another net blocks the shortcut", "[smooth]") {
    BoardSpec s = spec();
    s.nets.push_back({"V", {}});
    Fixture g(s);
    int v = net_index(g.b, "V");
    REQUIRE(v >= 0);
    g.r.nets[g.n].wires.push_back(wire({{2000, 5000}, {4000, 5000}, {5000, 6500}, {7000, 6500}, {8000, 5000}, {12000, 5000}}));
    g.r.nets[v].vias.push_back({0, {6000, 5000}});
    g.r.nets[v].wires.push_back(wire({{6000, 5000}, {6000, 3000}}));
    detail::pull_tight(g.b, g.r, detail::with_margin(opts()));
    CHECK(verify_routes(g.b, g.r, opts()).empty());
    CHECK(dist_to(g.r.nets[g.n].wires[0], {6000, 5000}) > 300);
}

TEST_CASE("bucket_grid: the table stays bounded and ordinary areas are unchanged", "[smooth][obstacles]") {
    using kr::detail::bucket_grid;
    using kr::detail::kMaxBuckets;
    int nx = 0, ny = 0;
    // An ordinary board: the bucket asked for, and one more column than the extent needs.
    CHECK(bucket_grid(Box{0, 0, 100000, 50000}, 2000, nx, ny) == 2000);
    CHECK(nx == 51);
    CHECK(ny == 26);
    CHECK(bucket_grid(Box{0, 0, 100001, 0}, 2000, nx, ny) == 2000);
    CHECK(nx == 52);
    CHECK(ny == 1);
    // Exactly at the limit is kept: 1999 by 1999 buckets of extent, 2000 by 2000 in the table.
    CHECK(bucket_grid(Box{0, 0, 1999 * 2000.0, 1999 * 2000.0}, 2000, nx, ny) == 2000);
    CHECK(static_cast<double>(nx) * ny == kMaxBuckets);
    // One step over: the bucket doubles.
    CHECK(bucket_grid(Box{0, 0, 2000 * 2000.0, 1999 * 2000.0}, 2000, nx, ny) == 4000);
    CHECK(static_cast<double>(nx) * ny <= kMaxBuckets);
    // The fuzz harness's case: a track 25 m from a 20 mm board.
    double used = bucket_grid(Box{-1000, -1000, 25003000, 11000}, 2000, nx, ny);
    CHECK(used == 2000);  // long and thin: 12503 by 7 buckets
    CHECK(static_cast<double>(nx) * ny <= kMaxBuckets);
    used = bucket_grid(Box{-1000, -25000000, 25003000, 11000}, 2000, nx, ny);
    CHECK(used > 2000);   // 25 m both ways would be 156 million buckets
    CHECK(static_cast<double>(nx) * ny <= kMaxBuckets);
    CHECK(nx >= 1);
    CHECK(ny >= 1);
    // Extents no int could count, a bucket that is not a size, and areas that are not areas.
    CHECK(bucket_grid(Box{0, 0, 1e18, 1e18}, 2000, nx, ny) > 2000);
    CHECK(static_cast<double>(nx) * ny <= kMaxBuckets);
    for (double bad : {0.0, -5.0, std::nan(""), HUGE_VAL}) {
        CHECK(bucket_grid(Box{0, 0, 3000, 1000}, bad, nx, ny) == 1000);
        CHECK(nx == 4);
        CHECK(ny == 2);
    }
    for (const Box& odd : {Box{}, Box{0, 0, HUGE_VAL, 10}, Box{0, 0, std::nan(""), 10}, Box{5, 5, 4, 9}}) {
        CHECK(bucket_grid(odd, 2000, nx, ny) == 2000);
        CHECK(nx == 1);
        CHECK(ny == 1);
    }
}

TEST_CASE("floor_to_cell: floor for every in-range value, saturated outside int", "[smooth][obstacles]") {
    using kr::detail::floor_to_cell;
    using kr::detail::kCellLimit;
    CHECK(floor_to_cell(0.0) == 0);
    CHECK(floor_to_cell(2.7) == 2);
    CHECK(floor_to_cell(-0.5) == -1);
    CHECK(floor_to_cell(-3.0) == -3);
    CHECK(floor_to_cell(kCellLimit - 0.5) == kCellLimit - 1);
    CHECK(floor_to_cell(-kCellLimit + 0.5) == -kCellLimit);
    // The fuzz harness's case (fuzz/regressions/far-wire-cell-index.dsn): a coordinate of 2e14
    // over a 10 um grid. A plain cast is undefined there.
    CHECK(floor_to_cell(1.74292e12) == kCellLimit);
    CHECK(floor_to_cell(-1e300) == -kCellLimit);
    CHECK(floor_to_cell(std::numeric_limits<double>::infinity()) == kCellLimit);
    CHECK(floor_to_cell(-std::numeric_limits<double>::infinity()) == -kCellLimit);
    CHECK(floor_to_cell(std::numeric_limits<double>::quiet_NaN()) == -kCellLimit);
    // Room for a caller's +-1 without overflow.
    CHECK(floor_to_cell(1e18) + 1 > 0);
    CHECK(floor_to_cell(-1e18) - 1 < 0);
}

TEST_CASE("ceil_to_cell: ceil for every in-range value, saturated outside int", "[smooth][obstacles]") {
    using kr::detail::ceil_to_cell;
    using kr::detail::kCellLimit;
    const double limit = static_cast<double>(kCellLimit);
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(ceil_to_cell(0.0) == 0);
    CHECK(ceil_to_cell(-0.0) == 0);
    CHECK(ceil_to_cell(2.1) == 3);
    CHECK(ceil_to_cell(3.0) == 3);
    CHECK(ceil_to_cell(-0.5) == 0);
    CHECK(ceil_to_cell(-2.7) == -2);
    // Positive saturation bound and its immediate integer and floating-point neighbours.
    CHECK(ceil_to_cell(limit - 1.0) == kCellLimit - 1);
    CHECK(ceil_to_cell(std::nextafter(limit - 1.0, limit)) == kCellLimit);
    CHECK(ceil_to_cell(limit - 0.5) == kCellLimit);
    CHECK(ceil_to_cell(std::nextafter(limit, 0.0)) == kCellLimit);
    CHECK(ceil_to_cell(limit) == kCellLimit);
    CHECK(ceil_to_cell(std::nextafter(limit, inf)) == kCellLimit);
    CHECK(ceil_to_cell(limit + 1.0) == kCellLimit);
    // Negative saturation bound and its immediate integer and floating-point neighbours.
    CHECK(ceil_to_cell(-limit - 1.0) == -kCellLimit);
    CHECK(ceil_to_cell(std::nextafter(-limit, -inf)) == -kCellLimit);
    CHECK(ceil_to_cell(-limit - 0.5) == -kCellLimit);
    CHECK(ceil_to_cell(-limit) == -kCellLimit);
    CHECK(ceil_to_cell(std::nextafter(-limit, 0.0)) == -kCellLimit + 1);
    CHECK(ceil_to_cell(-limit + 0.5) == -kCellLimit + 1);
    CHECK(ceil_to_cell(-limit + 1.0) == -kCellLimit + 1);
    CHECK(ceil_to_cell(std::nextafter(-limit + 1.0, 0.0)) == -kCellLimit + 2);
    // The fuzz job's case (fuzz/regressions/huge-class-width.dsn): a stamp radius of 8e43 cells.
    CHECK(ceil_to_cell(8.01333e43) == kCellLimit);
    CHECK(ceil_to_cell(-1e300) == -kCellLimit);
    CHECK(ceil_to_cell(inf) == kCellLimit);
    CHECK(ceil_to_cell(-inf) == -kCellLimit);
    CHECK(ceil_to_cell(nan) == kCellLimit);
    CHECK(ceil_to_cell(-nan) == kCellLimit);
    // Room for a caller's +-1 without signed overflow on either side.
    CHECK(ceil_to_cell(1e18) + 1 > 0);
    CHECK(ceil_to_cell(-1e18) - 1 < 0);
}

TEST_CASE("router: an existing track ending 2e8 mm off the board routes legally", "[smooth][router]") {
    // Found by the fuzz job on pull request #32: the far end's cell index was cast from a double
    // beyond int's range (undefined; the sanitizers stop on it). The route of N must be unchanged.
    BoardSpec s;
    s.comps.push_back({"TP1", "A", 3000, 5000});
    s.comps.push_back({"TP1", "B", 17000, 5000});
    s.comps.push_back({"TP1", "C", 10000, 8000});
    s.nets.push_back({"N", {"A-1", "B-1"}});
    s.nets.push_back({"C", {"C-1"}});
    Board plain = read_dsn(make_dsn(s));
    s.wiring = "    (wire (path F.Cu 250 2000 2000 3000 200000000000000) (net C) (type protect))\n";
    CHECK_THROWS_AS(read_dsn(make_dsn(s)), ParseError);
    Board far = plain;
    far.fixed_wires.push_back({1, 0, 250, {{2000, 2000}, {3000, 2e14}}});
    REQUIRE(far.fixed_wires.size() == 1);
    for (int inc : {0, 1}) {
        RouterOptions o = opts();
        o.incremental = inc;
        RouteResult a = route_board(plain, o), b = route_board(far, o);
        const int n = net_index(far, "N");
        REQUIRE(n >= 0);
        CHECK(a.nets[n].complete());
        CHECK(b.nets[n].complete());
        CHECK(verify_routes(far, b, o).empty());
        CHECK(krtest::copper_connected(far, b, n));
        REQUIRE(a.nets[n].wires.size() == b.nets[n].wires.size());
        CHECK(a.nets[n].vias.size() == b.nets[n].vias.size());
    }
}

TEST_CASE("pull-tight: existing copper far from the board does not size the index", "[smooth][router]") {
    // Found by the fuzz harness (plan item 21): a protected track with one end 25 m away, and
    // another 25 m the other way, made the pull-tight index ask for gigabytes. The route must
    // come out as it does without them: they touch nothing.
    BoardSpec s;
    s.comps.push_back({"TP1", "A", 3000, 5000});
    s.comps.push_back({"TP1", "B", 17000, 5000});
    s.comps.push_back({"TP1", "C", 10000, 8000});
    s.nets.push_back({"N", {"A-1", "B-1"}});
    s.nets.push_back({"C", {"C-1"}});
    Board plain = read_dsn(make_dsn(s));
    s.wiring = "    (wire (path F.Cu 250 25002000 2000 25003000 2000) (net C) (type protect))\n"
               "    (wire (path F.Cu 250 2000 -25002000 2000 -25003000) (net C) (type protect))\n";
    CHECK_THROWS_AS(read_dsn(make_dsn(s)), ParseError);
    Board far = plain;
    far.fixed_wires.push_back({1, 0, 250, {{25002000, 2000}, {25003000, 2000}}});
    far.fixed_wires.push_back({1, 0, 250, {{2000, -25002000}, {2000, -25003000}}});
    REQUIRE(far.fixed_wires.size() == 2);
    RouterOptions o = opts();
    o.incremental = 0;  // the far copper is an obstacle only, as in the fuzz run
    RouteResult a = route_board(plain, o), b = route_board(far, o);
    const int n = net_index(far, "N");
    REQUIRE(n >= 0);
    REQUIRE(net_index(plain, "N") == n);
    // Each result on its own first: complete, legal, and its copper really joins the pads.
    CHECK(a.nets[n].complete());
    CHECK(b.nets[n].complete());
    CHECK(verify_routes(plain, a, o).empty());
    CHECK(verify_routes(far, b, o).empty());
    CHECK(krtest::copper_connected(plain, a, n));
    CHECK(krtest::copper_connected(far, b, n));
    // Then the same copper: wires by layer, width and point, vias by padstack and place.
    REQUIRE(a.nets[n].vias.size() == b.nets[n].vias.size());
    for (std::size_t i = 0; i < a.nets[n].vias.size(); ++i) {
        CHECK(a.nets[n].vias[i].padstack == b.nets[n].vias[i].padstack);
        CHECK(a.nets[n].vias[i].pos.x == b.nets[n].vias[i].pos.x);
        CHECK(a.nets[n].vias[i].pos.y == b.nets[n].vias[i].pos.y);
    }
    REQUIRE(a.nets[n].wires.size() == b.nets[n].wires.size());
    for (std::size_t i = 0; i < a.nets[n].wires.size(); ++i) {
        CHECK(a.nets[n].wires[i].layer == b.nets[n].wires[i].layer);
        CHECK(a.nets[n].wires[i].width == b.nets[n].wires[i].width);
        REQUIRE(a.nets[n].wires[i].pts.size() == b.nets[n].wires[i].pts.size());
        for (std::size_t k = 0; k < a.nets[n].wires[i].pts.size(); ++k) {
            CHECK(a.nets[n].wires[i].pts[k].x == b.nets[n].wires[i].pts[k].x);
            CHECK(a.nets[n].wires[i].pts[k].y == b.nets[n].wires[i].pts[k].y);
        }
    }
}

TEST_CASE("pull-tight: respects concave notch of a keepout (window ...) while straightening inside it", "[smooth][keepout]") {
    BoardSpec s = spec();
    s.w = 20000;
    s.h = 12000;
    // Frame keepout with a notch rising into y=[0,6500] between x=[6000,8000].
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  0 0  20000 0  20000 12000  0 12000  0 0)"
        " (window (polygon F.Cu 0  1000 1000  6000 1000  6000 6500  8000 6500"
        "  8000 1000  19000 1000  19000 11000  1000 11000  1000 1000)))\n";
    Fixture f(s);
    // Detour over the notch with an unnecessary staircase on top: pull-tight can smooth the top
    // staircase, but must stay clear of the notch and pass exact verification.
    RoutedWire w0 = wire({{2000, 5000}, {4000, 5000}, {4000, 9000}, {6000, 9000},
                          {7000, 10000}, {9000, 10000}, {10000, 9000}, {12000, 5000}});
    f.r.nets[f.n].wires.push_back(w0);
    REQUIRE(verify_routes(f.b, f.r, opts()).empty());
    detail::pull_tight(f.b, f.r, detail::with_margin(opts()));
    const auto& w = f.r.nets[f.n].wires[0];
    CHECK(length(w) <= length(w0) + 1e-9);
    CHECK(verify_routes(f.b, f.r, opts()).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
}

TEST_CASE("pull-tight: merges degree-2 wire splice and straightens across it", "[smooth][item16]") {
    Fixture f(spec());
    // Two separate same-layer same-width wires joined at a degree-2 midpoint with a detour jog.
    f.r.nets[f.n].wires.push_back(wire({{2000, 5000}, {4000, 5000}, {5000, 6000}, {7000, 6000}}));
    f.r.nets[f.n].wires.push_back(wire({{7000, 6000}, {8000, 5000}, {12000, 5000}}));
    const double before = length(f.r.nets[f.n].wires[0]) + length(f.r.nets[f.n].wires[1]);
    CHECK(detail::pull_tight(f.b, f.r, detail::with_margin(opts())) >= 1);
    double after = 0.0;
    for (const auto& w : f.r.nets[f.n].wires) after += length(w);
    CHECK(f.r.nets[f.n].wires.size() == 1);
    CHECK(f.r.nets[f.n].wires[0].pts.size() == 2);
    CHECK(after < before - 100.0);
    CHECK(verify_routes(f.b, f.r, opts()).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
}

TEST_CASE("pull-tight: pulls tight across a degree-3 T-junction and respects blocked control", "[smooth][item16]") {
    // Open case: trunk bows up to y=7500 with a branch going up to pad C at (7000, 9000);
    // straightening the trunk horizontally at y=5000 and extending the branch down saves wire length
    // because the trunk detour saved > extra branch stem.
    BoardSpec s = spec({"C-1"});
    s.w = 16000;
    s.h = 12000;
    s.comps.push_back({"TP1", "C", 7000, 10000});
    Fixture open(s);
    open.r.nets[open.n].wires.push_back(
        wire({{2000, 5000}, {3000, 5000}, {3000, 7500}, {7000, 7500}, {11000, 7500}, {11000, 5000}, {12000, 5000}}));
    open.r.nets[open.n].wires.push_back(wire({{7000, 7500}, {7000, 10000}}));
    double before = 0.0;
    for (const auto& w : open.r.nets[open.n].wires) before += length(w);
    REQUIRE(verify_routes(open.b, open.r, opts()).empty());
    REQUIRE(krtest::copper_connected(open.b, open.r, open.n));
    CHECK(detail::pull_tight(open.b, open.r, detail::with_margin(opts())) >= 1);
    double after = 0.0;
    for (const auto& w : open.r.nets[open.n].wires) after += length(w);
    CHECK(after < before - 500.0);
    CHECK(verify_routes(open.b, open.r, opts()).empty());
    CHECK(krtest::copper_connected(open.b, open.r, open.n));

    // Blocked control: a keepout directly across y=[4500, 6800] prevents flattening the trunk.
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  4000 4000  10000 4000  10000 6800  4000 6800))\n";
    Fixture blocked(s);
    blocked.r.nets[blocked.n].wires.push_back(
        wire({{2000, 5000}, {3000, 5000}, {3000, 7500}, {7000, 7500}, {11000, 7500}, {11000, 5000}, {12000, 5000}}));
    blocked.r.nets[blocked.n].wires.push_back(wire({{7000, 7500}, {7000, 10000}}));
    REQUIRE(verify_routes(blocked.b, blocked.r, opts()).empty());
    detail::pull_tight(blocked.b, blocked.r, detail::with_margin(opts()));
    CHECK(verify_routes(blocked.b, blocked.r, opts()).empty());
    CHECK(krtest::copper_connected(blocked.b, blocked.r, blocked.n));
    double blocked_after = 0.0;
    for (const auto& w : blocked.r.nets[blocked.n].wires) blocked_after += length(w);
    CHECK(blocked_after > after + 500.0);
}

TEST_CASE("pull-tight: slides close-running parallel segments apart when room exists", "[smooth][item16]") {
    BoardSpec s;
    s.w = 20000;
    s.h = 12000;
    s.comps = {{"TP1", "A1", 2000, 5000}, {"TP1", "A2", 18000, 5000},
               {"TP1", "B1", 2000, 9000}, {"TP1", "B2", 18000, 9000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    // Keepout above y=6200 prevents Stage 2 from pulling B straight to y=9000, while leaving
    // open room between y=5500 and y=6200 so Stage 4 slides B's parallel run away from A at y=5000.
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  5500 6200  14500 6200  14500 11500  5500 11500))\n";
    Board b_open = read_dsn(make_dsn(s));
    const int na = net_index(b_open, "A"), nb = net_index(b_open, "B");
    REQUIRE(na >= 0);
    REQUIRE(nb >= 0);
    RouteResult r_open;
    r_open.nets.resize(b_open.nets.size());
    r_open.nets[static_cast<std::size_t>(na)].wires.push_back(wire({{2000, 5000}, {18000, 5000}}));
    r_open.nets[static_cast<std::size_t>(nb)].wires.push_back(
        wire({{2000, 9000}, {5000, 9000}, {5000, 5500}, {15000, 5500}, {15000, 9000}, {18000, 9000}}));
    const RouterOptions o = opts();
    REQUIRE(verify_routes(b_open, r_open, o).empty());
    const CopperAudit aud_before = detail::audit_copper(b_open, r_open, o);
    CHECK(aud_before.close_run_mm > 5.0);
    detail::pull_tight(b_open, r_open, detail::with_margin(o));
    const CopperAudit aud_after = detail::audit_copper(b_open, r_open, o);
    CHECK(aud_after.close_run_mm < aud_before.close_run_mm);
    CHECK(verify_routes(b_open, r_open, o).empty());
    CHECK(krtest::copper_connected(b_open, r_open, na));
    CHECK(krtest::copper_connected(b_open, r_open, nb));

    // Blocked control: keepout spans x=[5000,15000], y=[5835,8500] so B's parallel run at y=5500
    // has zero legal room to slide upward away from A (5500 + hw 125 + clr 200 + margin 10 = 5835).
    BoardSpec sb = s;
    sb.extra_structure = "    (keepout \"\" (polygon F.Cu 0  5000 5835  15000 5835  15000 11500  5000 11500))\n";
    Board b_blk = read_dsn(make_dsn(sb));
    RouteResult r_blk;
    r_blk.nets.resize(b_blk.nets.size());
    r_blk.nets[static_cast<std::size_t>(na)].wires.push_back(wire({{2000, 5000}, {18000, 5000}}));
    r_blk.nets[static_cast<std::size_t>(nb)].wires.push_back(
        wire({{2000, 9000}, {4000, 9000}, {4000, 5500}, {16000, 5500}, {16000, 9000}, {18000, 9000}}));
    REQUIRE(verify_routes(b_blk, r_blk, o).empty());
    detail::pull_tight(b_blk, r_blk, detail::with_margin(o));
    // Middle segment cannot move above y=5500 (keepout blocks upward shift, A blocks downward shift).
    double min_y_mid = 1e9;
    for (const auto& pt : r_blk.nets[static_cast<std::size_t>(nb)].wires[0].pts)
        if (pt.x >= 4000.0 && pt.x <= 16000.0) min_y_mid = std::min(min_y_mid, pt.y);
    CHECK(std::abs(min_y_mid - 5500.0) < 1e-6);
    CHECK(verify_routes(b_blk, r_blk, o).empty());
    CHECK(krtest::copper_connected(b_blk, r_blk, nb));
}

TEST_CASE("copper audit: counts every column accurately on synthetic boards", "[smooth][audit][item16]") {
    // 1. Corners, stubs, vias-in-SMD-pad, and width changes (neck-down vs other).
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.comps = {{"SMD1", "S1", 3000, 5000}, {"SMD1", "S2", 18000, 5000}, {"TP1", "T1", 10000, 12000}};
    s.nets = {{"N", {"S1-1", "S2-1", "T1-1"}}};
    Board b = read_dsn(make_dsn(s));
    const int ni = net_index(b, "N");
    REQUIRE(ni >= 0);

    RouteResult r;
    r.nets.resize(b.nets.size());
    auto& nr = r.nets[static_cast<std::size_t>(ni)];
    // Wire 1 (narrow 250 um, neck-down out of S1): right-angle corner at (3000, 5500) -> NO, put 90 deg at (3500, 5000):
    // S1(3000,5000) -> (3500,5000) [neckdown width change at (3500,5000), 500 um from S1 <= 1000 um neckdown]
    nr.wires.push_back(wire({{3000, 5000}, {3500, 5000}}, 250, 0));
    // Wide 400 um run: (3500,5000) -> (6000,5000) -> (6000,8000) [90 deg corner #1]
    // -> (8000,6000) [135 deg turn / 45 deg acute corner #1] -> (10000,6000) [45 deg turn, not acute/90]
    // -> (12000,6000) [collinear width change OTHER, far from pads]
    nr.wires.push_back(wire({{3500, 5000}, {6000, 5000}, {6000, 8000}, {8000, 6000}, {12000, 6000}}, 400, 0));
    // Narrow 250 um run from (12000,6000) -> (18000,6000) -> (18000,5000) [90 deg corner #2] to S2
    nr.wires.push_back(wire({{12000, 6000}, {18000, 6000}, {18000, 5000}}, 250, 0));
    // One loose stub hanging off (10000, 6000) up to (10000, 9000) (does not reach T1 at 10000, 12000):
    // T-junction at (10000, 6000) is 90 deg (0 right-angle, 0 acute, same 400 um width), open end at (10000, 9000) is 1 stub!
    nr.wires.push_back(wire({{10000, 6000}, {10000, 9000}}, 400, 0));
    // Two vias: one inside SMD pad S1 (counts as 1 via-in-SMD), one inside TH pad T1 (not SMD -> 0).
    nr.vias.push_back({0, {3000, 5000}});
    nr.vias.push_back({0, {10000, 12000}});

    RouterOptions o = opts();
    o.neckdown_um = 1000.0;
    const CopperAudit a = detail::audit_copper(b, r, o);
    CHECK(a.vias == 2);
    CHECK(a.segments == 8);
    CHECK(a.track_mm > 20.0);
    CHECK(a.right_angle_corners == 2);
    CHECK(a.acute_corners == 1);
    CHECK(a.stubs == 1);
    CHECK(a.vias_in_smd_pads == 1);
    CHECK(a.width_changes_neckdown == 1);
    CHECK(a.width_changes_other == 1);
    CHECK(a.close_run_mm == 0.0);

    // 2. Close-run length: parallel tracks with room vs sandwiched with no room.
    // Keep pads well clear of the 8 mm parallel middle channel (x in [5000, 13000]).
    BoardSpec cs;
    cs.w = 20000;
    cs.h = 14000;
    cs.comps = {{"TP1", "A1", 2000, 2000}, {"TP1", "A2", 16000, 2000},
                {"TP1", "B1", 2000, 6000}, {"TP1", "B2", 16000, 6000},
                {"TP1", "C1", 2000, 10000}, {"TP1", "C2", 16000, 10000}};
    cs.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}, {"C", {"C1-1", "C2-1"}}};
    Board cb = read_dsn(make_dsn(cs));
    RouteResult cr;
    cr.nets.resize(cb.nets.size());
    const int ca = net_index(cb, "A"), cb_n = net_index(cb, "B"), cc = net_index(cb, "C");
    // Only A (y=5000) and B (y=5500) routed: both run 8 mm parallel (x=5000..13000) with 50 um slack
    // and wide open room on their opposite sides (~16 mm total).
    cr.nets[static_cast<std::size_t>(ca)].wires.push_back(
        wire({{2000, 2000}, {5000, 5000}, {13000, 5000}, {16000, 2000}}));
    cr.nets[static_cast<std::size_t>(cb_n)].wires.push_back(
        wire({{2000, 6000}, {4500, 6000}, {5000, 5500}, {13000, 5500}, {13500, 6000}, {16000, 6000}}));
    REQUIRE(verify_routes(cb, cr, o).empty());
    const CopperAudit a_pair = detail::audit_copper(cb, cr, o);
    CHECK(a_pair.close_run_mm > 15.5);
    CHECK(a_pair.close_run_mm < 16.5);

    // Add C (y=6000, x=6000..12000) directly above B: B is sandwiched on that 6 mm span (0 mm room),
    // while A (8 mm, room below) and C (6 mm, room above) still have room -> ~14 mm total (not 28 mm!).
    cr.nets[static_cast<std::size_t>(cc)].wires.push_back(
        wire({{2000, 10000}, {6000, 6000}, {12000, 6000}, {16000, 10000}}));
    REQUIRE(verify_routes(cb, cr, o).empty());
    const CopperAudit a_triple = detail::audit_copper(cb, cr, o);
    CHECK(a_triple.close_run_mm > 13.5);
    CHECK(a_triple.close_run_mm < 14.5);
}

TEST_CASE("taut-corridor: shortens dogleg and wraps obstacle tautly with exact verification", "[smooth][taut]") {
    // 1. Unobstructed 45-degree dogleg becomes a single free-angle segment shorter than pull_tight.
    {
        BoardSpec s;
        s.comps = {{"TP1", "P", 2000, 2000}, {"TP1", "Q", 12000, 6000}};
        s.nets.push_back({"M", {"P-1", "Q-1"}});
        Board b = read_dsn(make_dsn(s));
        RouteResult r;
        r.nets.resize(b.nets.size());
        const int m = net_index(b, "M");
        r.nets[static_cast<std::size_t>(m)].wires.push_back(wire({{2000, 2000}, {6000, 6000}, {12000, 6000}}));
        const double before = length(r.nets[static_cast<std::size_t>(m)].wires[0]);
        REQUIRE(verify_routes(b, r, opts()).empty());
        const TautCorridorStats st = taut_corridor_shorten(b, r, opts());
        CHECK(st.nets_shortened == 1);
        CHECK(st.length_after_um < before - 500.0);
        CHECK(r.nets[static_cast<std::size_t>(m)].wires[0].pts.size() == 2);
        CHECK(verify_routes(b, r, opts()).empty());
        CHECK(krtest::copper_connected(b, r, m));
    }

    // 2. Obstacle pad blocking direct chord: pulls taut around pad without jumping across it.
    {
        BoardSpec s = spec();
        s.w = 16000;
        s.h = 12000;
        s.comps.push_back({"TP1", "X", 7000, 5000});
        s.nets.push_back({"OTHER", {"X-1"}});
        Fixture f(s);
        // Wide grid detour above pad X at (7000, 5000) (pad radius 800, wire hw 125, clearance 200 + 10 -> ~1135 um).
        const RoutedWire w0 = wire({{2000, 5000}, {4000, 5000}, {5000, 8500}, {9000, 8500}, {10000, 5000}, {12000, 5000}});
        f.r.nets[static_cast<std::size_t>(f.n)].wires.push_back(w0);
        const double before = length(w0);
        REQUIRE(verify_routes(f.b, f.r, opts()).empty());
        const TautCorridorStats st = taut_corridor_shorten(f.b, f.r, opts());
        CHECK(st.nets_shortened == 1);
        const RoutedWire& after_w = f.r.nets[static_cast<std::size_t>(f.n)].wires[0];
        CHECK(length(after_w) < before - 500.0);
        // Must stay on the y > 5000 side of pad X (homotopic corridor preserved).
        for (std::size_t k = 1; k + 1 < after_w.pts.size(); ++k) CHECK(after_w.pts[k].y > 5000.0);
        CHECK(verify_routes(f.b, f.r, opts()).empty());
        CHECK(krtest::copper_connected(f.b, f.r, f.n));
    }
}

TEST_CASE("taut-corridor: rejected path restores copper byte for byte", "[smooth][taut]") {
    BoardSpec s;
    s.comps = {{"TP1", "P", 2000, 2000}, {"TP1", "Q", 12000, 6000}};
    s.nets.push_back({"M", {"P-1", "Q-1"}});
    Board b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(b.nets.size());
    const int m = net_index(b, "M");
    const std::vector<Vec2> orig_pts = {{2000, 2000}, {4500, 4500}, {6000, 6000}, {12000, 6000}};
    r.nets[static_cast<std::size_t>(m)].wires.push_back(wire(orig_pts));
    const NetRoute snapshot = r.nets[static_cast<std::size_t>(m)];

    auto always_fail = [](const Board&, const RouteResult&, const RouterOptions&) -> std::vector<Violation> {
        return {{"synthetic verifier rejection", 0, -1, {0, 0}}};
    };
    const TautCorridorStats st = taut_corridor_shorten(b, r, opts(), {}, nullptr, always_fail);
    CHECK(st.nets_rejected_verifier >= 1);
    CHECK(st.nets_shortened == 0);
    REQUIRE(r.nets[static_cast<std::size_t>(m)].wires.size() == snapshot.wires.size());
    REQUIRE(r.nets[static_cast<std::size_t>(m)].wires[0].pts.size() == snapshot.wires[0].pts.size());
    for (std::size_t k = 0; k < orig_pts.size(); ++k) {
        CHECK(r.nets[static_cast<std::size_t>(m)].wires[0].pts[k].x == snapshot.wires[0].pts[k].x);
        CHECK(r.nets[static_cast<std::size_t>(m)].wires[0].pts[k].y == snapshot.wires[0].pts[k].y);
    }
}

TEST_CASE("taut-corridor: leaves matched lengths, differential pairs and protected nets untouched", "[smooth][taut]") {
    BoardSpec s;
    s.w = 20000;
    s.h = 16000;
    s.comps = {
        {"TP1", "A1", 2000, 2000}, {"TP1", "A2", 12000, 4000},
        {"TP1", "B1", 2000, 6000}, {"TP1", "B2", 12000, 8000},
        {"TP1", "C1", 2000, 10000}, {"TP1", "C2", 12000, 12000},
        {"TP1", "D1", 2000, 14000}, {"TP1", "D2", 12000, 14000},
    };
    s.nets = {
        {"USB_P", {"A1-1", "A2-1"}},
        {"USB_N", {"B1-1", "B2-1"}},
        {"DDR_DQ0", {"C1-1", "C2-1"}},
        {"SENS", {"D1-1", "D2-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(b.nets.size());
    const int n_p = net_index(b, "USB_P");
    const int n_n = net_index(b, "USB_N");
    const int n_t = net_index(b, "DDR_DQ0");
    const int n_l = net_index(b, "SENS");
    r.nets[static_cast<std::size_t>(n_p)].wires.push_back(wire({{2000, 2000}, {4000, 4000}, {12000, 4000}}));
    r.nets[static_cast<std::size_t>(n_n)].wires.push_back(wire({{2000, 6000}, {4000, 8000}, {12000, 8000}}));
    r.nets[static_cast<std::size_t>(n_t)].wires.push_back(wire({{2000, 10000}, {4000, 12000}, {12000, 12000}}));
    r.nets[static_cast<std::size_t>(n_l)].wires.push_back(wire({{2000, 14000}, {6000, 13000}, {12000, 14000}}));
    const RouteResult before = r;

    RouterOptions o = opts();
    o.protected_nets = {"SENS"};
    ProtectedIntent intent;
    intent.tuned_net_names.insert("DDR_DQ0");

    const TautCorridorStats st = taut_corridor_shorten(b, r, o, intent);
    CHECK(st.nets_skipped_protected == 4);
    CHECK(st.nets_shortened == 0);
    for (int idx : {n_p, n_n, n_t, n_l}) {
        const auto u = static_cast<std::size_t>(idx);
        REQUIRE(r.nets[u].wires.size() == before.nets[u].wires.size());
        REQUIRE(r.nets[u].wires[0].pts.size() == before.nets[u].wires[0].pts.size());
        for (std::size_t k = 0; k < before.nets[u].wires[0].pts.size(); ++k) {
            CHECK(r.nets[u].wires[0].pts[k].x == before.nets[u].wires[0].pts[k].x);
            CHECK(r.nets[u].wires[0].pts[k].y == before.nets[u].wires[0].pts[k].y);
        }
    }
}

TEST_CASE("taut-corridor: route_board deterministic across thread counts and off by default", "[smooth][taut][router]") {
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.comps = {{"TP1", "A", 2000, 2000}, {"TP1", "B", 15000, 7000},
               {"TP1", "X", 8000, 4500}, {"TP1", "Y", 8000, 9500}};
    s.nets = {{"N1", {"A-1", "B-1"}}, {"N2", {"X-1", "Y-1"}}};
    Board b = read_dsn(make_dsn(s));

    RouterOptions o1 = opts();
    o1.threads = 1;
    o1.taut_corridor = true;
    RouterOptions o4 = o1;
    o4.threads = 4;

    const RouteResult r1 = route_board(b, o1);
    const RouteResult r4 = route_board(b, o4);
    CHECK(verify_routes(b, r1, o1).empty());
    CHECK(verify_routes(b, r4, o4).empty());
    CHECK(r1.taut_corridor_report_json == r4.taut_corridor_report_json);
    CHECK_FALSE(r1.taut_corridor_report_json.empty());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        CHECK(krtest::copper_connected(b, r1, static_cast<int>(ni)));
        REQUIRE(r1.nets[ni].wires.size() == r4.nets[ni].wires.size());
        for (std::size_t wi = 0; wi < r1.nets[ni].wires.size(); ++wi) {
            REQUIRE(r1.nets[ni].wires[wi].pts.size() == r4.nets[ni].wires[wi].pts.size());
            for (std::size_t k = 0; k < r1.nets[ni].wires[wi].pts.size(); ++k) {
                CHECK(r1.nets[ni].wires[wi].pts[k].x == r4.nets[ni].wires[wi].pts[k].x);
                CHECK(r1.nets[ni].wires[wi].pts[k].y == r4.nets[ni].wires[wi].pts[k].y);
            }
        }
    }
}

TEST_CASE("arc-fillets: replaces 90-degree and 45-degree corners with checked tangent arcs", "[smooth][arc_fillets]") {
    BoardSpec s;
    s.w = 20000;
    s.h = 16000;
    s.comps = {{"TP1", "A", 2000, 2000}, {"TP1", "B", 16000, 12000}};
    s.nets.push_back({"SIG", {"A-1", "B-1"}});
    Board b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(b.nets.size());
    const int n = net_index(b, "SIG");
    // 90-degree corner at (8000, 2000) and 45-degree turn at (8000, 8000) -> (12000, 12000) -> (16000, 12000).
    r.nets[static_cast<std::size_t>(n)].wires.push_back(
        wire({{2000, 2000}, {8000, 2000}, {8000, 8000}, {12000, 12000}, {16000, 12000}}));
    const double len_before = length(r.nets[static_cast<std::size_t>(n)].wires[0]);
    REQUIRE(verify_routes(b, r, opts()).empty());

    const ArcFilletStats st = apply_arc_fillets(b, r, opts());
    CHECK(st.nets_considered == 1);
    CHECK(st.nets_filleted == 1);
    CHECK(st.arcs_created == 3);
    CHECK(st.corners_filleted == 3);
    CHECK(st.ses_chords_total >= 6);
    CHECK(st.max_chord_error_um > 0.0);
    CHECK(st.max_chord_error_um <= kArcChordErrorUm + 1e-9);
    CHECK(st.length_after_um < len_before - 100.0);
    CHECK(r.nets[static_cast<std::size_t>(n)].arcs.size() == 3);
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(krtest::copper_connected(b, r, n));

    // Copper audit must count arc lengths and must not flag arc tangent joints as dangling stubs.
    const CopperAudit audit = detail::audit_copper(b, r, opts());
    CHECK(audit.stubs == 0);
    CHECK(audit.track_mm == Catch::Approx(st.length_after_um / 1000.0).margin(1e-3));

    // Specctra .ses output writes chorded polylines and passes Item 244 clearance preservation.
    std::ostringstream ses;
    REQUIRE_NOTHROW(write_ses(ses, b, r, "fillets.ses", "fillets.dsn"));
    CHECK(ses.str().find("(wire (path") != std::string::npos);
    CHECK(check_ses_clearance_preservation(b, r, nullptr).ok);

    // Report JSON is well-formed and includes key counters.
    const std::string j = arc_fillets_report_json(st);
    CHECK(j.find("\"arcs_created\": 3") != std::string::npos);
    CHECK(j.find("\"max_chord_error_um\":") != std::string::npos);
}

TEST_CASE("arc-fillets: respects obstacle clearance, board edge, keepout, hole and verifier arc checks",
          "[smooth][arc_fillets][verify]") {
    BoardSpec s;
    s.w = 18000;
    s.h = 14000;
    s.comps = {
        {"TP1", "A", 2000, 2000},
        {"TP1", "B", 14000, 10000},
        {"TP1", "BLK", 6500, 4500},  // pad near inside of corner (8000, 2000)
    };
    s.nets = {{"SIG", {"A-1", "B-1"}}, {"OTHER", {"BLK-1"}}};
    Board b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(b.nets.size());
    const int n_sig = net_index(b, "SIG");
    const int n_oth = net_index(b, "OTHER");
    r.nets[static_cast<std::size_t>(n_sig)].wires.push_back(wire({{2000, 2000}, {8000, 2000}, {8000, 10000}, {14000, 10000}}));
    REQUIRE(verify_routes(b, r, opts()).empty());

    const ArcFilletStats st = apply_arc_fillets(b, r, opts());
    CHECK(st.arcs_created >= 1);
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(krtest::copper_connected(b, r, n_sig));

    // Verify that verify_routes catches an injected violating arc against static pad, routed wire, and another arc.
    RouteResult bad = r;
    bad.nets[static_cast<std::size_t>(n_sig)].arcs.push_back({0, 250.0, {5500, 4500}, {6500, 4600}, {7500, 4500}});
    CHECK_FALSE(verify_routes(b, bad, opts()).empty());

    // Arc-to-arc clearance violation on two foreign nets.
    RouteResult bad_pair;
    bad_pair.nets.resize(b.nets.size());
    bad_pair.nets[static_cast<std::size_t>(n_sig)].arcs.push_back({0, 250.0, {3000, 9000}, {4000, 10000}, {5000, 9000}});
    bad_pair.nets[static_cast<std::size_t>(n_oth)].arcs.push_back({0, 250.0, {3000, 9100}, {4000, 10100}, {5000, 9100}});
    CHECK_FALSE(verify_routes(b, bad_pair, opts()).empty());

    // Arc outside board outline violation.
    RouteResult bad_edge;
    bad_edge.nets.resize(b.nets.size());
    bad_edge.nets[static_cast<std::size_t>(n_sig)].arcs.push_back({0, 250.0, {2000, 100}, {3000, -100}, {4000, 100}});
    CHECK_FALSE(verify_routes(b, bad_edge, opts()).empty());
}

TEST_CASE("arc-fillets: protects tuned lengths, differential pairs, locked nets and rolls back on verifier failure",
          "[smooth][arc_fillets]") {
    BoardSpec s;
    s.w = 20000;
    s.h = 16000;
    s.comps = {
        {"TP1", "A1", 2000, 2000}, {"TP1", "A2", 12000, 4000},
        {"TP1", "B1", 2000, 6000}, {"TP1", "B2", 12000, 8000},
        {"TP1", "C1", 2000, 10000}, {"TP1", "C2", 12000, 12000},
        {"TP1", "D1", 2000, 14000}, {"TP1", "D2", 12000, 14000},
    };
    s.nets = {
        {"USB_P", {"A1-1", "A2-1"}},
        {"USB_N", {"B1-1", "B2-1"}},
        {"DDR_DQ0", {"C1-1", "C2-1"}},
        {"FREE_SIG", {"D1-1", "D2-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(b.nets.size());
    const int n_p = net_index(b, "USB_P");
    const int n_n = net_index(b, "USB_N");
    const int n_t = net_index(b, "DDR_DQ0");
    const int n_f = net_index(b, "FREE_SIG");
    r.nets[static_cast<std::size_t>(n_p)].wires.push_back(wire({{2000, 2000}, {6000, 2000}, {6000, 4000}, {12000, 4000}}));
    r.nets[static_cast<std::size_t>(n_n)].wires.push_back(wire({{2000, 6000}, {6000, 6000}, {6000, 8000}, {12000, 8000}}));
    r.nets[static_cast<std::size_t>(n_t)].wires.push_back(wire({{2000, 10000}, {6000, 10000}, {6000, 12000}, {12000, 12000}}));
    r.nets[static_cast<std::size_t>(n_f)].wires.push_back(wire({{2000, 14000}, {6000, 14000}, {6000, 13000}, {12000, 13000}, {12000, 14000}}));
    const RouteResult before = r;

    ProtectedIntent intent;
    intent.tuned_net_names.insert("DDR_DQ0");

    // 1. Verifier rejection rolls back FREE_SIG byte for byte.
    {
        RouteResult r_fail = r;
        auto always_fail = [](const Board&, const RouteResult&, const RouterOptions&) -> std::vector<Violation> {
            return {{"synthetic arc verifier rejection", 0, -1, {0, 0}}};
        };
        const ArcFilletStats st = apply_arc_fillets(b, r_fail, opts(), intent, nullptr, always_fail);
        CHECK(st.nets_skipped_protected == 3);
        CHECK(st.nets_rejected_verifier == 1);
        CHECK(st.arcs_created == 0);
        CHECK(r_fail.nets[static_cast<std::size_t>(n_f)].arcs.empty());
        REQUIRE(r_fail.nets[static_cast<std::size_t>(n_f)].wires.size() == before.nets[static_cast<std::size_t>(n_f)].wires.size());
        CHECK(r_fail.nets[static_cast<std::size_t>(n_f)].wires[0].pts.size() ==
              before.nets[static_cast<std::size_t>(n_f)].wires[0].pts.size());
    }

    // 2. Normal run leaves USB_P, USB_N, DDR_DQ0 untouched and fillets FREE_SIG.
    const ArcFilletStats st = apply_arc_fillets(b, r, opts(), intent);
    CHECK(st.nets_skipped_protected == 3);
    CHECK(st.nets_filleted == 1);
    CHECK(st.arcs_created >= 1);
    for (int idx : {n_p, n_n, n_t}) {
        const auto u = static_cast<std::size_t>(idx);
        CHECK(r.nets[u].arcs.empty());
        REQUIRE(r.nets[u].wires.size() == before.nets[u].wires.size());
        CHECK(r.nets[u].wires[0].pts.size() == before.nets[u].wires[0].pts.size());
    }
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(krtest::copper_connected(b, r, n_f));
}

TEST_CASE("arc-fillets: route_board off by default and deterministic across 1t vs 4t", "[smooth][arc_fillets][router]") {
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.comps = {{"TP1", "A", 2000, 2000}, {"TP1", "B", 15000, 7000},
               {"TP1", "X", 8000, 4500}, {"TP1", "Y", 8000, 9500}};
    s.nets = {{"N1", {"A-1", "B-1"}}, {"N2", {"X-1", "Y-1"}}};
    Board b = read_dsn(make_dsn(s));

    // Default off: zero arcs and empty report JSON.
    const RouteResult r_def = route_board(b, opts());
    CHECK(r_def.arc_fillets_report_json.empty());
    for (const auto& nr : r_def.nets) CHECK(nr.arcs.empty());

    // Opt-in on: identical across 1 thread and 4 threads.
    RouterOptions o1 = opts();
    o1.threads = 1;
    o1.arc_fillets = true;
    RouterOptions o4 = o1;
    o4.threads = 4;

    const RouteResult r1 = route_board(b, o1);
    const RouteResult r4 = route_board(b, o4);
    CHECK(verify_routes(b, r1, o1).empty());
    CHECK(verify_routes(b, r4, o4).empty());
    CHECK_FALSE(r1.arc_fillets_report_json.empty());
    CHECK(r1.arc_fillets_report_json == r4.arc_fillets_report_json);

    std::ostringstream ses1, ses4;
    write_ses(ses1, b, r1, "a.ses", "a.dsn");
    write_ses(ses4, b, r4, "a.ses", "a.dsn");
    CHECK(ses1.str() == ses4.str());

    int total_arcs = 0;
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        CHECK(krtest::copper_connected(b, r1, static_cast<int>(ni)));
        total_arcs += static_cast<int>(r1.nets[ni].arcs.size());
        REQUIRE(r1.nets[ni].arcs.size() == r4.nets[ni].arcs.size());
        for (std::size_t ai = 0; ai < r1.nets[ni].arcs.size(); ++ai) {
            CHECK(r1.nets[ni].arcs[ai].start.x == r4.nets[ni].arcs[ai].start.x);
            CHECK(r1.nets[ni].arcs[ai].start.y == r4.nets[ni].arcs[ai].start.y);
            CHECK(r1.nets[ni].arcs[ai].mid.x == r4.nets[ni].arcs[ai].mid.x);
            CHECK(r1.nets[ni].arcs[ai].mid.y == r4.nets[ni].arcs[ai].mid.y);
            CHECK(r1.nets[ni].arcs[ai].end.x == r4.nets[ni].arcs[ai].end.x);
            CHECK(r1.nets[ni].arcs[ai].end.y == r4.nets[ni].arcs[ai].end.y);
        }
    }
    CHECK(total_arcs >= 1);
}

TEST_CASE("arc-fillets: vias, fixed copper, keepouts, policy rules, multi-arc and verifier edge cases",
          "[smooth][arc_fillets][verify]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.comps = {
        {"TP1", "A1", 2000, 2000}, {"TP1", "A2", 18000, 10000},
        {"TP1", "B1", 2000, 14000}, {"TP1", "B2", 18000, 14000},
        {"TP1", "C1", 20000, 2000}, {"TP1", "C2", 20000, 16000},
    };
    s.nets = {
        {"SIG1", {"A1-1", "A2-1"}},
        {"SIG2", {"B1-1", "B2-1"}},
        {"QUIET", {"C1-1", "C2-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    const int n1 = net_index(b, "SIG1");
    const int n2 = net_index(b, "SIG2");
    const int nq = net_index(b, "QUIET");

    // Place keepouts and fixed via close to corners so sidx queries exercise every obstacle kind.
    b.fixed_wires.push_back({n1, 0, 250.0, {{2000, 2000}, {3000, 2000}}, false});
    b.fixed_vias.push_back({n2, 0, {9600, 3200}});
    {
        Keepout kw;
        kw.kind = Keepout::Kind::Wire;
        kw.layer = 0;
        kw.shape = Shape::rect(9400, 6200, 10200, 7000);
        kw.clearance = 200.0;
        kw.name = "kw";
        b.keepouts.push_back(std::move(kw));

        Keepout kv;
        kv.kind = Keepout::Kind::Via;
        kv.layer = 0;
        kv.shape = Shape::rect(7200, 2400, 7800, 3000);
        kv.clearance = 200.0;
        kv.name = "kv";
        b.keepouts.push_back(std::move(kv));

        Keepout kra;
        kra.kind = Keepout::Kind::All;
        kra.layer = 0;
        kra.shape = Shape::rect(6200, 9200, 6800, 9800);
        kra.clearance = 200.0;
        kra.source = Keepout::Source::RuleArea;
        kra.name = "kra";
        b.keepouts.push_back(std::move(kra));

        Keepout km;
        km.kind = Keepout::Kind::Mask;
        km.layer = 0;
        km.shape = Shape::rect(6800, 12200, 7400, 12800);
        km.clearance = 150.0;
        km.allowed_net = n2;
        km.name = "km";
        b.keepouts.push_back(std::move(km));
    }

    RouteResult r;
    r.nets.resize(b.nets.size());
    // SIG1: corner near bottom board edge (y=700) + corners near ViaKeepout, WireKeepout, and fixed via.
    r.nets[static_cast<std::size_t>(n1)].wires.push_back(
        wire({{2000, 2000}, {4500, 2000}, {4500, 700}, {8000, 700}, {8000, 8000}}));
    r.nets[static_cast<std::size_t>(n1)].wires.push_back(wire({{8000, 8000}, {12000, 10000}, {18000, 10000}}));
    r.nets[static_cast<std::size_t>(n1)].vias.push_back({0, {15000, 10000}});
    // SIG2: corner above SIG1 so both nets get arcs and check arc-vs-arc + via drill + MaskKeepout.
    r.nets[static_cast<std::size_t>(n2)].wires.push_back(
        wire({{2000, 14000}, {6000, 14000}, {6000, 11500}, {14000, 11500}, {14000, 14000}, {18000, 14000}}));
    r.nets[static_cast<std::size_t>(n2)].vias.push_back({0, {14000, 14000}});
    // QUIET: protected net.
    r.nets[static_cast<std::size_t>(nq)].wires.push_back(wire({{20000, 2000}, {22000, 2000}, {22000, 16000}, {20000, 16000}}));

    RouterOptions o = opts();
    o.edge_pad_windows = true;
    o.protected_nets = {"QUIET"};
    o.keep_away_rules.push_back({"ka_hard", {KeepAwaySelector::Kind::Net, "SIG1"}, {KeepAwaySelector::Kind::Net, "SIG2"}, 400.0, 0.0, 0.0});
    o.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, "SIG1", {"F.Cu", "B.Cu"}});
    o.no_neckdown_classes.push_back("Default");
    REQUIRE(verify_routes(b, r, o).empty());

    const ArcFilletStats st = apply_arc_fillets(b, r, o);
    CHECK(st.nets_filleted == 2);
    CHECK(st.nets_skipped_protected == 1);
    CHECK(st.arcs_created >= 4);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(krtest::copper_connected(b, r, n1, true));
    CHECK(krtest::copper_connected(b, r, n2, true));

    // Re-running apply_arc_fillets when arcs already exist covers existing-arc indexing & bbox paths.
    const ArcFilletStats st2 = apply_arc_fillets(b, r, o);
    CHECK(st2.arcs_created == 0);
    CHECK(verify_routes(b, r, o).empty());

    // Direct verifier checks on arcs: forbidden layer, neckdown forbidden, strict size floor,
    // routed via hole clearance, keepout violation, mask aperture claim, and arc-vs-wire violation.
    {
        RouteResult bad;
        bad.nets.resize(b.nets.size());
        bad.used_fab_floor_escalation = true;
        // Thin arc on B.Cu while SIG1 restricted to F.Cu only -> forbidden layer + neckdown + strict size.
        bad.nets[static_cast<std::size_t>(n1)].arcs.push_back({1, 100.0, {4000, 4000}, {4500, 4500}, {5000, 4000}});
        // Arc passing right over fixed via drill of SIG2 at (9600, 3200), keepout at (9800, 6600), and mask at (7100, 12500).
        bad.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {9100, 3200}, {9600, 3300}, {10100, 3200}});
        bad.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {9200, 6600}, {9800, 6700}, {10400, 6600}});
        bad.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {6600, 12500}, {7100, 12600}, {7600, 12500}});
        // Arc near routed wire & routed via of SIG2 + close arc-vs-arc under keep_away_rules.
        bad.nets[static_cast<std::size_t>(n2)].wires.push_back(wire({{4000, 9000}, {8000, 9000}}));
        bad.nets[static_cast<std::size_t>(n2)].vias.push_back({0, {8000, 9000}});
        bad.nets[static_cast<std::size_t>(n2)].arcs.push_back({0, 250.0, {12000, 13000}, {13000, 13400}, {14000, 13000}});
        bad.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {12000, 13200}, {13000, 13600}, {14000, 13200}});
        bad.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {5000, 9100}, {6000, 9200}, {7000, 9100}});
        bad.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {7600, 9000}, {8000, 9100}, {8400, 9000}});
        RouterOptions vo = o;
        vo.net_layer_restrictions = {{NetLayerRestriction::Target::Net, "SIG1", {"F.Cu"}}};
        const auto viols = verify_routes(b, bad, vo);
        CHECK(viols.size() >= 6);

        // Strict-sizes floor without no_neckdown_classes.
        vo.no_neckdown_classes.clear();
        const auto viols_strict = verify_routes(b, bad, vo);
        CHECK(viols_strict.size() >= 6);
    }

    // Contested claimable mask aperture touched by a routed arc.
    {
        Board bm = b;
        Keepout kc;
        kc.kind = Keepout::Kind::Mask;
        kc.layer = 0;
        kc.shape = Shape::circle({12000, 4000}, 300.0);
        kc.clearance = 100.0;
        kc.claimable = true;
        kc.name = "claim1";
        bm.keepouts.push_back(std::move(kc));
        RouteResult rm;
        rm.nets.resize(bm.nets.size());
        rm.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {11500, 4000}, {12000, 4100}, {12500, 4000}});
        rm.nets[static_cast<std::size_t>(n2)].wires.push_back(wire({{11500, 3900}, {12500, 3900}}));
        const auto mv = verify_routes(bm, rm, opts());
        CHECK_FALSE(mv.empty());
    }

    // Two touching arcs in route_tidy_connectivity_preserved and copper_connected.
    {
        RouteResult before_c, after_c;
        before_c.nets.resize(b.nets.size());
        after_c.nets.resize(b.nets.size());
        before_c.nets[static_cast<std::size_t>(n1)].wires.push_back(wire({{2000, 2000}, {10000, 2000}, {10000, 10000}, {18000, 10000}}));
        after_c.nets[static_cast<std::size_t>(n1)].wires.push_back(wire({{2000, 2000}, {6000, 2000}}));
        after_c.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {6000, 2000}, {8500, 3500}, {10000, 6000}});
        after_c.nets[static_cast<std::size_t>(n1)].arcs.push_back({0, 250.0, {10000, 6000}, {12000, 9000}, {15000, 10000}});
        after_c.nets[static_cast<std::size_t>(n1)].wires.push_back(wire({{15000, 10000}, {18000, 10000}}));
        CHECK(route_tidy_connectivity_preserved(b, before_c, after_c, n1));
        CHECK(krtest::copper_connected(b, after_c, n1));
    }

    // Acute hairpin corner and too-short legs rejected cleanly without crashing.
    {
        RouteResult r_deg;
        r_deg.nets.resize(b.nets.size());
        r_deg.nets[static_cast<std::size_t>(n2)].wires.push_back(
            wire({{2000, 14000}, {6000, 14000}, {2100, 14100}, {2110, 14110}, {18000, 14000}}));
        const ArcFilletStats st_deg = apply_arc_fillets(b, r_deg, opts());
        CHECK(st_deg.corners_rejected >= 1);
    }

    // Obstacle inside corner triangle, self-close loop, and DRU arc check.
    {
        Board b2 = b;
        b2.fixed_vias.push_back({n2, 0, {7600, 2400}});
        RouteResult r2;
        r2.nets.resize(b2.nets.size());
        // Narrow U-loop where filleting would come near non-adjacent segment of the same wire.
        r2.nets[static_cast<std::size_t>(n1)].wires.push_back(
            wire({{2000, 2000}, {8000, 2000}, {8000, 2600}, {3000, 2600}, {3000, 10000}, {18000, 10000}}));
        // Add a custom DRU rule restricting track width on F.Cu to >= 300 um for SIG2.
        KiCadPcb kpcb;
        KiCadLayer l0;
        l0.id = 0;
        l0.canonical_name = "F.Cu";
        l0.is_copper = true;
        l0.copper_order = 0;
        kpcb.layers.push_back(l0);
        kpcb.nets.push_back({1, "SIG2"});
        KiCadDesignRules kdr;
        KiCadDruRule dr;
        dr.name = "wide_sig2";
        dr.condition = "A.NetName == 'SIG2'";
        KiCadDruConstraint dc;
        dc.kind = "track_width";
        dc.min_um = 300.0;
        dr.constraints.push_back(dc);
        kdr.custom_rules.push_back(dr);
        DruRuleEngine eng = DruRuleEngine::compile(kpcb, kdr);
        RouterOptions od = opts();
        od.dru_engine = &eng;

        r2.nets[static_cast<std::size_t>(n2)].wires.push_back(
            wire({{2000, 14000}, {8000, 14000}, {8000, 16000}, {18000, 16000}}));
        const ArcFilletStats sd = apply_arc_fillets(b2, r2, od);
        CHECK(sd.corners_rejected >= 1);
        CHECK(r2.nets[static_cast<std::size_t>(n2)].arcs.empty());

        // Verify DRU engine rejects an undersized arc directly in verify_routes too.
        RouteResult bad_dru;
        bad_dru.nets.resize(b2.nets.size());
        bad_dru.nets[static_cast<std::size_t>(n2)].arcs.push_back({0, 250.0, {4000, 14000}, {5000, 14500}, {6000, 14000}});
        CHECK_FALSE(verify_routes(b2, bad_dru, od).empty());
    }
}

TEST_CASE("apply_arc_fillets checks drilled pads, rule areas, neighbor arcs, and large kicad edit spans",
          "[smooth][arc_fillets]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.comps = {
        {"TP1", "A1", 2000, 2000}, {"TP1", "A2", 18000, 4000},
        {"TP1", "B1", 2000, 14000}, {"TP1", "B2", 18000, 14000},
    };
    s.nets = {
        {"SIG1", {"A1-1", "A2-1"}},
        {"SIG2", {"B1-1", "B2-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    const int n1 = net_index(b, "SIG1");
    const int n2 = net_index(b, "SIG2");
    if (!b.vias.empty()) b.vias[0].drill = 400.0;

    // Place a drilled fixed via of SIG2 right next to SIG1's corner at (6000, 2000),
    // plus a rule-area WireKeepout near (10000, 6000).
    b.fixed_vias.push_back({n2, 0, {6900, 2900}});
    Keepout ra;
    ra.kind = Keepout::Kind::Wire;
    ra.layer = 0;
    ra.shape = Shape::circle({10900, 5400}, 350.0);
    ra.clearance = 350.0;
    ra.source = Keepout::Source::RuleArea;
    ra.name = "ra_wire";
    b.keepouts.push_back(ra);

    RouteResult r;
    r.nets.resize(b.nets.size());
    // SIG1 stays in y <= 6000 with corners near the drilled fixed via, rule area, and SIG2's routed via & arc.
    r.nets[static_cast<std::size_t>(n1)].wires.push_back(
        wire({{2000, 2000}, {6000, 2000}, {6000, 6000}, {10000, 6000}, {10000, 4000}, {18000, 4000}}));
    // SIG2 already has a routed via and a routed arc right next to SIG1's middle corners.
    r.nets[static_cast<std::size_t>(n2)].wires.push_back(
        wire({{2000, 14000}, {5200, 14000}, {5200, 7200}, {18000, 7200}, {18000, 14000}}));
    r.nets[static_cast<std::size_t>(n2)].vias.push_back({0, {5200, 7200}});
    r.nets[static_cast<std::size_t>(n2)].arcs.push_back({0, 250.0, {8800, 7200}, {9300, 6900}, {9800, 7200}});

    RouterOptions o = opts();
    o.hole_clearance_um = 450.0;
    REQUIRE(verify_routes(b, r, o).empty());
    const ArcFilletStats st = apply_arc_fillets(b, r, o);
    CHECK(st.corners_considered >= 3);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(krtest::copper_connected(b, r, n1, true));

    // Exercise the large-span (>1024 cells) and >64-cell spatial bucket paths in
    // check_kicad_edit_clearance_preservation.
    KiCadPcb pcb;
    pcb.nets.push_back({1, "SIG1"});
    pcb.nets.push_back({2, "SIG2"});
    KiCadEditSet edits;
    KiCadSegment huge_diag;
    huge_diag.layer = "F.Cu";
    huge_diag.net_name = "SIG1";
    huge_diag.width_um = 250.0;
    huge_diag.start_um = {0.0, 0.0};
    huge_diag.end_um = {150000.0, 150000.0};
    edits.add_segments.push_back(huge_diag);

    KiCadSegment long_horiz;
    long_horiz.layer = "F.Cu";
    long_horiz.net_name = "SIG2";
    long_horiz.width_um = 250.0;
    long_horiz.start_um = {0.0, 10000.0};
    long_horiz.end_um = {140000.0, 10000.0};
    edits.add_segments.push_back(long_horiz);

    KiCadArc small_arc;
    small_arc.layer = "F.Cu";
    small_arc.net_name = "SIG1";
    small_arc.width_um = 250.0;
    small_arc.start_um = {20000.0, 5000.0};
    small_arc.mid_um = {21000.0, 5500.0};
    small_arc.end_um = {22000.0, 5000.0};
    edits.add_arcs.push_back(small_arc);

    const auto chk = check_kicad_edit_clearance_preservation(pcb, edits, 150.0);
    CHECK(chk.ok);
}

TEST_CASE("tangent reports keep JSON decimals and do not write negative zero", "[smooth][tangent_paths]") {
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
        std::string do_grouping() const override { return "\3"; }
    };
    struct LocaleGuard {
        std::locale saved = std::locale::global(std::locale(std::locale::classic(), new Comma));
        ~LocaleGuard() { std::locale::global(saved); }
    } guard;
    ArcFilletStats arcs;
    TautCorridorStats taut;
    arcs.length_before_um = taut.length_before_um = 1234.5;
    arcs.length_after_um = taut.length_after_um = 1234.4999;
    for (const auto& report : {arc_fillets_report_json(arcs), taut_corridor_report_json(taut)}) {
        CHECK(report.find("\"length_before_um\": 1234.500") != std::string::npos);
        CHECK(report.find("\"length_delta_um\": 0.000") != std::string::npos);
    }
    taut.length_after_um = taut.length_before_um;
    CHECK(taut_corridor_report_json(taut).find("\"length_reduction_pct\": 0.000") != std::string::npos);
}

TEST_CASE("complete tangents pass two offset pads in order",
          "[smooth][tangent_paths]") {
    BoardSpec s = spec();
    s.comps.push_back({"TP1", "X", 5300, 4600});
    s.comps.push_back({"TP1", "Y", 8700, 5400});
    s.nets.push_back({"X", {"X-1"}});
    s.nets.push_back({"Y", {"Y-1"}});
    Fixture f(s);
    auto& nr = f.r.nets[f.n];
    nr.connections = nr.connections_routed = 1;
    nr.wires.push_back(wire({{2000, 5000}, {4400, 6200}, {5650, 6200},
                             {8350, 3800}, {9600, 3800}, {12000, 5000}}));
    REQUIRE(verify_routes(f.b, f.r, opts()).empty());
    RouterOptions o = opts();
    o.tangent_paths = true;
    SECTION("common internal tangent") {
        RouteResult reference = f.r;
        const auto fillet = apply_arc_fillets(f.b, reference, opts());
        const auto stats = apply_arc_fillets(f.b, f.r, o);
        REQUIRE(stats.tangent_paths == 1);
        CHECK(stats.arcs_created == 2);
        CHECK(stats.corners_filleted == 0);
        CHECK(arc_fillets_report_json(stats).find("\"tangent_paths\": 1") != std::string::npos);
        CHECK(stats.length_after_um < fillet.length_after_um);
        REQUIRE(nr.arcs.size() == 2);
        REQUIRE(nr.wires.size() == 3);
        CHECK(nr.arcs[0].mid.y > 5700.0);
        CHECK(nr.arcs[1].mid.y < 4300.0);
        CHECK(nr.wires.front().pts.front().x == 2000.0);
        CHECK(nr.wires.back().pts.back().x == 12000.0);
        CHECK(norm(nr.arcs[0].end - nr.wires[1].pts.front()) == 0.0);
        CHECK(norm(nr.arcs[1].start - nr.wires[1].pts.back()) == 0.0);
        CHECK(stats.max_chord_error_um <= kArcChordErrorUm);
        CHECK(verify_routes(f.b, f.r, o).empty());
        CHECK(krtest::copper_connected(f.b, f.r, f.n));
        CHECK(check_ses_clearance_preservation(f.b, f.r).ok);
    }
    SECTION("a via fixes the endpoint and the next layer") {
        nr.wires.front().pts.back() = {10800, 5000};
        nr.vias.push_back({0, {10800, 5000}});
        nr.wires.push_back(wire({{10800, 5000}, {12000, 5000}}, 250, 1));
        REQUIRE(verify_routes(f.b, f.r, o).empty());
        REQUIRE(apply_arc_fillets(f.b, f.r, o).tangent_paths == 1);
        REQUIRE(nr.vias.size() == 1);
        CHECK(nr.vias.front().padstack == 0);
        CHECK(norm(nr.vias.front().pos - Vec2{10800, 5000}) == 0.0);
        REQUIRE(nr.wires.size() == 4);
        CHECK(nr.wires[2].layer == 0);
        CHECK(nr.wires[3].layer == 1);
        CHECK(norm(nr.wires[2].pts.back() - nr.vias.front().pos) == 0.0);
        CHECK(norm(nr.wires[3].pts.front() - nr.vias.front().pos) == 0.0);
        CHECK(verify_routes(f.b, f.r, o).empty());
        CHECK(krtest::copper_connected(f.b, f.r, f.n));
    }
    SECTION("a via that rounds away from the track must prevent the edit") {
        // The track and via overlap by 0.02 um. The session rounds the via to 10825 um,
        // where the two caps just touch. KiCad requires a positive overlap.
        nr.wires.front().pts.back() = {10400, 5000};
        nr.vias.push_back({0, {10824.98, 5000}});
        nr.wires.push_back(wire({{10824.98, 5000}, {12000, 5000}}, 250, 1));
        REQUIRE(verify_routes(f.b, f.r, o).empty());
        REQUIRE(krtest::copper_connected(f.b, f.r, f.n));
        const auto stats = apply_arc_fillets(f.b, f.r, o);
        CHECK(stats.nets_rejected_connectivity == 1);
        CHECK(stats.tangent_paths == 0);
        CHECK(nr.arcs.empty());
        CHECK(verify_routes(f.b, f.r, o).empty());
        CHECK(krtest::copper_connected(f.b, f.r, f.n));
    }
    SECTION("protected net") {
        o.protected_nets.push_back("N");
        std::ostringstream before, after;
        write_ses(before, f.b, f.r, "protected.ses", "protected.dsn");
        CHECK(taut_corridor_shorten(f.b, f.r, o).nets_skipped_protected == 1);
        CHECK(apply_arc_fillets(f.b, f.r, o).nets_skipped_protected == 1);
        write_ses(after, f.b, f.r, "protected.ses", "protected.dsn");
        CHECK(before.str() == after.str());
        CHECK(nr.arcs.empty());
        CHECK(verify_routes(f.b, f.r, o).empty());
        CHECK(krtest::copper_connected(f.b, f.r, f.n));
    }
    SECTION("incomplete net") {
        nr.connections_routed = 0;
        CHECK(apply_arc_fillets(f.b, f.r, o).tangent_paths == 0);
    }
    SECTION("rejection restores the original wires") {
        auto fail = [](const Board&, const RouteResult&, const RouterOptions&) {
            return std::vector<Violation>(1);
        };
        const auto stats = apply_arc_fillets(f.b, f.r, o, {}, nullptr, fail);
        CHECK(stats.tangent_paths == 0);
        CHECK(stats.nets_rejected_verifier == 1);
        CHECK(nr.arcs.empty());
        REQUIRE(nr.wires.size() == 1);
        CHECK(nr.wires[0].pts.size() == 6);
    }
}

TEST_CASE("the taut pass keeps a contact inside a polygonal pad", "[smooth][tangent_paths][taut]") {
    BoardSpec s = spec({"D-1"});
    s.comps.push_back({"SMD1", "D", 7000, 5620});
    Fixture f(s);
    auto& nr = f.r.nets[f.n];
    nr.connections = nr.connections_routed = 2;
    // The straight shortcut overlaps the DSN polygon by just 5 um. The actual
    // copper can end inside this approximation by the pad safety margin.
    nr.wires.push_back(wire({{2000, 5000}, {7000, 5620}, {12000, 5000}}));
    auto o = opts();
    o.tangent_paths = true;
    REQUIRE(verify_routes(f.b, f.r, o).empty());
    taut_corridor_shorten(f.b, f.r, o);
    REQUIRE(nr.wires.size() == 1);
    CHECK(dist_to(nr.wires.front(), {7000, 5120}) <= 125.0 - o.clearance_margin_um);
    CHECK(verify_routes(f.b, f.r, o).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
}

TEST_CASE("a fillet keeps a straight leg on a polygonal pad", "[smooth][tangent_paths][arc_fillets]") {
    BoardSpec s = spec({"D-1"});
    s.comps.push_back({"SMD1", "D", 7000, 8002});
    Fixture f(s);
    auto& nr = f.r.nets[f.n];
    nr.connections = nr.connections_routed = 2;
    // The largest fillet leaves just 5 um of overlap. At 70% the arc overlaps
    // by 40 um but neither straight leg touches the pad.
    nr.wires.push_back(wire({{2000, 5000}, {7000, 7500}, {12000, 5000}}));
    auto o = opts();
    o.tangent_paths = true;
    REQUIRE(verify_routes(f.b, f.r, o).empty());
    REQUIRE(apply_arc_fillets(f.b, f.r, o).corners_filleted == 1);
    REQUIRE(nr.arcs.size() == 1);
    CHECK(nr.arcs.front().start.y >= 7502.0 - 125.0 + o.clearance_margin_um);
    CHECK(verify_routes(f.b, f.r, o).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
}

TEST_CASE("a shallow tangent must not reverse direction after nanometre rounding", "[smooth][tangent_paths]") {
    BoardSpec s = spec();
    s.comps.push_back({"TP1", "X", 3000, 3865.35});
    s.nets.push_back({"X", {"X-1"}});
    Fixture f(s);
    auto& nr = f.r.nets[f.n];
    nr.connections = nr.connections_routed = 1;
    // The tangent should turn clockwise. Rounding gives y = 5000.952, 5000.952,
    // 5000.953 um at the start, middle and end, which turns the other way.
    nr.wires.push_back(wire({{2000, 5000}, {3000, 5400}, {12000, 5000}}, 250.0012));
    auto o = opts();
    o.tangent_paths = true;
    REQUIRE(verify_routes(f.b, f.r, o).empty());
    CHECK(apply_arc_fillets(f.b, f.r, o).tangent_paths == 0);
    CHECK(verify_routes(f.b, f.r, o).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
}

TEST_CASE("an exact arc clears a round pad but its session chords cut the boundary", "[smooth][tangent_paths]") {
    BoardSpec s = spec();
    s.comps.push_back({"TP1", "X", 7000, 5000});
    s.nets.push_back({"X", {"X-1"}});
    Fixture f(s);
    // 800 um pad radius, 125 um half width and 200 um clearance. The arc has 0.1 um to spare.
    f.r.nets[f.n].arcs.push_back({0, 250, {5874.9, 5000}, {7000, 6125.1}, {8125.1, 5000}});
    RouterOptions o = opts();
    o.clearance_margin_um = 0;
    REQUIRE(verify_routes(f.b, f.r, o).empty());
    CHECK_FALSE(check_ses_clearance_preservation(f.b, f.r).ok);
}

TEST_CASE("the tangent follows the old side through a narrow gap", "[smooth][tangent_paths]") {
    BoardSpec s = spec();
    s.comps.push_back({"TP1", "X", 7000, 5000});
    s.comps.push_back({"TP1", "Y", 7000, 7280});
    s.nets.push_back({"X", {"X-1"}});
    s.nets.push_back({"Y", {"Y-1"}});
    Fixture f(s);
    // The two pad boundaries leave 10 um of space after the clearance and safety margins.
    auto& nr = f.r.nets[f.n];
    nr.connections = nr.connections_routed = 1;
    nr.wires.push_back(wire({{2000, 5000}, {5900, 6140}, {8100, 6140}, {12000, 5000}}));
    REQUIRE(verify_routes(f.b, f.r, opts()).empty());
    auto o = opts();
    o.tangent_paths = true;
    const auto st = apply_arc_fillets(f.b, f.r, o);
    REQUIRE(st.tangent_paths == 1);
    REQUIRE(nr.arcs.size() == 1);
    CHECK(nr.arcs.front().mid.y > 6135.0);
    CHECK(nr.arcs.front().mid.y < 6145.0);
    CHECK(verify_routes(f.b, f.r, o).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
    CHECK(check_ses_clearance_preservation(f.b, f.r).ok);
}

TEST_CASE("keep the shorter polygon when the session allowance makes the arc longer", "[smooth][tangent_paths]") {
    BoardSpec s = spec();
    s.comps.push_back({"TP1", "X", 7000, 5000});
    s.nets.push_back({"X", {"X-1"}});
    Fixture f(s);
    // The sides touch a circle 0.2 um outside the required radius. The extra length of
    // 16 circumscribed sides is less than the cost of the chord allowance on a larger circle.
    const double radius = 1135.2;
    const double angle = std::asin(radius / 5000.0);
    const double half_step = angle / 16.0;
    const double outer = radius / std::cos(half_step);
    std::vector<Vec2> pts{{2000, 5000}};
    for (int i = 0; i < 16; ++i) {
        const double a = (2 * i + 1) * half_step - angle;
        pts.push_back({7000 + outer * std::sin(a), 5000 + outer * std::cos(a)});
    }
    pts.push_back({12000, 5000});
    auto& nr = f.r.nets[f.n];
    nr.connections = nr.connections_routed = 1;
    nr.wires.push_back(wire(pts));
    REQUIRE(verify_routes(f.b, f.r, opts()).empty());
    RouteResult control = f.r;
    apply_arc_fillets(f.b, control, opts());
    auto o = opts();
    o.tangent_paths = true;
    CHECK(apply_arc_fillets(f.b, f.r, o).tangent_paths == 0);
    std::ostringstream ref, actual;
    write_ses(ref, f.b, control, "same.ses", "same.dsn");
    write_ses(actual, f.b, f.r, "same.ses", "same.dsn");
    CHECK(actual.str() == ref.str());
    CHECK(verify_routes(f.b, f.r, o).empty());
    CHECK(krtest::copper_connected(f.b, f.r, f.n));
}
