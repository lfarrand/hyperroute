// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/escape_site_density.hpp"

#include <catch2/catch_test_macros.hpp>

#include <iostream>
#include <stdexcept>

#include "route_checks.hpp"

namespace {
using namespace kr;

RouterOptions settings() {
    RouterOptions opt;
    opt.edge_clearance_um = 100;
    opt.hole_clearance_um = 100;
    opt.grid_um = 100;
    opt.threads = 1;
    return opt;
}

Board rectangle(double width, double height) {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {width, 0}, {width, height}, {0, height}}};
    b.default_width = 120;
    b.default_clearance = 100;
    b.vias.push_back({"V", 400, 200, 0, 1});
    return b;
}

int net(Board& b) {
    const int i = static_cast<int>(b.nets.size());
    auto& n = b.nets.emplace_back();
    n.name = std::string("N") + std::to_string(i);
    n.width = b.default_width;
    n.clearance = b.default_clearance;
    n.via = 0;
    return i;
}

int pad(Board& b, std::string ref, int ni, Vec2 p, int layer) {
    const int i = static_cast<int>(b.pads.size());
    b.pads.push_back({std::move(ref), std::to_string(i), ni, p, {{layer, Shape::circle(p, 140)}}});
    if (ni >= 0) b.nets[ni].pads.push_back(i);
    return i;
}

EscapeGrid one_site(Board& b) {
    const int i = pad(b, "U1", net(b), {350, 1000}, 0);
    return {2000, 1, {{i, 0, 1, 900, 0}}, {}};
}

void parity(const EscapeSiteDensity& density, const EscapeGrid& grid) {
    const EscapeSiteDensity full(density.board(), grid, settings());
    REQUIRE(density.tiles() == full.tiles());
    REQUIRE(density.shortage() == full.shortage());
}

TEST_CASE("Two pads must share one site even when the tile has free tracks", "[escape-density]") {
    auto b = rectangle(2000, 2000);
    auto g = one_site(b);
    const int p = pad(b, "U2", net(b), {1650, 1000}, 0);
    g.demands.push_back({p, 0, 1, 900, 0});
    EscapeSiteDensity density(b, g, settings());
    REQUIRE(density.tiles()[0].distinct_sites == 1);
    REQUIRE(density.tiles()[0].blocked_pads == std::vector<int>{p});
    REQUIRE(density.shortage() == EscapeShortage{0, 1, 1});
    g.demands[0].track_cells = g.demands[1].track_cells = 1;
    REQUIRE(EscapeSiteDensity(b, g, settings()).shortage() == EscapeShortage{1, 3, 2});
    b.pads[p].copper.push_back({1, Shape::circle(b.pads[p].pos, 140)});
    g.demands[0].track_cells = g.demands[1].track_cells = 0;
    REQUIRE(EscapeSiteDensity(b, g, settings()).shortage() == EscapeShortage{});
}

TEST_CASE("A pad with two choices can release a site for a second pad", "[escape-density]") {
    auto b = rectangle(4000, 2000);
    const int a = pad(b, "U1", net(b), {2000, 1000}, 0);
    const int c = pad(b, "U2", net(b), {400, 1000}, 0);
    EscapeGrid g{2000, 2, {{a, 0, 1, 1100}, {c, 0, 1, 700}}, {}};
    EscapeSiteDensity density(b, g, settings());
    REQUIRE(density.tiles()[0].distinct_sites == 2);
    REQUIRE(density.tiles()[0].blocked_pads.empty());
    // The first pad cannot reach either site.
    g.demands[0].reach = 999;
    REQUIRE(EscapeSiteDensity(b, g, settings()).shortage().distinct_sites == 1);
}

