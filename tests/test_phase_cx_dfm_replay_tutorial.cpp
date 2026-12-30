// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/build_replay_callouts.hpp"
#include "kr/enclosure_process_dfm.hpp"
#include "kr/input_sha256.hpp"
#include "kr/milestone_tutorial_engine.hpp"
#include "../src/strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using namespace kr;
struct Files {
    fs::path dir = fs::temp_directory_path() / ("hr-tests-" + std::to_string(std::random_device{}()));
    Files() { REQUIRE(fs::create_directory(dir)); }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};
void write(const fs::path &path, const std::string &data) {
    std::ofstream f(path, std::ios::binary);
    f << data;
    f.close();
    REQUIRE(f.good());
}
void valid_json(const std::string &s) {
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(s).parse(value, error));
}

namespace enclosure {
using namespace dfm;
std::size_t count(const Report &r, const std::string &code) {
    return std::count_if(r.findings.begin(), r.findings.end(), [&](const auto &f) { return f.code == code; });
}
Finding finding(const Report &r, const std::string &code) {
    auto it =
        std::find_if(r.findings.begin(), r.findings.end(), [&](const auto &f) { return f.code == code; });
    REQUIRE(it != r.findings.end());
    return *it;
}
Part stock() {
    Part p;
    p.wall_mm = 2;
    p.draft_deg = 2;
    p.bend_mm = p.relief_mm = 2;
    p.bosses = {{"B", 6, 3}};
    p.fasteners = {{"H", 4, 3, 6, 7}};
    p.end_mill_cutter_radius_mm = 1;
    p.upright_pocket = {{{3, 4}, 1}, {{5, 8}, 2}};
    p.plate = Plate{{0, 0}, {20, 20}, {}, {{{10, 10}, {9, 9, 9, 9}}}};
    return p;
}

TEST_CASE("911 process-specific limits reject undersize, draft, bend and fastener errors") {
    REQUIRE(rules().size() == 7);
    for (auto &rule : rules()) {
        auto p = stock();
        CHECK(audit(rule.process, p).ok());
        p.wall_mm = rule.wall_mm - .001;
        p.bosses = {{"B\"\n", 4, 3.99}};
        p.fasteners = {{"M", 3, 3, 6, 6}};
        p.overhang_deg = 89;
        p.draft_deg = p.bend_mm = p.relief_mm = 0;
        auto r = audit(rule.process, p);
        CHECK_FALSE(r.ok());
        for (auto code : {"wall", "boss-od", "boss-id", "mount", "head"})
            CHECK(count(r, code) == 1);
        CHECK(count(r, "bend") == std::size_t(rule.process == Process::SheetMetal));
        CHECK(count(r, "relief") == std::size_t(rule.process == Process::SheetMetal));
        CHECK(count(r, "draft") ==
              std::size_t(rule.process == Process::Silicone || rule.process == Process::InjectionMolding));
        CHECK(count(r, "overhang") ==
              std::size_t(rule.process == Process::FDM || rule.process == Process::SLA));
        valid_json(r.json());
        CHECK(r.json() == audit(rule.process, p).json());
    }
    auto p = stock();
    p.wall_mm = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS(audit(Process::CNC, p));
}

TEST_CASE("911 every upright corner and every full-plate ray includes cutter radius") {
    auto p = stock();
    p.upright_pocket = {{{1.234, 5.678}, 0}, {{6, 7}, .999}, {{8, 9}, 1}};
    auto r = audit(Process::CNC, p);
    REQUIRE(count(r, "corner") == 2);
    auto f = finding(r, "corner");
    CHECK(f.severity == Severity::Error);
    CHECK(f.xyz_mm == EnclosurePoint{1.234, 5.678, 0});
    CHECK(f.required == 1);
    CHECK(f.actual == 0);
    p.end_mill_cutter_radius_mm = 0;
    p.plate.reset();
    r = audit(Process::CNC, p);
    CHECK_FALSE(r.ok());
    CHECK(count(r, "corner") == 1);
    CHECK(count(r, "missing-plate") == 1);
    p = stock();
    auto &walls = p.plate->walls_and_bosses;
    walls["east"] = {Vec2{17, 10.6}, Vec2{18, 12}};
    walls["west"] = {Vec2{1, 9}, Vec2{2, 11}};
    walls["north"] = {Vec2{9, 15}, Vec2{11, 16}};
    walls["south"] = {Vec2{9, 3}, Vec2{11, 5}};
    r = audit(Process::CNC, p);
    REQUIRE(count(r, "tool-ray") == 4);
    CHECK(r.findings[0].feature == "east+X");
    CHECK(std::abs(r.findings[0].actual - 6.2) < 1e-10);
    CHECK(r.findings[1].feature == "west-X");
    CHECK(r.findings[2].feature == "north+Y");
    CHECK(r.findings[3].feature == "south-Y");
    p.plate->probes[0].travel_mm = {6, 7, 4, 4};
    CHECK(audit(Process::CNC, p).ok());
    p.plate->probes[0].xy_mm.x = 19.5;
    CHECK_FALSE(audit(Process::CNC, p).ok());
}

EnclosureBounds bounds(double x, double y, double z, double a, double b, double c) {
    return {EnclosurePoint{x, y, z}, EnclosurePoint{a, b, c}};
}
// Write six outward-wound faces per solid. Shell and loop references precede
// the point records, with an unrelated datum well outside the cavity.
std::string housing_step(bool with_void = false) {
    std::ostringstream out;
    out << R"(ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('machined datums'),'2;1');
FILE_NAME('fixture.step','2026-01-01T00:00:00',(''),(''),'','','');
FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));
ENDSEC;
DATA;
#1=(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.));
#2=CARTESIAN_POINT('ignore; #3',(999.,999.,999.));
/* #3 = CARTESIAN_POINT('CAVITY',(1.,1.,1.)); */
)";
    out << std::showpoint;
    int n = 100;
    auto solid = [&](const std::string &name, EnclosureBounds b) {
        if (!name.empty()) out << '#' << n << " = FACETED_BREP('" << name << "',#" << n + 1 << ");\n";
        out << '#' << n + 1 << "=CLOSED_SHELL('',(";
        for (int i = 0; i < 6; ++i)
            out << (i ? ",#" : "#") << n + 2 + i;
        out << "));\n";
        constexpr int loops[][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4},
                                    {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
        for (int i = 0; i < 6; ++i) {
            out << '#' << n + 2 + i << "=FACE_SURFACE('',(#" << n + 8 + i << "),#" << n + 30 + i
                << ",.T.);\n";
            out << '#' << n + 30 + i << "=PLANE('',#" << n + 40 + i << ");\n";
            out << '#' << n + 40 + i << "=AXIS2_PLACEMENT_3D('',#" << n + 20 + loops[i][0] << ",#"
                << n + 50 + i << ",$);\n";
            constexpr const char *normals[] = {"0.,0.,-1.", "0.,0.,1.",  "0.,-1.,0.",
                                               "1.,0.,0.",  "-1.,0.,0.", "0.,1.,0."};
            out << '#' << n + 50 + i << "=DIRECTION('',(" << normals[i] << "));\n";
            out << '#' << n + 8 + i << "=FACE_OUTER_BOUND('',#" << n + 14 + i << ",.T.);\n";
            out << '#' << n + 14 + i << "=POLY_LOOP('',(";
            for (int k = 0; k < 4; ++k)
                out << (k ? ",#" : "#") << n + 20 + loops[i][k];
            out << "));\n";
        }
        for (int i = 0; i < 8; ++i)
            out << '#' << n + 20 + i << "=CARTESIAN_POINT('',(" << b[i & 1][0] << "," << b[(i >> 1) & 1][1]
                << "," << b[(i >> 2) & 1][2] << "));\n";
        n += 100;
    };
    if (with_void) {
        out << "#3=BREP_WITH_VOIDS('Shell',#101,(#4));\n#4=ORIENTED_CLOSED_SHELL('',*,#201,.F.);\n";
        solid("", bounds(-2, -2, -2, 62, 42, 14));
        solid("", bounds(0, 0, 0, 60, 40, 12));
    } else
        solid("Inside", bounds(0, 0, 0, 60, 40, 12));
    solid("PORT:J1", bounds(-1, 14, 4, 1, 20, 8));
    solid("BOSS:H1", bounds(4, 4, 0, 6, 6, 2));
    solid("BLOCK:rib", bounds(20, 10, 9, 23, 30, 12));
    return out.str() + "ENDSEC;\nEND-ISO-10303-21;\n";
}
TEST_CASE("911 frozen ASCII STEP datums catch port, hole, board, obstruction and component drift") {
    Files tmp;
    auto path = tmp.dir / "fixture.step";
    write(path, housing_step());
    std::ifstream file(path);
    std::string text{std::istreambuf_iterator<char>(file), {}};
    auto h = read_step(text, {{"Inside", "CAVITY"}});
    CHECK(read_step(housing_step(true)).cavity == h.cavity);
    auto unsupported = text;
    unsupported.replace(unsupported.find("POLY_LOOP"), 9, "UNSUPPORTED");
    CHECK_THROWS(read_step(unsupported, {{"Inside", "CAVITY"}}));
    Revision b;
    b.board = bounds(1, 1, 2, 59, 39, 3.6);
    b.holes["H1"] = {5, 5};
    b.components["C1"] = bounds(21, 12, 3.6, 22, 16, 9);
    b.connectors["J1"] = bounds(-1, 15, 5, 1, 19, 7);
    CHECK(drift(h, b).ok());
    b.connectors["J1"] = bounds(-1, 16.237, 5, 1, 20.237, 7);
    b.components["C1"][1][2] = 12.007;
    b.holes["H1"].x += .004;
    b.board[1][0] = 60.02;
    auto r = drift(h, b);
    CHECK_FALSE(r.ok());
    CHECK(std::abs(finding(r, "port-offset").actual - 1.237) < 1e-10);
    CHECK(std::abs(finding(r, "port-fit").actual - .237) < 1e-10);
    CHECK(std::abs(finding(r, "z-clash").actual - .007) < 1e-10);
    CHECK(std::abs(finding(r, "hole-offset").actual - .004) < 1e-10);
    CHECK(std::abs(finding(r, "x-clash").actual - .02) < 1e-10);
    CHECK(finding(r, "interference").feature == "C1/rib");
    CHECK(r.text().find("J1") != std::string::npos);
    valid_json(r.json());
    CHECK(count(drift(h, b, .005), "hole-offset") == 0);
    b.connectors["J2"] = b.connectors.at("J1");
    b.connectors.erase("J1");
    b.holes = {{"H2", {2, 2}}};
    r = drift(h, b);
    for (auto code : {"missing-hole", "missing-boss", "missing-connector", "missing-port"})
        CHECK(count(r, code) == 1);
    CHECK_THROWS(read_step(text));
    text.replace(text.find(".MILLI."), 7, "$");
    CHECK_THROWS(read_step(text, {{"Inside", "CAVITY"}}));
    CHECK_THROWS(read_step("bad file"));
    CHECK_THROWS(read_step("/*"));
}

