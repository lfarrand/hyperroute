// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "obstacles.hpp"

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
