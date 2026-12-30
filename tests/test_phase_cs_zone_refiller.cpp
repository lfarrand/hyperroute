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
#define REQUIRE(expr)                                                                                          \
    do {                                                                                                       \
        if (!(expr)) throw std::runtime_error(#expr);                                                          \
    } while (false)
#endif

namespace {
using namespace kr::zone;
constexpr Nm mm = 1000000;

Ring rect(Nm x, Nm y, Nm right, Nm bottom) {
    return {{x, y}, {right, y}, {right, bottom}, {x, bottom}};
}

Board fixture() {
    Board board;
    board.edge = rect(0, 0, 12 * mm, 12 * mm);
    board.edge_clearance_nm = mm / 2;
    Zone z;
    z.id = "plane";
    z.net = "GND";
    z.layer = "F.Cu";
    z.outline = board.edge;
    z.clearance_nm = mm / 4;
    z.thermal_gap_nm = 300000;
    z.islands = IslandPolicy::KeepAll;
    board.zones.push_back(z);
    board.pads = {{"J1.1", "GND", "F.Cu", {5 * mm, 5 * mm}, mm, mm},
                  {"J1.2", "GND", "F.Cu", {9 * mm, 9 * mm}, mm, mm}};
    board.pads.back().connection = Connection::Solid;
    return board;
}

bool covered(const Fill& f, Point p) {
    for (const auto& island : f.islands) {
        for (const auto& tile : island.tiles) {
            bool inside = true;
            Point a = tile.back();
            for (Point b : tile) {
                if ((b.x - a.x) * (p.y - a.y) < (b.y - a.y) * (p.x - a.x)) inside = false;
                a = b;
            }
            if (inside) return true;
        }
    }
    return false;
}

Board split() {
    Board board = fixture();
    board.zones[0].cutouts = {rect(6 * mm, 0, 7 * mm, 12 * mm)};
    return board;
}

Board neck(Nm width) {
    Board board = fixture();
    board.zones[0].cutouts = {rect(6 * mm, 0, 7 * mm, 6 * mm), rect(6 * mm, 6 * mm + width, 7 * mm, 12 * mm)};
    return board;
}

Board nested() {
    Board board = fixture();
    Zone higher = board.zones[0];
    higher.priority = 1;
    higher.id = "insert";
    higher.net = "VCC";
    higher.outline = rect(2 * mm, 7 * mm, 6 * mm, 11 * mm);
    higher.cutouts = {rect(3 * mm, 8 * mm, 5 * mm, 10 * mm)};
    board.zones.push_back(higher);
    return board;
}

Board foreign(bool via) {
    Board board = fixture();
    if (via)
        for (Nm y = mm; y < 12 * mm; y += mm)
            board.strokes.push_back({"VCC", "*", {7 * mm, y}, {7 * mm, y}, 800000, 250000});
    else
        board.strokes.push_back({"VCC", "F.Cu", {7 * mm, mm / 2}, {7 * mm, 11500000}, 400000, 250000});
    return board;
}

void thermals() {
    Board board = fixture();
    auto& pad = board.pads.front();
    for (bool diagonal : {false, true}) {
        pad.diagonal = diagonal;
        for (int n : {2, 4}) {
            pad.spokes = n;
            auto fill = refill_zones(board).front();
            REQUIRE(fill.contacts.size() == 2);
            REQUIRE(fill.contacts[0].resolved_spokes == n);
            REQUIRE(fill.contacts[0].connected);
            REQUIRE(!fill.contacts[0].starved_thermal);
            REQUIRE(fill.contacts[1].connected);
            REQUIRE(fill.contacts[1].lanes.empty());
            REQUIRE(!covered(fill, {5 * mm + 600000, 5 * mm + 300000}));
            REQUIRE(covered(fill, {5 * mm + 600000, 5 * mm}) == !diagonal);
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
    pad.at.x = 5 * mm;
    pad.spoke_width_nm = 100000;
    REQUIRE(refill_zones(board)[0].contacts[0].starved_thermal);
    pad.spoke_width_nm = 250000;
    pad.thermal_gap_nm = 400000;
    board.keepouts.push_back({"F.Cu", rect(4200000, 4 * mm, 5800000, 4400000)});
    board.keepouts.push_back({"F.Cu", rect(4200000, 5600000, 5800000, 6 * mm)});
    REQUIRE(refill_zones(board)[0].contacts[0].resolved_spokes == 2);
    REQUIRE(compute_thermal_spoke_corridors(board, 3)[0].needs_solid);
    pad.connection = Connection::Isolated;
    REQUIRE(!refill_zones(board)[0].contacts[0].connected);
}

void islands() {
    REQUIRE(refill_zones(split())[0].islands.size() == 2);
    REQUIRE(refill_zones(neck(100000))[0].islands.size() == 2);
    REQUIRE(refill_zones(neck(199999))[0].islands.size() == 2);
    REQUIRE(refill_zones(neck(200000))[0].islands.size() == 1);
    Board b = split();
    b.pads.clear();
    auto& z = b.zones[0];
    z.min_thickness_nm = 0;
    auto f = refill_zones(b)[0];
    REQUIRE(f.islands[0].twice_area_nm2 == 121 * mm * mm);
    REQUIRE(f.islands[1].twice_area_nm2 == 99 * mm * mm);
    z.islands = IslandPolicy::RemoveBelowArea;
    z.min_area_nm2 = 99 * mm * mm / 2;
    REQUIRE(refill_zones(b)[0].islands.size() == 2);
    ++z.min_area_nm2;
    REQUIRE(refill_zones(b)[0].islands.size() == 1);
    z.islands = IslandPolicy::RemoveAll;
    REQUIRE(refill_zones(b)[0].islands.empty());
    b.strokes.push_back({"GND", "F.Cu", {mm, mm}, {2 * mm, 2 * mm}, 200000});
    REQUIRE(refill_zones(b)[0].islands.size() == 1);
    z.outline = {{0, 0},      {12 * mm, 0},     {12 * mm, 12 * mm}, {0, 12 * mm},
                 {0, 9 * mm}, {3 * mm, 9 * mm}, {3 * mm, 6 * mm},   {0, 6 * mm}};
    std::reverse(z.outline.begin(), z.outline.end());
    f = refill_zones(b)[0];
    REQUIRE(!covered(f, {mm, 7 * mm}));
    REQUIRE(covered(f, {mm, 10 * mm}));
    REQUIRE(!covered(f, {mm / 2 - 1, mm}));
    REQUIRE(covered(f, {mm / 2 + 1, mm}));
}

void obstacles() {
    for (bool via : {false, true}) {
        auto f = refill_zones(foreign(via))[0];
        REQUIRE(f.islands.size() == 2);
        REQUIRE(!covered(f, {7 * mm, 5 * mm}));
        REQUIRE((f.contacts[0].connected && f.contacts[1].connected));
    }
    Board b = fixture();
    b.pads[0].shape = Shape::Circle;
    b.pads[0].diagonal = true;
    b.strokes.push_back({"GND", "*", b.pads[0].at, b.pads[0].at, 300000, 0, true});
    auto pth = refill_zones(b)[0].contacts[0];
    REQUIRE((pth.connected && pth.resolved_spokes == 4));
    b.strokes.clear();
    b.pads[0].diagonal = false;
    b.zones[0].min_thickness_nm = 0;
    b.pads[0].net = "VCC";
    b.pads[0].clearance_nm = 400000;
    for (auto shape : {Shape::Rect, Shape::Circle, Shape::Oval, Shape::RoundRect}) {
        b.pads[0].shape = shape;
        b.pads[0].radius_nm = 200000;
        b.pads[0].width_nm = shape == Shape::Oval ? 2 * mm : mm;
        auto f = refill_zones(b)[0];
        REQUIRE(!covered(f, {5 * mm, 5900000 - 1}));
        REQUIRE(covered(f, {5 * mm, 5900000 + 1}));
        REQUIRE(covered(f, {5800000, 5750000}) == (shape == Shape::Circle || shape == Shape::RoundRect));
    }
    b.strokes = {{"", "*", {3 * mm, 3 * mm}, {4 * mm, 3 * mm}, mm, 0, true},
                 {"GND", "*", {9 * mm, 9 * mm}, {9 * mm, 9 * mm}, 300000, 0, true},
                 {"VCC", "B.Cu", {8 * mm, 2 * mm}, {8 * mm, 2 * mm}, mm}};
    auto f = refill_zones(b)[0];
    REQUIRE(!covered(f, {3 * mm, 3700000}));
    REQUIRE(!covered(f, {9 * mm, 9 * mm}));
    REQUIRE(covered(f, {8 * mm, 2 * mm}));
    b.zones[0].outline = {{0, 0}, {12 * mm, 0}, {0, 12 * mm}};
    REQUIRE(!covered(refill_zones(b)[0], {8 * mm, 8 * mm}));
}

void priorities() {
    Board b = nested();
    for (auto layer : {"B.Cu", "In1.Cu"}) {
        Zone other = b.zones[0];
        other.id = other.layer = layer;
        b.zones.push_back(other);
    }
    auto one = refill_zones(b, 1);
    REQUIRE(one == refill_zones(b, 4));
    REQUIRE(!covered(one[0], {2500000, 7500000}));
    REQUIRE(covered(one[1], {2500000, 7500000}));
    REQUIRE(covered(one[0], {4 * mm, 9 * mm}));
    REQUIRE(!covered(one[1], {4 * mm, 9 * mm}));
    REQUIRE(covered(one[2], {2500000, 7500000}));
    b.zones[1].priority = 0;
    REQUIRE(refill_zones(b) == one);
    std::swap(b.zones[0], b.zones[1]);
    REQUIRE(refill_zones(b)[1] == one[0]);
}

void invalid_inputs() {
    for (int i = 0; i < 6; ++i) {
        Board b = fixture();
        switch (i) {
        case 0:
            b.edge.clear();
            break;
        case 1:
            b.pads[0].at.x = INT64_MIN;
            break;
        case 2:
            b.pads[1].id = b.pads[0].id;
            break;
        case 3:
            b.zones[0].clearance_nm = -1;
            break;
        case 4:
            b.pads[1].spokes = 3;
            break;
        }
        bool rejected = false;
        try {
            (void)compute_thermal_spoke_corridors(b, i == 5 ? 0 : 2);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        REQUIRE(rejected);
    }
}
} // namespace

#ifndef KR_ZONE_STANDALONE
TEST_CASE("Thermal gaps and reserved corridors") {
    thermals();
}

TEST_CASE("Zone opening and orphan copper") {
    islands();
}

TEST_CASE("Foreign objects and drills") {
    obstacles();
}

TEST_CASE("Zone priority and worker order") {
    priorities();
}

TEST_CASE("Refuse invalid zone rules") {
    invalid_inputs();
}
#else
namespace {
// Independent oracle. Only the optional standalone test starts KiCad. Inspect
// the saved, refilled board's connectivity and match DRC items by pad UUID.
Board rail() {
    Board b;
    b.edge = rect(-mm, -mm, 121 * mm, 76 * mm);
    b.edge_clearance_nm = mm / 2;
    for (auto layer : {"F.Cu", "B.Cu"}) {
        Zone z;
        z.id = z.layer = layer;
        z.net = z.layer == "F.Cu" ? "+3V3" : "GND";
        z.outline = rect(0, 0, 120 * mm, 75 * mm);
        z.clearance_nm = z.thermal_gap_nm = z.spoke_width_nm = mm / 2;
        z.min_thickness_nm = mm / 4;
        b.zones.push_back(z);
    }
    b.pads = {{"U1.1", "+3V3", "F.Cu", {10 * mm, 15 * mm}, 800000, 800000},
              {"U2.1", "+3V3", "F.Cu", {48 * mm, 15 * mm}, 800000, 800000},
              {"C1.1", "+3V3", "F.Cu", {12 * mm, 15 * mm}, 800000, 800000},
              {"C1.2", "GND", "B.Cu", {12 * mm, 16600000}, 800000, 800000}};
    return b;
}

void live() {
    FILE* python = popen("/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/"
                         "Versions/Current/bin/python3 -",
                         "w");
    REQUIRE(python);
    std::fputs(R"PY(
import json, pathlib, subprocess, tempfile, time
import wx
app = wx.App(False)
import pcbnew
cli = "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"
assert subprocess.check_output([cli,"version"], text=True).strip() == "10.0.9"
total = 0
def check(name, predicted):
    global total
    with tempfile.TemporaryDirectory() as tmp:
        path = pathlib.Path(tmp) / "board.kicad_pcb"
        report = path.with_suffix(".json")
        if name == "rail":
            path.write_bytes(pathlib.Path("tests/fixtures/pdn_cavity/rail.kicad_pcb").read_bytes())
        else:
            path.write_text(board(name))
        start = time.perf_counter_ns()
        subprocess.run([cli,"pcb","drc","--refill-zones","--save-board","--format","json",
                        "-o",str(report),str(path)],check=True,capture_output=True)
        elapsed = time.perf_counter_ns() - start
        if name == "orthogonal":
            print("Informative single CLI refill + save + DRC (ns)", elapsed)
        data = json.loads(report.read_text())
        starved = {item["uuid"] for v in data["violations"] if v["type"] == "starved_thermal"
                   for item in v["items"] if item["description"].startswith("Pad ")}
        pcb = pcbnew.LoadBoard(str(path))
        conn = pcb.GetConnectivity()
        actual = {}
        for p in pcb.GetPads():
            key = p.GetParentFootprint().GetReference()+"."+p.GetNumber()
            attached = any(x.GetClass() == "ZONE" for x in conn.GetConnectedItems(p))
            actual[key] = (attached, str(p.m_Uuid.AsString()) in starved)
        print(name, actual)
        assert actual == predicted, (name, actual, predicted)
        total += len(actual)

def polygon(x,y,x1,y1):
    return f"(polygon (pts (xy {x} {y}) (xy {x1} {y}) (xy {x1} {y1}) (xy {x} {y1})))"

def zone(net, priority, outline):
    label = "GND" if net == 1 else "VCC"
    return f'''(zone (net {net}) (net_name "{label}") (layer "F.Cu") (hatch edge 0.5)
(priority {priority}) (connect_pads (clearance 0.25)) (min_thickness 0.2)
(fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3) (island_removal_mode 1))
{outline})'''

def board(name):
    x = 0 if name == "edge" else 5
    angle = 45 if name in ("diagonal", "plated") else 0
    shape = {"oval": "oval", "rounded": "roundrect", "plated": "circle"}.get(name, "rect")
    width = 2 if name == "oval" else 1
    pad_type = "thru_hole" if name == "plated" else "smd"
    drill = '(drill 0.3) (layers "*.Cu" "*.Mask")' if name == "plated" else '(layers "F.Cu")'
    radius = "(roundrect_rratio 0.2)" if name == "rounded" else ""
    outline = polygon(0,0,12,12)
    extra = ""
    if name == "split":
        outline += polygon(6,0,7,12)
    if name == "neck":
        outline += polygon(6,0,7,6) + polygon(6,6.1,7,12)
    if name == "two":
        # KiCad makes four candidates. Exclude the two vertical spokes.
        outline += polygon(4.2,4,5.8,4.4) + polygon(4.2,5.6,5.8,6)
    if name == "nested":
        extra = zone(2,1,polygon(2,7,6,11)+polygon(3,8,5,10))
    if name == "track":
        extra = '(segment (start 7 0.5) (end 7 11.5) (width 0.4) (layer "F.Cu") (net 2))'
    if name == "via":
        extra = "".join(f'(via (at 7 {y}) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))'
                        for y in range(1,12))
    return f'''(kicad_pcb (version 20241229) (generator "probe")
(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
(net 0 "") (net 1 "GND") (net 2 "VCC")
(gr_rect (start 0 0) (end 12 12) (stroke (width 0.05) (type solid)) (fill none) (layer "Edge.Cuts"))
(footprint "Probe" (layer "F.Cu") (at 0 0) (property "Reference" "J1")
(pad "1" {pad_type} {shape} (at {x} 5) (size {width} 1) {drill} {radius}
(net 1 "GND") (thermal_bridge_angle {angle}))
(pad "2" smd rect (at 9 9) (size 1 1) (layers "F.Cu") (net 1 "GND") (zone_connect 2)))
{zone(1,0,outline)}{extra})'''
)PY",
               python);
    auto check = [&](const char* name, const Board& b) {
        auto start = std::chrono::steady_clock::now();
        const auto fills = refill_zones(b);
        auto elapsed = std::chrono::steady_clock::now() - start;
        if (std::string_view(name) == "orthogonal")
            std::cout << "Informative single in-memory refill (ns) "
                      << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() << std::endl;
        std::fprintf(python, "check('%s', {", name);
        for (const auto& f : fills)
            for (const auto& c : f.contacts)
                std::fprintf(python, "'%s':(%d,%d),", c.pad.c_str(), c.connected, c.starved_thermal);
        std::fputs("})\n", python);
    };
    Board board = fixture();
    check("orthogonal", board);
    board.pads[0].diagonal = true;
    check("diagonal", board);
    board = fixture();
    board.pads[0].at.x = 0;
    check("edge", board);
    board = fixture();
    board.zones[0].cutouts = {rect(4200000, 4 * mm, 5800000, 4400000), rect(4200000, 5600000, 5800000, 6 * mm)};
    REQUIRE(refill_zones(board)[0].contacts[0].resolved_spokes == 2);
    check("two", board);
    check("split", split());
    check("neck", neck(100000));
    check("nested", nested());
    check("track", foreign(false));
    check("via", foreign(true));
    board = fixture();
    board.pads[0].shape = Shape::Oval;
    board.pads[0].width_nm = 2 * mm;
    check("oval", board);
    board = fixture();
    board.pads[0].shape = Shape::RoundRect;
    board.pads[0].radius_nm = 200000;
    check("rounded", board);
    board = fixture();
    board.pads[0].shape = Shape::Circle;
    board.pads[0].diagonal = true;
    board.strokes.push_back({"GND", "*", {5 * mm, 5 * mm}, {5 * mm, 5 * mm}, 300000, 0, true});
    check("plated", board);
    check("rail", rail());
    std::fputs("assert total == 28\nprint(total, 'live pad comparisons passed')\n", python);
    REQUIRE(pclose(python) == 0);
}
} // namespace

int main(int argc, char** argv) {
    thermals();
    islands();
    obstacles();
    priorities();
    invalid_inputs();
    if (argc == 2 && std::string_view(argv[1]) == "--live") live();
    std::cout << "5 zone suites passed\n";
}
#endif