TEST_CASE("911 AP203 bounded solid follows topology and ignores plane origins") {
    auto h = read_step(R"(ISO-10303-21;
HEADER; FILE_SCHEMA(('CONFIG_CONTROL_DESIGN')); ENDSEC; DATA;
#1=MANIFOLD_SOLID_BREP('CAVITY',#2);
#2=CLOSED_SHELL('',(#3));
#3=ADVANCED_FACE('',(#4),#5,.T.);
#4=FACE_BOUND('',#6,.T.);
#5=PLANE('',#20);
#6=EDGE_LOOP('',(#7));
#7=ORIENTED_EDGE('',*,*,#8,.T.);
#8=EDGE_CURVE('',#9,#10,#11,.T.);
#9=VERTEX_POINT('',#12); #10=VERTEX_POINT('',#13);
#11=LINE('',#20,#21);
#12=CARTESIAN_POINT('',(-1.E+0,-2.,-3.));
#13=CARTESIAN_POINT('',(5.,6.,7.));
#14=CARTESIAN_POINT('PORT:J''1',(1.,2.,3.));
#15=CARTESIAN_POINT('PORT:J''1',(2.,3.,4.));
#20=CARTESIAN_POINT('',(50.,60.,70.));
ENDSEC; END-ISO-10303-21;)");
    CHECK(h.cavity == bounds(-1, -2, -3, 5, 6, 7));
    CHECK(h.ports.at("J'1") == bounds(1, 2, 3, 2, 3, 4));
}
} // namespace enclosure

