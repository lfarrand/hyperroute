// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <numbers>
#include <sstream>
#include <stdexcept>

#include "kr/length_match.hpp"
#include "kr/trapezoid_serpentine.hpp"
#include "route_checks.hpp"

namespace {

using namespace kr;
using Catch::Approx;

struct Fixture {
    Board board;
    RouteResult routes;
    TrapezoidSerpentine q;
    Vec2 axis;
    KiCadPcb pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal)
                (2 "B.Cu" signal) (25 "Edge.Cuts" user))
        (setup (stackup
            (layer "F.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 1" (type "prepreg") (thickness 0.2) (epsilon_r 4))
            (layer "In1.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 2" (type "core") (thickness 0.8) (epsilon_r 4.5))
            (layer "In2.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 3" (type "prepreg") (thickness 0.2) (epsilon_r 4))
            (layer "B.Cu" (type "copper") (thickness 0.035))))
        (net 0 "") (net 1 "D0") (net 2 "D1")
        (gr_rect (start 0 0) (end 30 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
    ))");

    Vec2 point(double x, double y) const {
        return Vec2{10000, 10000} + axis * x + Vec2{-axis.y, axis.x} * y;
    }

    explicit Fixture(double degrees, bool pair = false, int layer = 0) {
        const double angle = degrees * std::numbers::pi / 180;
        axis = {std::cos(angle), std::sin(angle)};
        q.corners_um = {point(-500, -400), point(4000, -400), point(3400, 3100), point(200, 3100)};
        q.net = 0;
        q.turn_gap_um = 500;
        q.target = 11;
        q.tolerance = 0.00001;
        if (pair) {
            q.pair = SerpentinePair{1, 295, 510, 100, std::nullopt};
            q.target = 7.55;
            q.tolerance = 0.05001;
        }
        for (const auto& name : pcb.copper_layer_names()) board.layers.push_back({name, false});
        for (int i = 0; i < (pair ? 2 : 1); ++i) {
            auto& net = board.nets.emplace_back();
            net.name = "D" + std::to_string(i);
            net.width = 200;
            net.clearance = 150;
            RoutedWire wire{layer, 200, {point(0, 500 * i), point(3500 + 100 * i, 500 * i)}};
            for (auto p : wire.pts) {
                net.pads.push_back(static_cast<int>(board.pads.size()));
                auto& pad = board.pads.emplace_back();
                pad.pos = p;
                pad.net = i;
                pad.copper.push_back({layer, Shape::circle(p, 120)});
            }
            if (i) std::reverse(wire.pts.begin(), wire.pts.end());
            routes.nets.emplace_back().wires.push_back(wire);
        }
        std::ostringstream fps;
        fps << std::fixed << std::setprecision(6);
        int fp_idx = 0;
        for (const auto& pad : board.pads) {
            ++fp_idx;
            const auto& net_name = board.nets[static_cast<std::size_t>(pad.net)].name;
            const auto& layer_name = board.layers[static_cast<std::size_t>(layer)].name;
            fps << "\n(footprint \"P\" (layer \"" << layer_name << "\") (at "
                << (pad.pos.x / 1000.0) << " " << (pad.pos.y / 1000.0) << ")\n"
                << "  (property \"Reference\" \"U" << fp_idx << "\" (at 0 0 0) (layer \"F.SilkS\"))\n"
                << "  (pad \"1\" smd circle (at 0 0) (size 0.24 0.24) (layers \"" << layer_name
                << "\") (net " << (pad.net + 1) << " \"" << net_name << "\"))\n)";
        }
        std::string raw = pcb.raw_text;
        const auto pos = raw.rfind(')');
        raw.insert(pos, fps.str() + "\n");
        pcb = read_kicad_pcb(raw);
    }

    KiCadPcb roundtrip() const {
        KiCadEditSet edits;
        for (std::size_t n = 0; n < routes.nets.size(); ++n) {
            const auto& wire = routes.nets[n].wires.front();
            for (std::size_t i = 1; i < wire.pts.size(); ++i) {
                auto& s = edits.add_segments.emplace_back();
                s.start_um = wire.pts[i - 1];
                s.end_um = wire.pts[i];
                s.width_um = wire.width;
                s.layer = board.layers[wire.layer].name;
                s.net_name = board.nets[n].name;
                s.net_id = static_cast<int>(n + 1);
            }
        }
        return read_kicad_pcb(pcb.write_with_edits(edits));
    }

    void check_import(const SerpentineReport& result, double rate = 1) const {
        REQUIRE(result.matched);
        REQUIRE(result.legs.size() == routes.nets.size());
        const auto written = roundtrip();
        RouteResult imported;
        imported.nets.resize(routes.nets.size());
        for (const auto& leg : result.legs) {
            double length = 0;
            const auto segments = written.segments_on_net(board.nets[leg.net].name);
            REQUIRE(segments.size() + 1 == leg.candidate.pts.size());
            for (const auto* s : segments) {
                length += s->length_um();
                for (auto p : {s->start_um, s->end_um}) {
                    for (int i = 0; i < 4; ++i) {
                        const Vec2 edge = q.corners_um[(i + 1) % 4] - q.corners_um[i];
                        CHECK(cross(edge, p - q.corners_um[i]) / norm(edge) > s->width_um / 2);
                    }
                }
                auto& wires = imported.nets[leg.net].wires;
                for (std::size_t j = 0; j + 1 < wires.size(); ++j)
                    CHECK(dist_segment_segment(wires[j].pts[0], wires[j].pts[1],
                                                s->start_um, s->end_um) >= q.turn_gap_um + s->width_um);
                wires.push_back({leg.candidate.layer, s->width_um, {s->start_um, s->end_um}});
            }
            CHECK(krtest::copper_connected(board, imported, leg.net));
            CHECK(length * rate / 1000 == Approx(leg.actual).margin(1e-10));
            CHECK(std::abs(length * rate / 1000 - q.target) <= q.tolerance);
        }
        CHECK(verify_routes(board, imported, {}).empty());
        CHECK(verify_routes(board, routes, {}).empty());
    }
};

