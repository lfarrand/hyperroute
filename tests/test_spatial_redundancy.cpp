// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/spatial_redundancy.hpp"
#include "hrproof_wide.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/input_sha256.hpp"
#include "kr/ses_writer.hpp"
#include "fixtures.hpp"
#include "route_checks.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <iostream>
#include <limits>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::spatial;
const std::vector<spatial::Layer> stack{{0, 35'000}, {1'565'000, 1'600'000}};
const Event sphere{Volume::Sphere, 900'000};
const Event puncture{Volume::Cylinder, 900'000, {0, 0, 2'000'000}};
const Event jet{Volume::Cone, 850'000, {300'000, 0, 1'200'000}};

Board fixture(bool tmr) {
    krtest::BoardSpec s;
    s.w = 30000;
    s.h = 20000;
    auto pair = [&](const std::string& name, double x, double y) {
        const std::string ref = "J" + std::to_string(s.comps.size());
        s.comps.push_back({"SMD1", ref + "1", x, y});
        s.comps.push_back({"SMD1", ref + "2", s.w - x, y});
        s.nets.push_back({name, {ref + "1-1", ref + "2-1"}});
    };
    pair(tmr ? "SIG_A" : "PWR_A", 3000, 5000);
    pair(tmr ? "SIG_B" : "PWR_B", 11000, 6300);
    if (tmr) pair("SIG_C", 3000, 15000);
    else {
        pair("SENSE_A", 3000, 2400);
        pair("SENSE_B", 11000, 10500);
    }
    return read_dsn(krtest::make_dsn(s));
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream out;
    write_ses(out, b, r, "spatial", "test.dsn");
    return out.str();
}

// Export the same pads, tracks and vias for the live KiCad check.
void pcb(const Board& b, const RouteResult& r) {
    std::ostringstream out;
    out.precision(12);
    out << R"((kicad_pcb (version 20240108) (generator "test") (general (thickness 1.6)) )"
        << R"((layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user)) (setup (pad_to_mask_clearance 0)) )"
        << R"((gr_rect (start 0 0) (end 30 20) (stroke (width 0.05) (type solid)) (fill none) (layer "Edge.Cuts")) )";
    auto xy = [&](Vec2 p) { out << p.x / 1000 << ' ' << p.y / 1000; };
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        out << "(net " << i+1 << " \"" << b.nets[i].name << "\") ";
    for (const auto& pad : b.pads) {
        out << R"((footprint "" (layer "F.Cu") (at )";
        xy(pad.pos);
        out << R"() (property "Reference" ")" << pad.ref << R"(" (at 0 0) (layer "F.Fab") hide) )"
            << R"((attr smd) (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net )"
            << pad.net+1 << " \"" << b.nets[pad.net].name << "\"))) ";
    }
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        for (const auto& w : r.nets[i].wires) {
            for (std::size_t j = 1; j < w.pts.size(); ++j) {
                out << "(segment (start ";
                xy(w.pts[j-1]);
                out << ") (end ";
                xy(w.pts[j]);
                out << ") (width " << w.width / 1000 << ") (layer \"" << b.layers[w.layer].name
                    << "\") (net " << i+1 << ")) ";
            }
        }
        for (const auto& v : r.nets[i].vias) {
            out << "(via (at ";
            xy(v.pos);
            out << R"() (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net )" << i+1 << ")) ";
        }
    }
    std::cout << "PCB " << out.str() << ")\n";
}

TEST_CASE("Route power and sense pairs or three signal channels", "[spatial][spatial-files]") {
    for (bool tmr : {false, true}) {
        const Board b = fixture(tmr);
        RouterOptions opt;
        opt.threads = 1;
        const auto plain = route_board(b, opt);
        const auto disabled = spatial::route(b, {}, {});
        REQUIRE(disabled.proofs.empty());
        REQUIRE(session(b, disabled.route) == session(b, plain));
        REQUIRE(verify_routes(b, plain, {}).empty());
        Group g = tmr ? Group{{{0}, {1}, {2}}, 1, sphere} : Group{{{0, 2}, {1, 3}}, 1, sphere};
        REQUIRE_THROWS_AS(certify(b, plain, stack, g), std::invalid_argument);
        for (const auto& event : {sphere, puncture, jet}) {
            g.event = event;
            const auto first = spatial::route(b, stack, {g});
            CHECK(first.route.connections_routed == static_cast<int>(b.nets.size()));
            CHECK(verify_routes(b, first.route, {}).empty());
            for (std::size_t i = 0; i < b.nets.size(); ++i)
                CHECK(krtest::copper_connected(b, first.route, static_cast<int>(i)));
            CHECK(first.proofs.at(0) == certify(b, first.route, stack, g, 4));
            for (unsigned threads : {1u, 4u, 4u}) {
                const auto again = spatial::route(b, stack, {g}, threads);
                CHECK(session(b, again.route) == session(b, first.route));
                CHECK(again.proofs == first.proofs);
            }
            std::cout << first.proofs.at(0) << '\n';
            std::cout << "SESSION " << input_sha256(session(b, first.route)) << '\n';
            pcb(b, first.route);
        }
    }
}

Board dots(std::initializer_list<Vec2> points) {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    for (Vec2 p : points) {
        const int id = static_cast<int>(b.nets.size());
        Net n;
        n.name = "CH" + std::to_string(id);
        n.pads = {id};
        b.nets.push_back(n);
        b.pads.push_back({"U", std::to_string(id), id, p, {{0, Shape::circle(p, 100)}}});
    }
    return b;
}

TEST_CASE("Use the hit limit for the complete tuple", "[spatial][spatial-files]") {
    // Every pair can suffer one hit. The three disks have no common point.
    auto b = dots({{0, 0}, {1900, 0}, {950, 1645}});
    Group g{{{0}, {1}, {2}}, 2, sphere};
    for (auto e : {sphere, puncture, Event{Volume::Cone, 900'000, {0, 0, 1200000}}}) {
        g.event = e;
        const auto proof = certify(b, {}, stack, g);
        CHECK(proof == certify(b, {}, stack, g, 4));
        std::cout << proof << '\n';
        g.max_hits = 1;
        CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
        g.max_hits = 2;
    }
    b.pads.back().copper.front().shape.a.y = 1200;
    CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
    b = dots({{0, 0}, {100, 100}, {3000, 0}, {3100, 0}});
    g = {{{0}, {1}, {2}, {3}}, 2, sphere};
    CHECK_NOTHROW(spatial::route(b, stack, {g}));
}

TEST_CASE("Check the full span of each via and every track", "[spatial][spatial-files]") {
    auto b = dots({{0, 0}, {5000, 0}});
    b.layers.insert(b.layers.begin()+1, {"In1.Cu"});
    const std::vector<spatial::Layer> layers{{0, 35000}, {750000, 785000}, {1565000, 1600000}};
    b.pads[1].copper[0].layer = 1;
    b.vias.push_back({"TH", 600, 300});
    Group g{{{0}, {1}}, 1, {Volume::Sphere, 250000}};
    RouteResult r;
    r.nets.resize(2);
    r.nets[0].wires.push_back({0, 250, {{0, 0}, {5000, 0}}});
    REQUIRE_NOTHROW(certify(b, r, layers, g));
    r.nets[0].vias.push_back({0, {4099.999, 0}});
    std::cout << certify(b, r, layers, g) << '\n';
    r.nets[0].vias[0].pos.x = 4100;
    CHECK(verify_routes(b, r, {}).empty());
    REQUIRE_THROWS_AS(certify(b, r, layers, g), std::invalid_argument);
    for (auto e : {Event{Volume::Cylinder, 250000, {0, 0, 100000}},
                   Event{Volume::Cone, 250000, {0, 0, -100000}}}) {
        g.event = e;
        CHECK_THROWS_AS(certify(b, r, layers, g), std::invalid_argument);
    }
    g.event = {Volume::Sphere, 250000};
    b.fixed_vias.push_back({0, 0, {4100, 0}});
    CHECK_THROWS_AS(certify(b, {}, layers, g), std::invalid_argument);
    b.fixed_vias[0].layer_from = b.fixed_vias[0].layer_to = 0;
    CHECK_NOTHROW(certify(b, {}, layers, g));
    b.fixed_vias.clear();
    b.fixed_wires.push_back({0, 1, 200, {{3000, 600}, {7000, 600}}});
    CHECK_THROWS_AS(certify(b, {}, layers, g), std::invalid_argument);
    b.fixed_wires[0].layer = 0;
    g.event = {Volume::Cylinder, 250000, {0, 0, 715000}};
    CHECK_THROWS_AS(certify(b, {}, layers, g), std::invalid_argument);
    --g.event.axis[2];
    CHECK_NOTHROW(certify(b, {}, layers, g));
}

TEST_CASE("A tilted cone has a finite base and an apex", "[spatial][spatial-files]") {
    auto b = dots({{0, 0}, {1800, 0}});
    Group g{{{0}, {1}}, 1, {Volume::Cone, 200000, {1800000, 0, 0}}};
    REQUIRE_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
    g.event.axis = {0, 1800000, 0};
    std::cout << certify(b, {}, stack, g) << '\n';
    g.event.axis = {1800000, 0, 0};
    b.pads[1].copper[0].shape.a = {1800, 700};
    std::cout << certify(b, {}, stack, g) << '\n';
    b.pads[1].copper[0].shape.a = {1500, 1500};
    g.event = sphere;
    std::cout << certify(b, {}, stack, g) << '\n';
    b.pads[1].copper[0].shape.a = {1200, 1600};
    CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
}

TEST_CASE("Fail closed on incomplete input or an infeasible route", "[spatial]") {
    auto b = dots({{0, 0}, {5000, 0}});
    Group g{{{0}, {1}}, 1, sphere};
    CHECK_THROWS_AS(certify(b, {}, stack, g, 0), std::invalid_argument);
    CHECK_THROWS_AS(certify(b, {}, {}, g), std::invalid_argument);
    CHECK_THROWS_AS(certify(b, {}, {{0, 20}, {20, 40}}, g), std::invalid_argument);
    CHECK_THROWS_AS(certify(b, {}, stack, {{{0}, {0}}, 1, sphere}), std::invalid_argument);
    CHECK_THROWS_AS(certify(b, {}, stack, {{{0}, {1}}, 0, sphere}), std::invalid_argument);
    CHECK_THROWS_AS(certify(b, {}, stack, {{{0}, {1}}, 2, sphere}), std::invalid_argument);
    CHECK_THROWS_AS(certify(b, {}, stack, {{{0}, {1}}, 1, {Volume::Cone, 1}}), std::invalid_argument);
    b.pads[0].copper[0].shape.a.x = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
    b = fixture(true);
    b.input->states[InputFact::Spans] = InputState::Unknown;
    CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
    b = fixture(true);
    b.keepouts.push_back({Keepout::Kind::All, -1, Shape::rect(9000, 0, 10000, 20000)});
    CHECK_THROWS_WITH(spatial::route(b, stack, {g}), Catch::Matchers::ContainsSubstring("No complete"));
    g.event.radius = 10000000;
    CHECK_THROWS_WITH(spatial::route(b, stack, {g}), Catch::Matchers::ContainsSubstring("simultaneous"));
}

TEST_CASE("Include solid plane outlines and multilayer pads", "[spatial]") {
    auto b = dots({{0, 0}, {5000, 0}});
    Group g{{{0}, {1}}, 1, sphere};
    b.planes.push_back({0, 0, {{0, 0}, {4200, 0}, {4200, 1000}}, {}});
    CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
    b.planes.clear();
    b.keepouts.push_back({Keepout::Kind::All, -1, Shape::circle({4500, 0}, 100), -1, 0});
    CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
    b.keepouts.clear();
    b.pads[0].copper.push_back({1, Shape::circle({4500, 0}, 100)});
    CHECK_THROWS_AS(certify(b, {}, stack, g), std::invalid_argument);
    b.pads[0].copper.pop_back();
    b.fixed_wires.push_back({0, 0, 200, {{0.0001, 0}, {3000, 3000}}});
    CHECK_NOTHROW(certify(b, {}, stack, g));
}

TEST_CASE("Check all group rules and keep the other channels available", "[spatial]") {
    const auto b = fixture(true);
    const Group first{{{0}, {1}, {2}}, 2, sphere};
    const Group second{{{1}, {2}}, 1, jet};
    const auto result = spatial::route(b, stack, {first, second}, 4);
    CHECK(result.proofs.size() == 2);
    CHECK(verify_routes(b, result.route, {}).empty());
    for (int i = 0; i < 3; ++i) CHECK(krtest::copper_connected(b, result.route, i));
    CHECK_THROWS_AS(certify(b, result.route, stack, {{{0}, {1}}, 1, sphere}), std::invalid_argument);
}

TEST_CASE("The cone projection keeps all high product bits", "[spatial]") {
    using hrproof::wide::radial;
    constexpr Nm r = 500'000'000;
    constexpr Nm nn = 3'000'000'000'000;
    constexpr Nm length = 750'000'000'000'000'000;
    CHECK(radial(r, nn, -1'500'000'000'000'000, length) == 0);
    CHECK(radial(r, nn, 500'000'000'000'000, length) == 816'496'580'927'727);
    CHECK(radial(r, nn) == 866'025'403'784'439);
}

} // namespace
