// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Define KR_ZONE_STANDALONE to build without Catch2. Run from the repository
// root with --live to compare the generated boards with KiCad on macOS.
#include "kr/zone_refiller.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string_view>
#ifndef KR_ZONE_STANDALONE
#include <catch2/catch_test_macros.hpp>
#else
#define REQUIRE(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)
#endif

namespace {
using namespace kr::zone;
constexpr Nm mm = 1000000;

Ring rect(Nm x, Nm y, Nm right, Nm bottom) {
    return {{x,y},{right,y},{right,bottom},{x,bottom}};
}

Board fixture() {
    Board board;
    board.edge = rect(0,0,12*mm,12*mm);
    board.edge_clearance_nm = mm/2;
    Zone z;
    z.id = "plane";
    z.net = "GND";
    z.layer = "F.Cu";
    z.outline = board.edge;
    z.clearance_nm = mm/4;
    z.thermal_gap_nm = 300000;
    z.islands = IslandPolicy::KeepAll;
    board.zones.push_back(z);
    board.pads = {{"J1.1","GND","F.Cu",{5*mm,5*mm},mm,mm},
                  {"J1.2","GND","F.Cu",{9*mm,9*mm},mm,mm}};
    board.pads.back().connection = Connection::Solid;
    return board;
}

bool covered(const Fill& f, Point p) {
    for (const auto& island : f.islands) {
        for (const auto& tile : island.tiles) {
            bool inside = true;
            Point a = tile.back();
            for (Point b : tile) {
                if ((b.x-a.x)*(p.y-a.y) < (b.y-a.y)*(p.x-a.x)) inside = false;
                a = b;
            }
            if (inside) return true;
        }
    }
    return false;
}

Board split() {
    Board board = fixture();
    board.zones[0].cutouts = {rect(6*mm,0,7*mm,12*mm)};
    return board;
}

Board neck(Nm width) {
    Board board = fixture();
    board.zones[0].cutouts = {rect(6*mm,0,7*mm,6*mm),rect(6*mm,6*mm+width,7*mm,12*mm)};
    return board;
}

Board nested() {
    Board board = fixture();
    Zone higher = board.zones[0];
    higher.priority = 1;
    higher.id = "insert";
    higher.net = "VCC";
    higher.outline = rect(2*mm,7*mm,6*mm,11*mm);
    higher.cutouts = {rect(3*mm,8*mm,5*mm,10*mm)};
    board.zones.push_back(higher);
    return board;
}

Board foreign(bool via) {
    Board board = fixture();
    if (via)
        for (Nm y = mm; y < 12*mm; y += mm)
            board.strokes.push_back({"VCC","*",{7*mm,y},{7*mm,y},800000,300000});
    else board.strokes.push_back({"VCC","F.Cu",{7*mm,mm/2},{7*mm,11500000},400000,300000});
    return board;
}

void thermals() {
    Board board = fixture();
    auto& pad = board.pads.front();
    for (bool diagonal : {false,true}) {
        pad.diagonal = diagonal;
        for (int n : {2,4}) {
            pad.spokes = n;
            auto fill = refill_zones(board).front();
            REQUIRE(fill.contacts.size() == 2);
            REQUIRE(fill.contacts[0].resolved_spokes == n);
            REQUIRE(fill.contacts[0].connected);
            REQUIRE(!fill.contacts[0].starved_thermal);
            REQUIRE(fill.contacts[1].connected);
            REQUIRE(fill.contacts[1].lanes.empty());
            REQUIRE(!covered(fill,{5*mm+600000,5*mm+300000}));
            REQUIRE(covered(fill,{5*mm+600000,5*mm}) == !diagonal);
            auto reservations = compute_thermal_spoke_corridors(board);
            REQUIRE(reservations.size() == 1);
            REQUIRE(reservations.front().lanes.size() == 2);
        }
    }
    pad.diagonal = false;
    pad.at.x = 0;
    auto c = refill_zones(board)[0].contacts[0];
    REQUIRE(c.starved_thermal);
    REQUIRE(c.resolved_spokes == 1);
    REQUIRE(!c.connected);
    REQUIRE(compute_thermal_spoke_corridors(board).front().needs_solid);
    pad.at.x = 5*mm;
    pad.spoke_width_nm = 100000;
    REQUIRE(refill_zones(board)[0].contacts[0].starved_thermal);
    pad.spoke_width_nm = 250000;
    pad.thermal_gap_nm = 400000;
    board.keepouts.push_back({"F.Cu",rect(4200000,4*mm,5800000,4400000)});
    board.keepouts.push_back({"F.Cu",rect(4200000,5600000,5800000,6*mm)});
    REQUIRE(refill_zones(board)[0].contacts[0].resolved_spokes == 2);
    REQUIRE(compute_thermal_spoke_corridors(board,3)[0].needs_solid);
    pad.connection = Connection::Isolated;
    REQUIRE(!refill_zones(board)[0].contacts[0].connected);
}

void islands() {
    REQUIRE(refill_zones(split())[0].islands.size() == 2);
    REQUIRE(refill_zones(neck(100000))[0].islands.size() == 2);
    REQUIRE(refill_zones(neck(200000))[0].islands.size() == 1);
    Board b = split();
    b.pads.clear();
    auto& z = b.zones[0];
    z.min_thickness_nm = 0;
    auto f = refill_zones(b)[0];
    REQUIRE(f.islands[0].twice_area_nm2 == 121*mm*mm);
    REQUIRE(f.islands[1].twice_area_nm2 == 99*mm*mm);
    z.islands = IslandPolicy::RemoveBelowArea;
    z.min_area_nm2 = 99*mm*mm/2;
    REQUIRE(refill_zones(b)[0].islands.size() == 2);
    ++z.min_area_nm2;
    REQUIRE(refill_zones(b)[0].islands.size() == 1);
    z.islands = IslandPolicy::RemoveAll;
    REQUIRE(refill_zones(b)[0].islands.empty());
    b.strokes.push_back({"GND","F.Cu",{mm,mm},{2*mm,2*mm},200000});
    REQUIRE(refill_zones(b)[0].islands.size() == 1);
    z.outline = {{0,0},{12*mm,0},{12*mm,12*mm},{0,12*mm},{0,9*mm},{3*mm,9*mm},
                 {3*mm,6*mm},{0,6*mm}};
    std::reverse(z.outline.begin(),z.outline.end());
    f = refill_zones(b)[0];
    REQUIRE(!covered(f,{mm,7*mm}));
    REQUIRE(covered(f,{mm,10*mm}));
    REQUIRE(!covered(f,{mm/2-1,mm}));
    REQUIRE(covered(f,{mm/2+1,mm}));
}

void obstacles() {
    for (bool via : {false,true}) {
        auto f = refill_zones(foreign(via))[0];
        REQUIRE(f.islands.size() == 2);
        REQUIRE(!covered(f,{7*mm,5*mm}));
        REQUIRE(f.contacts[0].connected && f.contacts[1].connected);
    }
    Board b = fixture();
    b.zones[0].min_thickness_nm = 0;
    b.pads[0].net = "VCC";
    b.pads[0].clearance_nm = 400000;
    for (auto shape : {Shape::Rect, Shape::Circle, Shape::Oval, Shape::RoundRect}) {
        b.pads[0].shape = shape;
        b.pads[0].radius_nm = 200000;
        b.pads[0].width_nm = shape == Shape::Oval ? 2*mm : mm;
        auto f = refill_zones(b)[0];
        REQUIRE(!covered(f,{5*mm,5900000-1}));
        REQUIRE(covered(f,{5*mm,5900000+1}));
        REQUIRE(covered(f,{5800000,5750000}) == (shape == Shape::Circle || shape == Shape::RoundRect));
    }
    b.strokes = {{"","*",{3*mm,3*mm},{4*mm,3*mm},mm,0,true},
                 {"GND","*",{9*mm,9*mm},{9*mm,9*mm},300000,0,true},
                 {"VCC","B.Cu",{8*mm,2*mm},{8*mm,2*mm},mm}};
    auto f = refill_zones(b)[0];
    REQUIRE(!covered(f,{3*mm,3700000}));
    REQUIRE(!covered(f,{9*mm,9*mm}));
    REQUIRE(covered(f,{8*mm,2*mm}));
    b.zones[0].outline = {{0,0},{12*mm,0},{0,12*mm}};
    REQUIRE(!covered(refill_zones(b)[0],{8*mm,8*mm}));
}

void priorities() {
    Board b = nested();
    for (auto layer : {"B.Cu","In1.Cu"}) {
        Zone other = b.zones[0];
        other.id = other.layer = layer;
        b.zones.push_back(other);
    }
    auto one = refill_zones(b,1);
    REQUIRE(one == refill_zones(b,4));
    REQUIRE(!covered(one[0],{2500000,7500000}));
    REQUIRE(covered(one[1],{2500000,7500000}));
    REQUIRE(covered(one[0],{4*mm,9*mm}));
    REQUIRE(!covered(one[1],{4*mm,9*mm}));
    REQUIRE(covered(one[2],{2500000,7500000}));
    b.zones[1].priority = 0;
    REQUIRE(refill_zones(b) == one);
    std::swap(b.zones[0],b.zones[1]);
    REQUIRE(refill_zones(b)[1] == one[0]);
}

void invalid_inputs() {
    for (int i = 0; i < 6; ++i) {
        Board b = fixture();
        switch (i) {
        case 0: b.edge.clear(); break;
        case 1: b.pads[0].at.x = INT64_MIN; break;
        case 2: b.pads[1].id = b.pads[0].id; break;
        case 3: b.zones[0].clearance_nm = -1; break;
        case 4: b.pads[1].spokes = 3; break;
        }
        bool rejected = false;
        try {
            (void)compute_thermal_spoke_corridors(b,i == 5 ? 0 : 2);
        } catch (const std::invalid_argument&) { rejected = true; }
        REQUIRE(rejected);
    }
}
} // namespace

#ifndef KR_ZONE_STANDALONE
TEST_CASE("Thermal gaps and reserved corridors") { thermals(); }
TEST_CASE("Zone opening and orphan copper") { islands(); }
TEST_CASE("Foreign objects and drills") { obstacles(); }
TEST_CASE("Zone priority and worker order") { priorities(); }
TEST_CASE("Refuse invalid zone rules") { invalid_inputs(); }
#else
int main() {
    thermals();
    islands();
    obstacles();
    priorities();
    invalid_inputs();
    std::cout << "5 zone suites passed\n";
}
#endif