TEST_CASE("Oblique turns reach a length that the item 69 trombone misses", "[trapezoid_serpentine]") {
    for (double angle : {17., 45.}) {
        CAPTURE(angle);
        Fixture f(angle);
        const auto input = f.roundtrip();
        LengthMatchOptions options;
        auto& group = options.groups.emplace_back();
        group.name = "data";
        group.net_patterns = {"D0"};
        group.target_length_um = f.q.target * 1000;
        group.tolerance_um = f.q.tolerance * 1000;
        // The same 0.5 mm gap and 3 mm maximum rise, even without the sloping sides.
        options.min_spacing_factor = f.q.turn_gap_um / 200;
        options.max_amplitude_um = 3000;
        const auto old = match_board_lengths(input, nullptr, options);
        REQUIRE(old.ok);
        REQUIRE_FALSE(old.all_matched);
        REQUIRE(old.groups.at(0).members.at(0).achieved_length_um > 3501);
        CHECK(old.groups.at(0).members.at(0).shortfall_um > 1000);
        const auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q);
        f.check_import(fit);
        CHECK(fit.legs.front().candidate.pts.size() == 10);
        CHECK(format_serpentine_report_json(fit).find(R"("unit":"mm")") != std::string::npos);
    }
}

TEST_CASE("The stackup sets the delay after import", "[trapezoid_serpentine]") {
    for (int layer : {0, 1, 3}) {
        Fixture f(17, false, layer);
        const double rate = layer == 1 ? dielectric_ps_per_mm(4.4) : microstrip_ps_per_mm(200, 200, 35, 4);
        f.q.unit = SerpentineUnit::Picoseconds;
        f.q.target = 11 * rate;
        f.q.tolerance = 0.0001;
        auto result = fit_trapezoid_serpentine(f.board, f.routes, f.q, &f.pcb.stackup);
        f.check_import(result, rate);
        CHECK(format_serpentine_report_json(result).find(R"("unit":"ps")") != std::string::npos);
    }
}