TEST_CASE("Check all layers of the selected via and the drill pair", "[escape-density]") {
    auto b = rectangle(2000, 2000);
    auto g = one_site(b);
    b.layers = {{"F.Cu"}, {"In1.Cu"}, {"In2.Cu"}, {"B.Cu"}};
    b.vias[0].bot = 3;
    auto opt = settings();
    auto& ko = b.keepouts.emplace_back();
    ko.kind = Keepout::Kind::Via;
    ko.source = Keepout::Source::RuleArea;
    ko.layer = 2;
    ko.shape = Shape::circle({1000, 1000}, 90);
    auto sites = [&] { return EscapeSiteDensity(b, g, opt).tiles()[0].distinct_sites; };
    REQUIRE(sites() == 0);
    auto& v = b.vias[0];
    v.kind = ViaKind::Blind;
    v.layer_from = 0;
    v.layer_to = 1;
    REQUIRE(sites() == 0);
    opt.allow_partial_vias = true;
    REQUIRE(sites() == 1);
    ko.layer = 1;
    REQUIRE(sites() == 0);
    ko.layer = 2;
    g.demands[0].target = 3;
    REQUIRE(sites() == 0);
    g.demands[0].target = 1;
    b.via_span_rules.enforce_drill_pairs = true;
    REQUIRE(sites() == 0);
    auto& pair = b.via_span_rules.drill_pairs.emplace_back();
    pair.kind = v.kind;
    pair.layer_from = 0;
    pair.layer_to = 1;
    REQUIRE(sites() == 1);
    pair.min_drill_um = 250;
    REQUIRE(sites() == 0);
    b.via_span_rules = {};
    v.kind = ViaKind::Micro;
    REQUIRE(sites() == 1);
    v.kind = ViaKind::Buried;
    REQUIRE(sites() == 0);
    b.nets[0].via = -1;
    REQUIRE(sites() == 0);
    v.kind = ViaKind::Blind;
    REQUIRE(sites() == 1);
    v.backdrill_from = 0;
    v.backdrill_to = 1;
    REQUIRE(sites() == 0);
}

TEST_CASE("Free copper and via sites use different rules", "[escape-density]") {
    auto b = rectangle(2000, 2000);
    auto g = one_site(b);
    auto snapshot = [&] { return EscapeSiteDensity(b, g, settings()).tiles().front(); };
    auto& area = b.keepouts.emplace_back();
    area.layer = 1;
    area.source = Keepout::Source::RuleArea;
    area.shape = Shape::rect(950, 950, 1050, 1050);
    area.kind = Keepout::Kind::Wire;
    REQUIRE(snapshot().layers[0].free_cells == 1);
    REQUIRE(snapshot().layers[1].free_cells == 0);
    REQUIRE(snapshot().distinct_sites == 1);
    area.kind = Keepout::Kind::Via;
    REQUIRE(snapshot().layers[1].free_cells == 1);
    REQUIRE(snapshot().distinct_sites == 0);
    b.keepouts.clear();
    b.cutouts.push_back(Shape::circle({1000, 1000}, 100));
    REQUIRE(snapshot().layers[0].free_cells == 0);
    REQUIRE(snapshot().distinct_sites == 0);
    b.cutouts.clear();
    pad(b, "J1", -1, {1000, 1000}, 1);
    REQUIRE(snapshot().layers[0].free_cells == 1);
    REQUIRE(snapshot().layers[1].free_cells == 0);
    REQUIRE(snapshot().distinct_sites == 0);
}

TEST_CASE("A via in a pad needs explicit permission and a valid cap", "[escape-density]") {
    auto b = rectangle(2000, 2000);
    const int i = pad(b, "U1", net(b), {1000, 1000}, 0);
    EscapeGrid g{2000, 1, {{i, 0, 1, 900, 0}}, {}};
    auto sites = [&] { return EscapeSiteDensity(b, g, settings()).tiles()[0].distinct_sites; };
    REQUIRE(sites() == 0);
    b.via_span_rules.via_in_pad.allowed_pads = {"U1-0"};
    REQUIRE(sites() == 0);
    b.vias[0].plugged_or_capped = true;
    REQUIRE(sites() == 1);
    b.forbid_via_in_pad = true;
    REQUIRE(sites() == 0);
    b.forbid_via_in_pad = false;
    b.planes.push_back({0, 1, b.boundaries[0], {{{900, 900}, {1100, 900}, {1100, 1100}, {900, 1100}}}});
    REQUIRE(sites() == 0);
    b.planes[0].windows.clear();
    REQUIRE(sites() == 1);
    g.demands[0].source = 1;
    b.pads[0].copper[0].layer = 1;
    REQUIRE(EscapeSiteDensity(b, g, settings()).tiles()[0].layers[1].pads_that_need_vias == 0);
}