using namespace replay;
Decision decision(Kind kind, std::vector<Entity> edits) {
    Decision d;
    d.kind = kind;
    d.x_nm = 120;
    d.y_nm = 100;
    d.region = {0, 0, 500, 500};
    d.rationale = "Minimise loop area";
    d.actor = "auto";
    d.phase = "layout";
    d.put = std::move(edits);
    return d;
}
TEST_CASE("912 scrub is immutable and downstream rejection is atomic") {
    Timeline t;
    CHECK_FALSE(t.undo());
    auto setup = decision(Kind::ConstraintUpdate, {});
    setup.clearance_nm = 10;
    REQUIRE(t.append(setup).empty());
    auto place = decision(Kind::PlacementBlock, {{"C", "V", Role::Pad, {10, 10, 20, 20}}});
    REQUIRE(t.append(place).empty());
    auto power = decision(Kind::PowerPour, {{"P", "G", Role::Pour, {40, 10, 80, 20}}});
    REQUIRE(t.append(power).empty());
    auto old = t.live();
    auto bytes = old->board.bytes();
    for (auto i : {0, 3, 2, 1, 0}) {
        auto preview = t.scrub(i);
        CHECK(t.live()->board_sha256 == input_sha256(bytes));
        CHECK(t.live()->board.bytes() == bytes);
        if (i) {
            CHECK(preview->callout->label() == "#" + std::to_string(i));
            CHECK(preview->callout->decision.x_nm == 120);
        } else
            CHECK(preview->board.entities.empty());
    }
    CHECK_THROWS(t.scrub(4));
    CHECK_THROWS(t.apply(4));
    CHECK_THROWS(t.revise(3, place));
    place.actor = "manual";
    place.kind = Kind::DecouplingMove;
    place.put[0].box = {25, 10, 35, 20};
    auto errors = t.revise(1, place);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().step_index == 2);
    CHECK(errors.front().first == "C");
    CHECK(errors.front().second == "P");
    CHECK(errors.front().required_nm == 10);
    CHECK(errors.front().actual_nm == 5);
    CHECK(t.live() == old);
    place.put[0].box = {20, 10, 30, 20};
    REQUIRE(t.revise(1, place).empty());
    auto edited = t.live();
    CHECK(edited->timeline_sha256 != old->timeline_sha256);
    CHECK(edited->board.entities.contains("P"));
    CHECK(edited->board.entities.at("C").box.x0 == 20);
    CHECK(t.undo());
    CHECK(t.live()->board.bytes() == bytes);
    CHECK(t.live()->timeline_sha256 == old->timeline_sha256);
    place.put[0].box = {35, 10, 45, 20};
    CHECK_FALSE(t.revise(1, place).empty());
    REQUIRE(t.redo());
    CHECK(t.live() == edited);
    t.apply(1);
    CHECK(t.size() == 1);
    CHECK(t.undo());
    CHECK(t.live() == edited);
    t.apply(0);
    CHECK(t.size() == 0);
    REQUIRE(t.append(setup).empty());
    CHECK_FALSE(t.redo());
    auto hash = t.live();
    setup.rationale += "!";
    CHECK(t.revise(0, setup).empty());
    CHECK(t.live()->board_sha256 == hash->board_sha256);
    CHECK(t.live()->timeline_sha256 != hash->timeline_sha256);
}
TEST_CASE("912 explicit and inferred connections survive replay, including vias") {
    for (bool explicit_link : {true, false}) {
        Timeline t;
        auto pads = decision(Kind::PlacementBlock, {{"A", "X", Role::Pad, {0, 0, 10, 10}},
                                                    {"B", "X", Role::Pad, {30, 0, 40, 10}, 1, 1}});
        auto route = decision(Kind::CriticalBusRoute, {{"wire", "X", Role::Track, {10, 0, 25, 10}},
                                                       {"via", "X", Role::Via, {25, 0, 30, 10}, 0, 1}});
        if (explicit_link) route.require_connected = {{"A", "B", "X"}};
        REQUIRE(t.append(pads).empty());
        REQUIRE(t.append(route).empty());
        auto before = t.live();
        pads.put[0].box = {-10, 0, 0, 10};
        auto issues = t.revise(0, pads);
        REQUIRE(issues.size() == 1);
        CHECK(issues[0].step_index == 1);
        CHECK(issues[0].reason == (explicit_link ? "open" : "lost connection"));
        CHECK(t.live() == before);
        route.put.pop_back();
        CHECK_FALSE(t.revise(1, route).empty());
        auto remove = decision(Kind::ConstraintUpdate, {});
        remove.erase = {"via"};
        CHECK_FALSE(t.append(remove).empty());
        auto added = decision(Kind::PlacementBlock, {{"third", "X", Role::Pad, {40, 40, 50, 50}}});
        CHECK_FALSE(t.append(added).empty());
        route.put.push_back({"via", "X", Role::Via, {25, 0, 30, 10}, 0, 1});
        route.put.push_back(added.put.front());
        CHECK_FALSE(t.revise(1, route).empty());
    }
}
TEST_CASE("912 exact diagonal clearance, invalid input and missing target") {
    replay::Board b;
    b.entities["a"] = {"a", "X", Role::Pad, {0, 0, 10, 10}};
    b.entities["b"] = {"b", "Y", Role::Pad, {13, 14, 20, 20}};
    b.clearance_nm = 5;
    CHECK(verify(b).empty());
    b.clearance_nm = 6;
    CHECK_FALSE(verify(b).empty());
    CHECK_THROWS(Timeline{b});
    b.clearance_nm = -1;
    b.entities["b"].box.x1 = std::numeric_limits<Nm>::max();
    CHECK(verify(b).size() == 2);
    Timeline t;
    auto orphan = decision(Kind::CriticalBusRoute, {});
    orphan.require_connected = {{"a", "b", "X"}};
    CHECK_FALSE(t.append(orphan).empty());
    auto body = decision(Kind::PlacementBlock, {{"body", "", Role::Body, {0, 0, 10, 10}}});
    REQUIRE(t.append(body).empty());
    auto erase = decision(Kind::PlacementBlock, {});
    erase.erase = {"body"};
    CHECK(t.append(erase).empty());
    auto d = decision(Kind::PlacementBlock, {b.entities.at("a")});
    d.put.push_back(d.put[0]);
    CHECK_FALSE(t.append(d).empty());
    d.put.clear();
    d.erase = {"absent"};
    CHECK_FALSE(t.append(d).empty());
    d.actor.clear();
    CHECK_FALSE(t.append(d).empty());
}