TEST_CASE("A pair with reversed endpoints meets both limits at 100 um skew", "[trapezoid_serpentine]") {
    Fixture f(0, true);
    const double rate = microstrip_ps_per_mm(200, 200, 35, 4);
    f.q.pair->max_skew_ps = 0.1 * rate + 1e-10;
    SECTION("Equality is legal") {
        auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q, &f.pcb.stackup);
        f.check_import(fit);
        CHECK(fit.legs[1].actual - fit.legs[0].actual == Approx(0.1));
        CHECK(fit.legs[1].candidate.pts.front().x == 13600);
        const auto json = format_serpentine_report_json(fit);
        CHECK(json.find(R"(},{"net":1)") != std::string::npos);
    }
    SECTION("Enforce each limit independently") {
        SECTION("Physical skew") { f.q.pair->max_skew_um = 99; }
        SECTION("Delay skew") { f.q.pair->max_skew_ps = 0.09 * rate; }
        SECTION("Minimum gap") { f.q.pair->min_gap_um = 301; }
        SECTION("Maximum gap at a corner") { f.q.pair->max_gap_um = 450; }
        auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q, &f.pcb.stackup);
        CHECK_FALSE(fit.matched);
        CHECK(f.routes.nets[0].wires[0].pts.size() == 2);
        CHECK(f.routes.nets[1].wires[0].pts.size() == 2);
    }
}

TEST_CASE("A shortfall keeps the original and reports the longest legal copper", "[trapezoid_serpentine]") {
    Fixture f(0);
    f.q.target = 100;
    const auto original = f.roundtrip().serialize();
    double rate = 1;
    double longest = 15.5;  // 3.5 mm plus four 3 mm rises, less the inset for conversion.
    SECTION("Two full turns fit") { CHECK(f.q.unit == SerpentineUnit::Millimeters); }
    SECTION("A wire keepout cuts across both turns") {
        auto& ko = f.board.keepouts.emplace_back();
        ko.kind = Keepout::Kind::Wire;
        ko.layer = 0;
        ko.shape = Shape::rect(9000, 12000, 15000, 15000);
        longest = 3.5 + 4 * (2 - 0.1 - 0.15 - 0.01);
    }
    SECTION("Delay shortfall") {
        rate = microstrip_ps_per_mm(200, 200, 35, 4);
        f.q.unit = SerpentineUnit::Picoseconds;
        f.q.target *= rate;
    }
    SECTION("Only the first turn has a ceiling") {
        auto& ko = f.board.keepouts.emplace_back();
        ko.shape = Shape::rect(9000, 12000, 11400, 15000);
        longest = 3.5 + 2 * (2 - 0.1 - 0.15 - 0.01) + 2 * 3;
    }
    const auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q, &f.pcb.stackup);
    REQUIRE_FALSE(fit.matched);
    CHECK(f.roundtrip().serialize() == original);
    REQUIRE(fit.legs.size() == 1);
    const auto& leg = fit.legs[0];
    CHECK(leg.actual / rate == Approx(longest).margin(0.00001));
    CHECK(leg.shortfall == Approx(f.q.target - leg.actual));
    const auto again = fit_trapezoid_serpentine(f.board, f.routes, f.q, &f.pcb.stackup);
    CHECK(format_serpentine_report_json(fit) == format_serpentine_report_json(again));
    f.routes.nets[0].wires[0] = leg.candidate;
    CHECK(krtest::copper_connected(f.board, f.routes, 0));
    CHECK(verify_routes(f.board, f.routes, {}).empty());
}