TEST_CASE("Reject a move that breaks a decoupling or termination limit", "[escape-density]") {
    auto b = rectangle(6000, 2000);
    auto g = one_site(b);
    pad(b, "C1", -1, {1000, 1000}, 0);
    pad(b, "R1", -1, {2500, 1000}, 0);
    g.limits = {{1, 0, 750}, {2, 0, 2250}};
    EscapeSiteDensity density(b, g, settings());
    REQUIRE_FALSE(density.move("C1", {101, 0}));
    REQUIRE_FALSE(density.move("R1", {101, 0}));
    REQUIRE_FALSE(density.move("U1", {-101, 0}));
    REQUIRE_FALSE(density.move("C1", {-1200, 0}));
    REQUIRE_FALSE(density.move("X", {0, 0}));
    REQUIRE(density.move("C1", {0, 0}));
    REQUIRE(density.updated_tiles() == 0);
    REQUIRE(density.board().pads[1].pos.x == 1000);
    REQUIRE(density.move("C1", {100, 0}));
    parity(density, g);
    g.limits[0].maximum = 649;
    REQUIRE_THROWS_AS(EscapeSiteDensity(b, g, settings()), std::invalid_argument);
    g.demands[0].pad = -1;
    REQUIRE_THROWS_AS(EscapeSiteDensity(b, g, settings()), std::invalid_argument);
    g.pitch = 0;
    REQUIRE_THROWS_AS(EscapeSiteDensity(b, g, settings()), std::invalid_argument);
    g.pitch = 0.01;
    REQUIRE_THROWS_AS(EscapeSiteDensity(b, g, settings()), std::invalid_argument);
}

struct Array {
    Board board;
    EscapeGrid grid;
};

Array dense(int n) {
    Array a{rectangle(30000, 3000 * (n / 10)), {1000, 3, {}, {}}};
    for (int i = 0; i < n; ++i) {
        const Vec2 origin{3000.0 * (i % 10), 3000.0 * (i / 10)};
        const int ni = net(a.board);
        const int pin = pad(a.board, std::string("U") + std::to_string(i), ni, origin + Vec2{750, 1500}, 0);
        pad(a.board, std::string("J") + std::to_string(i), ni, origin + Vec2{2250, 1500}, 1);
        const auto ref = std::string("C") + std::to_string(i);
        const int part = pad(a.board, ref, -1, origin + Vec2{1500, 1500}, 0);
        pad(a.board, ref, -1, origin + Vec2{1500, 1950}, 0);
        a.grid.demands.push_back({pin, 0, 1, 990});
        a.grid.limits.push_back({part, pin, 1300});
    }
    return a;
}

TEST_CASE("A move can close a site in the next tile", "[escape-density]") {
    auto b = rectangle(6000, 2000);
    const int pin = pad(b, "U1", net(b), {500, 1000}, 0);
    pad(b, "C1", -1, {2900, 1000}, 0);
    EscapeGrid g{666, 3, {{pin, 0, 1, 1200, 0}}, {}};
    // Only the site at (1665, 999) is inside the target plane.
    b.planes.push_back({0, 1, {{1600, 900}, {1800, 900}, {1800, 1100}, {1600, 1100}}, {}});
    EscapeSiteDensity d(b, g, settings());
    REQUIRE(d.shortage().distinct_sites == 0);
    REQUIRE(d.move("C1", {-850, 0}));
    REQUIRE(d.board().pads[1].pos.x > 1998);
    REQUIRE(d.shortage().distinct_sites == 1);
    REQUIRE(d.updated_tiles() == 2);
    parity(d, g);
}

TEST_CASE("Local changes equal a full calculation on dense arrays", "[escape-density]") {
    for (int n : {20, 200, 1000}) {
        CAPTURE(n);
        auto a = dense(n);
        EscapeSiteDensity density(a.board, a.grid, settings());
        REQUIRE(density.shortage() == EscapeShortage{0, 0, n});
        for (int i : {0, n / 2, n - 1}) {
            const auto ref = std::string("C") + std::to_string(i);
            for (int dy : {800, -100, -700}) {
                REQUIRE(density.move(ref, {0, double(dy)}));
                REQUIRE(density.updated_tiles() < density.tiles().size());
                REQUIRE(density.shortage().distinct_sites == (dy == -700 ? n : n - 1));
                parity(density, a.grid);
            }
        }
        // Move the pad that needs a via across a tile edge.
        a.grid.limits.clear();
        EscapeSiteDensity crossing(a.board, a.grid, settings());
        REQUIRE(crossing.move("U0", {2600, 0}));
        parity(crossing, a.grid);
        REQUIRE(crossing.move("U0", {-2600, 0}));
        parity(crossing, a.grid);
    }
}