namespace milestones {
using namespace tutorial;
TEST_CASE("913 each board invariant gates exactly one milestone, including restart") {
    Files tmp;
    auto progress = tmp.dir / "progress.json";
    FirstBoard b;
    Engine e(Track::FirstBoard);
    CHECK_THROWS(e.save(tmp.dir / "absent" / "missing"));
    CHECK_THROWS(b.copper_svg());
    REQUIRE_FALSE(b.run_erc());
    REQUIRE_FALSE(b.run_drc());
    auto edit = [&](std::string_view label, auto change) {
        auto n = e.active();
        REQUIRE(e.prompt() == label);
        REQUIRE_FALSE(e.advance(b));
        change();
        REQUIRE(e.advance(b));
        REQUIRE(e.active() == n + 1);
        valid_json(e.state_json());
        e.save(progress);
        Engine fresh(Track::FirstBoard);
        REQUIRE(fresh.resume(progress, b));
        CHECK(fresh.active() == n + 1);
        CHECK(fresh.state_json() == e.state_json());
        e = fresh;
    };
    edit("Place", [&] {
        b.schematic["R1"] = {0, 0, {{"R1.1", true}, {"R1.2", false}}};
        b.schematic["C1"] = {4000000, 0, {{"C1.1", false}, {"C1.2", false}}};
    });
    edit("Wire", [&] {
        b.wires = {{"R1.1", "C1.1", "V"}};
        CHECK_FALSE(e.advance(b));
        b.wires.push_back({"R1.2", "C1.2", "G"});
    });
    edit("ERC", [&] {
        auto conflict = b;
        conflict.schematic["C1"].output["C1.1"] = true;
        CHECK_FALSE(conflict.run_erc());
        REQUIRE(b.run_erc());
    });
    auto &m = b.pcb.entities;
    edit("Update PCB", [&] {
        b.pcb.clearance_nm = 100000;
        m["R1.1"] = {"R1.1", "V", Role::Pad, {0, 0, 500000, 500000}};
        m["R1.2"] = {"R1.2", "G", Role::Pad, {0, 1000000, 500000, 1500000}};
        m["C1.1"] = {"C1.1", "V", Role::Pad, {4000000, 0, 4500000, 500000}};
        CHECK_FALSE(e.advance(b));
        m["C1.2"] = {"C1.2", "G", Role::Pad, {4000000, 1000000, 4500000, 1500000}};
    });
    edit("Route", [&] {
        m["v"] = {"v", "V", Role::Track, {500000, 0, 4000000, 200000}};
        CHECK_FALSE(e.advance(b));
        m["g"] = {"g", "G", Role::Track, {500000, 1000000, 4000000, 1200000}};
    });
    edit("Pour", [&] {
        m["z"] = {"z", "G", Role::Pour, {0, 0, 4500000, 2000000}};
        CHECK_FALSE(e.advance(b));
        CHECK_FALSE(b.run_drc());
        CHECK_THROWS(b.copper_svg());
        m["z"].box.y0 = 1100000;
        m["z"].net = "absent";
        CHECK_FALSE(e.advance(b));
        m["z"].net = "G";
    });
    edit("DRC", [&] { REQUIRE(b.run_drc()); });
    edit("3D Inspect", [&] {
        CHECK(b.inspect_3d().empty());
        b.models["R1"] = {{0, 0, 500000, 1500000}, 500000};
        b.models["C1"] = {{4000000, 0, 4500000, 1500000}, 1000000};
        CHECK(b.inspect_3d().size() == 16);
    });
    edit("Export", [&] {
        b.exported_artwork = tmp.dir / "copper.svg";
        write(b.exported_artwork, "incomplete");
        CHECK_FALSE(e.advance(b));
        write(b.exported_artwork, b.copper_svg());
    });
    CHECK(e.prompt().empty());
    CHECK_FALSE(e.advance(b));
    auto exact = e.state_json();
    auto bad = exact;
    bad[bad.find("sha256") + 9] = '!';
    write(progress, bad);
    CHECK_FALSE(e.resume(progress, b));
    CHECK(e.state_json() == exact);
    Engine fresh(Track::FirstBoard);
    write(progress, R"({"track":"board","active":9,"completed":[]})");
    CHECK_FALSE(fresh.resume(progress, b));
    write(progress, exact);
    CHECK_FALSE(fresh.resume(progress, FirstBoard{}));
    CHECK_FALSE(fresh.resume(progress, Spice{}));
    CHECK_FALSE(fresh.advance(Spice{}));
    FirstBoard reloaded;
    reloaded.schematic = b.schematic;
    reloaded.wires = b.wires;
    reloaded.pcb = b.pcb;
    reloaded.models = b.models;
    reloaded.exported_artwork = b.exported_artwork;
    CHECK_FALSE(fresh.resume(progress, reloaded));
    REQUIRE(reloaded.run_erc());
    REQUIRE(reloaded.run_drc());
    REQUIRE_FALSE(reloaded.inspect_3d().empty());
    Engine restored(Track::FirstBoard);
    REQUIRE(restored.resume(progress, reloaded));
    CHECK(restored.state_json() == exact);
    m["g"].box.x1 -= 10;
    CHECK_FALSE(fresh.resume(progress, b));
    CHECK(fresh.active() == 0);
    b.wires[0].a = "unknown";
    CHECK_FALSE(b.run_erc());
}
TEST_CASE("913 malformed and out-of-tolerance measurements cannot pass") {
    Spice s;
    s.deck = ".include unsafe";
    CHECK_THROWS(s.measure(tutorial::Probe::AC));
    CHECK_THROWS(crossing(Probe::AC, {{1, 1}, {2, .6}}));
    CHECK_THROWS(crossing(Probe::AC, {{1, .5}, {2, .6}}));
    CHECK_THROWS(crossing(Probe::Transient, {{1, std::numeric_limits<double>::infinity()}}));
    CHECK_THROWS(crossing(Probe::Transient, {{0, 0}, {.0004, 1}}));
    CHECK(std::abs(cutoff_hz() - 1591.54943091895) < 1e-8);
    CHECK(std::abs(tau_seconds() - 1e-4) < 1e-15);
}
TEST_CASE("913 live offline RC milestones require both independent traces") {
    if (!std::getenv("KR_TEST_NGSPICE")) SKIP("Set KR_TEST_NGSPICE=1 with ngspice installed");
    Files tmp;
    auto progress = tmp.dir / "rc.json";
    Engine e(Track::Spice);
    Spice s;
    CHECK_FALSE(e.advance(s));
    s.deck = rc_netlist();
    REQUIRE(e.advance(s));
    CHECK_FALSE(e.advance(s));
    auto f = s.measure(Probe::AC);
    CHECK(std::abs(f - cutoff_hz()) < .1);
    REQUIRE(e.advance(s));
    CHECK_FALSE(e.advance(s));
    auto tau = s.measure(Probe::Transient);
    CHECK(std::abs(tau - tau_seconds()) < 1e-8);
    std::cout << std::setprecision(12) << "RC cutoff " << f << " Hz, tau " << tau * 1e6 << " us\n";
    REQUIRE(e.advance(s));
    CHECK(e.prompt().empty());
    CHECK_FALSE(e.advance(s));
    e.save(progress);
    Engine fresh(Track::Spice);
    CHECK_FALSE(fresh.resume(progress, Spice{}));
    Spice repeated;
    repeated.deck = rc_netlist();
    CHECK(repeated.measure(Probe::AC) == f);
    CHECK_FALSE(fresh.resume(progress, repeated));
    CHECK(repeated.measure(Probe::Transient) == tau);
    CHECK(fresh.resume(progress, repeated));
    CHECK(fresh.active() == 3);
    s.deck += "* changed";
    CHECK_FALSE(fresh.resume(progress, s));
}
} // namespace milestones
} // namespace