TEST_CASE("A local obstacle leaves room for a taller second turn", "[trapezoid_serpentine]") {
    Fixture f(0);
    auto& obstacle = f.board.keepouts.emplace_back();
    obstacle.shape = Shape::rect(9000, 12000, 11400, 15000);
    f.q.target = 12;
    const auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q);
    f.check_import(fit);
    const auto& p = fit.legs[0].candidate.pts;
    REQUIRE(p.size() == 10);
    CHECK(p[2].y < p[6].y);
}

TEST_CASE("An oblique pair meets both delay targets after conversion", "[trapezoid_serpentine]") {
    Fixture f(17, true);
    const double rate = microstrip_ps_per_mm(200, 200, 35, 4);
    f.q.pair->max_skew_um = 100.01;
    f.q.unit = SerpentineUnit::Picoseconds;
    f.q.target *= rate;
    f.q.tolerance *= rate;
    const auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q, &f.pcb.stackup);
    f.check_import(fit, rate);
    CHECK(std::abs(fit.legs[0].actual - fit.legs[1].actual) <= rate * 0.10001);
}

TEST_CASE("A converted route must pass the window and tolerance checks", "[trapezoid_serpentine]") {
    Fixture f(17);
    SECTION("Below grid resolution") {
        f.q.tolerance = 0;
        f.q.target += 0.000000123;
        const auto result = fit_trapezoid_serpentine(f.board, f.routes, f.q);
        CHECK_FALSE(result.matched);
        CHECK(f.routes.nets[0].wires[0].pts.size() == 2);
    }
    SECTION("No room for an end cap") {
        f.q.corners_um[0] = f.point(-50, -400);
        const auto result = fit_trapezoid_serpentine(f.board, f.routes, f.q);
        CHECK_FALSE(result.matched);
        CHECK(result.legs.empty());
    }
    SECTION("Reverse the perimeter and select the opposite axis") {
        std::reverse(f.q.corners_um.begin(), f.q.corners_um.end());
        auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q);
        REQUIRE(fit.matched);
        std::reverse(f.q.corners_um.begin(), f.q.corners_um.end());
        f.check_import(fit);
    }
    SECTION("The straight connection already meets the target") {
        f.q.target = 3.5;
        auto fit = fit_trapezoid_serpentine(f.board, f.routes, f.q);
        f.check_import(fit);
    }
}

TEST_CASE("Invalid geometry, pair and stackup cannot change copper", "[trapezoid_serpentine]") {
    Fixture f(0);
    const auto before = f.roundtrip().serialize();
    SECTION("Crossed sides") { std::swap(f.q.corners_um[1], f.q.corners_um[2]); }
    SECTION("Negative spacing") { f.q.turn_gap_um = -1; }
    SECTION("Bad net") { f.q.net = -1; }
    SECTION("Width below the rule floor") { f.board.nets[0].min_width = 201; }
    SECTION("Multiple connections") { f.routes.nets[0].wires.push_back(f.routes.nets[0].wires[0]); }
    SECTION("Not parallel") { std::rotate(f.q.corners_um.begin(), f.q.corners_um.begin() + 1, f.q.corners_um.end()); }
    SECTION("Pair repeats a net") { f.q.pair = SerpentinePair{0, 0, 100, 0, std::nullopt}; }
    SECTION("Missing data") {
        f.q.unit = SerpentineUnit::Picoseconds;
        auto& stack = f.pcb.stackup;
        SECTION("No stackup") { stack.has_stackup = false; }
        SECTION("Layer mismatch") { stack.copper_layers[1].canonical_name = "Other"; }
        SECTION("No plies") { stack.dielectrics.clear(); }
        SECTION("Missing permittivity") { stack.dielectrics.front().epsilon_r.reset(); }
        SECTION("Missing thickness") { stack.copper_layers.front().thickness_um.reset(); }
    }
    CHECK_THROWS_AS(fit_trapezoid_serpentine(f.board, f.routes, f.q, &f.pcb.stackup), std::invalid_argument);
    CHECK(f.roundtrip().serialize() == before);
}

}  // namespace