TEST_CASE("Compare the estimate with access through routed copper", "[escape-density]") {
    auto b = rectangle(6000, 4000);
    const int ni = net(b);
    pad(b, "U1", ni, {1500, 2000}, 0);
    pad(b, "J1", ni, {4500, 2000}, 1);
    pad(b, "C1", -1, {3000, 3000}, 0);
    EscapeGrid g{6000, 1, {{0, 0, 1, 5000, 0}}, {{1, 0, 3000}}};
    EscapeSiteDensity density(b, g, settings());
    RouteResult route;
    const auto report = density.evaluate("Coarse grid", &route);
    REQUIRE(report.name == "Coarse grid");
    REQUIRE(report.predicted == EscapeShortage{0, 1, 1});
    REQUIRE(report.measured_access == 1);
    REQUIRE(report.missed_access == std::vector<int>{0});
    REQUIRE(report.maximum_pin_distance_um == 3000);
    REQUIRE(report.connections_routed == 1);
    REQUIRE(report.vias >= 1);
    REQUIRE(report.length_um > 0);
    REQUIRE(report.violations == 0);
    REQUIRE(krtest::copper_connected(b, route, ni));
    REQUIRE(verify_routes(b, route, settings()).empty());
    REQUIRE(report.unrouted_groups.empty());
    REQUIRE(report.blocked_groups.empty());
    REQUIRE_FALSE(b.forbid_via_in_pad);
    REQUIRE_FALSE(density.board().forbid_via_in_pad);

    // The site is clear. A closed ring stops the track from the pad.
    b.pads.pop_back();
    auto& ring = b.keepouts.emplace_back();
    ring.kind = Keepout::Kind::Wire;
    ring.layer = 0;
    ring.shape = Shape::rect(700, 1200, 2300, 2800);
    ring.shape.holes.push_back(Shape::rect(1000, 1500, 2000, 2500));
    auto& centre = b.keepouts.emplace_back();
    centre.kind = Keepout::Kind::Via;
    centre.shape = Shape::rect(700, 1200, 2300, 2800);
    const auto blocked = EscapeSiteDensity(b, g, settings()).evaluate("Closed ring");
    REQUIRE(blocked.predicted.distinct_sites == 0);
    REQUIRE(blocked.measured_access == 0);
    REQUIRE(blocked.false_access == std::vector<int>{0});
    REQUIRE(blocked.blocked_groups == std::vector<int>{ni});
    REQUIRE(blocked.unrouted_groups == std::vector<int>{ni});
}

TEST_CASE("A gain must preserve the other pads and connections", "[escape-density]") {
    EscapeCandidate base;
    base.blocked_pads = {1, 2};
    base.routed_by_group = {1, 0};
    base.connections_routed = 1;
    auto trial = base;
    REQUIRE_FALSE(trial.gains_without_loss(base));
    trial.measured_access = 1;
    trial.blocked_pads = {1};
    REQUIRE(trial.gains_without_loss(base));
    trial.blocked_pads = {3};
    REQUIRE_FALSE(trial.gains_without_loss(base));
    trial.blocked_pads = {2};
    trial.routed_by_group = {0, 2};
    REQUIRE_FALSE(trial.gains_without_loss(base));
    trial.routed_by_group = {1, 1};
    trial.violations = 1;
    REQUIRE_FALSE(trial.gains_without_loss(base));
}

TEST_CASE("Report dense escape trials with the same router settings", "[.dense-escape-trial]") {
    std::cout << "parts,placement,tracks,pad_allowance,distinct_sites,access,blocked,unrouted,"
                 "connections,violations,vias,length_um,max_pin_um,missed,false_access,gain_without_loss\n";
    for (int n : {20, 200, 1000}) {
        auto a = dense(n);
        EscapeSiteDensity density(a.board, a.grid, settings());
        EscapeCandidate base;
        for (bool move : {false, true}) {
            if (move) {
                for (int i = 0; i < n; ++i)
                    REQUIRE(density.move(std::string("C") + std::to_string(i), {0, 800}));
                parity(density, a.grid);
            }
            RouteResult routes;
            const auto r = density.evaluate(move ? "offset" : "centre", &routes);
            if (!move) base = r;
            std::cout << n << ',' << r.name << ',' << r.predicted.tracks << ',' << r.predicted.pad_allowance
                      << ',' << r.predicted.distinct_sites << ',' << r.measured_access << ','
                      << r.blocked_groups.size() << ',' << r.unrouted_groups.size() << ','
                      << r.connections_routed << ',' << r.violations << ',' << r.vias << ',' << r.length_um
                      << ',' << r.maximum_pin_distance_um << ',' << r.missed_access.size() << ','
                      << r.false_access.size() << ',' << r.gains_without_loss(base) << std::endl;
            REQUIRE(r.predicted.distinct_sites == (move ? 0 : n));
            REQUIRE(r.violations == 0);
            REQUIRE(r.maximum_pin_distance_um <= 1300);
            for (int i = 0; i < n; ++i)
                if (routes.nets.at(i).complete()) REQUIRE(krtest::copper_connected(density.board(), routes, i));
        }
    }
}

}  // namespace
