// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/library_mech_audit.hpp"
#include "kr/package_3d.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

namespace {
using namespace kr;

LibraryPart header() {
    LibraryPart p;
    p.symbol.lib_id = "Custom:Header";
    p.symbol.default_footprint = "Custom:Four";
    p.symbol.rectangles.emplace_back();
    p.symbol.polylines.emplace_back().pts_mm.emplace_back(3.14,-2.);
    REQUIRE(lookup_footprint_preset("PinHeader-1x4",p.footprint));
    for (int i = 1; i <= 4; ++i) {
        SchematicLibPin pin;
        pin.number = "0" + std::to_string(i);
        pin.name = "signal" + pin.number;
        p.symbol.pins.push_back(pin);
        p.pad_numbers.push_back(std::to_string(i));
    }
    return p;
}

TEST_CASE("Library edits preview each affected instance and require explicit save", "[item443]") {
    CHECK(workspace_tab_names.at(std::size_t(WorkspaceTab::ThreeD)) == "3D");
    CHECK(workspace_tab_names.at(std::size_t(WorkspaceTab::Symbol)) == "Symbol");
    CHECK(workspace_tab_names.at(std::size_t(WorkspaceTab::Footprint)) == "Footprint");
    CHECK(workspace_tab_names.at(std::size_t(WorkspaceTab::Mech)) == "Mech");
    LibraryPartEditor editor(header());
    std::vector<SchematicSymbol> instances(4);
    for (std::size_t i = 0; i < instances.size(); ++i) {
        auto& s = instances[i];
        s.reference = "J" + std::to_string(i+1);
        s.lib_id = i < 2 ? "Custom:Header" : "Other:Header";
        s.footprint = i == 0 ? "" : i == 2 ? "Custom:Four" : "Other:Four";
    }
    CHECK_FALSE(editor.undo());
    CHECK(editor.preview(instances).empty());
    auto part = editor.part();
    part.symbol.pins.front().name = "input \"quoted\"\n\\";
    part.symbol.pins.front().at_x_mm = 0.12345678912345678;
    editor.edit(part);
    auto impact = editor.preview(instances);
    REQUIRE(impact.size() == 2);
    CHECK(impact[1].pins == std::vector<std::string>{"01"});
    CHECK(impact.front().pads.empty());
    auto old = editor.footprint();
    part.footprint.pitch_nm = 2500000;
    part.symbol.pins[1].number = "A02";
    std::swap(part.pad_numbers[0],part.pad_numbers[1]);
    editor.edit(part);
    CHECK(editor.footprint().pads.front().x_nm != old.pads.front().x_nm);
    impact = editor.preview(instances);
    REQUIRE(impact.size() == 3);
    CHECK(impact[0].pins == std::vector<std::string>{"01","02","A02"});
    CHECK(impact[0].pads.size() == 4);
    CHECK(impact[1].pads.empty());
    CHECK(impact[2].instance.reference == "J3");
    CHECK(impact[2].pins.empty());
    CHECK(impact[2].pads == impact[0].pads);

    std::stringstream library;
    CHECK_FALSE(editor.save(LibrarySave::Automatic,library));
    CHECK(library.str().empty());
    std::ostream broken(nullptr);
    CHECK_FALSE(editor.save(LibrarySave::Explicit,broken));
    CHECK(editor.preview(instances).size() == 3);
    REQUIRE(editor.save(LibrarySave::Explicit,library));
    const auto approved = library.str();
    CHECK(editor.preview(instances).empty());
    REQUIRE(editor.undo());
    CHECK(editor.part().pad_numbers.front() == "1");
    CHECK(editor.preview(instances).size() == 3);
    REQUIRE(editor.redo());
    CHECK_FALSE(editor.redo());
    REQUIRE(editor.undo());
    CHECK_FALSE(editor.save(LibrarySave::Automatic,library));
    CHECK(library.str() == approved);
    auto loaded = LibraryPartEditor::reload(library);
    CHECK(loaded.part().pad_numbers == part.pad_numbers);
    CHECK(loaded.part().symbol.pins[0].number == "01");
    CHECK(loaded.part().symbol.pins[1].number == "A02");
    CHECK(loaded.part().symbol.pins[0].name == part.symbol.pins[0].name);
    CHECK(loaded.footprint().spec.pitch_nm == 2500000);
    std::ostringstream resaved;
    REQUIRE(loaded.save(LibrarySave::Explicit,resaved));
    CHECK(resaved.str() == approved);
    editor.edit(header());
    CHECK_FALSE(editor.redo());
}

TEST_CASE("Broken or unmapped library edits preserve history", "[item443]") {
    LibraryPartEditor editor(header());
    auto bad = editor.part();
    bad.pad_numbers[1] = "02";
    CHECK_THROWS_AS(editor.edit(bad),std::invalid_argument);
    bad = editor.part();
    bad.symbol.pins[1].number = "01";
    CHECK_THROWS_AS(editor.edit(bad),std::invalid_argument);
    bad = editor.part();
    bad.pad_numbers.pop_back();
    CHECK_THROWS_AS(editor.edit(bad),std::invalid_argument);
    CHECK_FALSE(editor.undo());
    std::stringstream truncated("HR-PART-1\n\"Custom:Header\"\n");
    CHECK_THROWS_AS(LibraryPartEditor::reload(truncated),std::invalid_argument);
}

MechBody box(MechGroup group, double x = 2, double y = 2, double z = 2) {
    MechBody b;
    b.group = group;
    b.vertices = {{0,0,0},{x,0,0},{x,y,0},{0,y,0},{0,0,z},{x,0,z},{x,y,z},{0,y,z}};
    b.faces = {{0,3,2,1},{4,5,6,7},{0,1,5,4},{1,2,6,5},{2,3,7,6},{3,0,4,7}};
    return b;
}

MechAssembly fixture() {
    MechAssembly a;
    a.bodies = {box(MechGroup::PCB),box(MechGroup::Enclosure)};
    a.enclosure.translation.x = 3;
    return a;
}

const MechLimits limits{0.5,1.,90.,{0,0,1},{}};

TEST_CASE("Assembly clearance gives closest faces, Euclidean gaps and signed penetration", "[item443]") {
    auto a = fixture();
    auto report = audit_mech(a,limits);
    REQUIRE(report.status == MechStatus::Pass);
    REQUIRE(report.closest);
    CHECK(report.closest->measured == 1);
    CHECK(report.closest->first.face == 3);
    CHECK(report.closest->second.face == 5);
    a.enclosure.translation = {5,6,2};
    CHECK(audit_mech(a,limits).closest.value().measured == 5);
    a.enclosure.translation = {2.25,0,0};
    report = audit_mech(a,limits);
    CHECK(report.status == MechStatus::Fail);
    CHECK(report.closest->measured == .25);
    a.enclosure.translation.x = 2;
    CHECK(audit_mech(a,limits).closest.value().measured == 0);
    a.enclosure.translation.x = 1.75;
    a.visible[std::size_t(MechGroup::Enclosure)] = false;
    a.bodies[0].visible = false;
    CHECK_FALSE(a.shown(0));
    CHECK_FALSE(a.shown(1));
    report = audit_mech(a,limits);
    CHECK(report.status == MechStatus::Fail);
    CHECK(report.closest->measured == -.25);
    CHECK(report.closest->first.face == 3);
    CHECK(report.closest->second.face == 5);
    a.enclosure.translation.x = -1.75;
    CHECK(audit_mech(a,limits).closest.value().measured == -.25);
    a.bodies[1] = box(MechGroup::Enclosure,1,1,1);
    a.enclosure.translation = {.5,.5,.5};
    CHECK(audit_mech(a,limits).closest.value().measured == -1.5);
}

TEST_CASE("Body, board and gizmo poses compose without changing separation", "[item443]") {
    auto a = fixture();
    a.enclosure.degrees.z = 45;
    a.enclosure.translation.x = 4;
    const double gap = 2-std::sqrt(2.);
    REQUIRE(std::abs(audit_mech(a,limits).closest.value().measured-gap) < 1e-12);
    a.orientation.degrees = {10,75,20};
    a.orientation.translation = {10,-30,7};
    CHECK(std::abs(audit_mech(a,limits).closest.value().measured-gap) < 1e-12);
    a = fixture();
    a.board.degrees.z = 90;
    a.board.translation.x = 2;
    for (auto g : {MechGroup::Cells,MechGroup::Switches,MechGroup::Connectors}) {
        auto b = box(g);
        b.pose.translation.y = -1.5;
        a.bodies.push_back(b);
        CHECK(a.shown(a.bodies.size()-1));
        a.visible[std::size_t(g)] = false;
        CHECK_FALSE(a.shown(a.bodies.size()-1));
    }
    const auto report = audit_mech(a,limits);
    CHECK(report.status == MechStatus::Fail);
    CHECK(report.closest->first.body == 2);
    CHECK(std::abs(report.closest->measured+.5) < 1e-12);
    CHECK(std::count_if(report.findings.begin(),report.findings.end(),[](auto f) {
        return f.check == MechCheck::Clearance && f.status == MechStatus::Fail;
    }) == 3);
}

TEST_CASE("Print failures identify walls and rotated unsupported faces", "[item443]") {
    auto a = fixture();
    a.bodies[1] = box(MechGroup::Enclosure,.75);
    auto l = limits;
    l.overhang_deg = 45;
    l.build_plate_mm = 0;
    auto report = audit_mech(a,l);
    REQUIRE(report.status == MechStatus::Fail);
    REQUIRE(std::any_of(report.findings.begin(),report.findings.end(),[](auto f) {
        return f.check == MechCheck::Wall && f.status == MechStatus::Fail &&
               f.first.face == 3 && f.second.face == 5 && f.measured == .75 && f.limit == 1;
    }));
    l.wall_mm = .75;
    CHECK(audit_mech(a,l).status == MechStatus::Pass);
    a.orientation.degrees.x = 60;
    report = audit_mech(a,l);
    CHECK(report.status == MechStatus::Fail);
    CHECK(std::any_of(report.findings.begin(),report.findings.end(),[](auto f) {
        return f.check == MechCheck::Overhang && f.status == MechStatus::Fail &&
               f.first.face == 2 && std::abs(f.measured-60) < 1e-10 && f.limit == 45;
    }));
    l.build_direction = {0,-std::sqrt(3.),1};
    CHECK(audit_mech(a,l).status == MechStatus::Pass);
}

TEST_CASE("Missing, open, degenerate and invalid geometry cannot pass", "[item443]") {
    auto a = fixture();
    auto& b = a.bodies.emplace_back(box(MechGroup::Connectors));
    b.visible = false;
    SECTION("explicitly incomplete") { b.complete = false; }
    SECTION("missing mesh") { b.vertices.clear(); b.faces.clear(); }
    SECTION("known interference still reported") {
        b.complete = false;
        a.enclosure.translation.x = 1;
        auto report = audit_mech(a,limits);
        CHECK(report.status == MechStatus::Unknown);
        REQUIRE(report.closest);
        CHECK(report.closest->status == MechStatus::Fail);
        CHECK(report.closest->measured == -1);
    }
    SECTION("open mesh") { b.faces.pop_back(); }
    SECTION("missing vertex") { b.faces[1][0] = 999; }
    SECTION("bad winding") { std::reverse(b.faces[0].begin(),b.faces[0].end()); }
    SECTION("degenerate face") { b.faces[1][1] = b.faces[1][0]; }
    SECTION("short loop") { b.faces[3].resize(2); }
    SECTION("warped face") { b.vertices[0].z = .15; }
    SECTION("nonfinite pose") { b.pose.degrees.y = std::numeric_limits<double>::infinity(); }
    SECTION("unused points") { b.vertices.emplace_back(); }
    SECTION("flat") { b = box(MechGroup::Cells,1,1,0); }
    SECTION("missing assembly side") {
        a.bodies.resize(1);
        CHECK(audit_mech(a,limits).status == MechStatus::Unknown);
        return;
    }
    SECTION("components without a PCB") {
        a.bodies[0].group = MechGroup::Switches;
        CHECK(audit_mech(a,limits).status == MechStatus::Unknown);
        return;
    }
    SECTION("missing build direction") {
        auto l = limits;
        l.build_direction = {};
        CHECK(audit_mech(a,l).status == MechStatus::Unknown);
        return;
    }
    const auto report = audit_mech(a,limits);
    CHECK(report.status == MechStatus::Unknown);
    CHECK(report.unknown_bodies == std::vector<std::size_t>{2});
}

TEST_CASE("Flat STEP assemblies preserve each solid and reject partial imports", "[item443]") {
    FootprintSpec spec;
    REQUIRE(lookup_footprint_preset("0603",spec));
    auto step = generate_package_3d(generate_footprint(spec)).step;
    auto pcb = load_mech_step(step,"R1",MechGroup::PCB);
    REQUIRE(pcb.size() > 1);
    MechAssembly a;
    a.bodies = pcb;
    a.enclosure.translation = {0,0,5};
    SECTION("one complete assembly on each side") {
        auto walls = load_mech_step(step,"lid",MechGroup::Enclosure);
        a.bodies.insert(a.bodies.end(),walls.begin(),walls.end());
        auto l = limits;
        l.wall_mm = .00001;
        const auto report = audit_mech(a,l);
        CHECK(report.unknown_bodies.empty());
        REQUIRE(report.status == MechStatus::Pass);
        CHECK(std::abs(report.closest.value().measured-(5.-spec.body_height_nm/1e6)) < 1e-8);
        return;
    }
    SECTION("truncated") { step.resize(step.size()/2); }
    SECTION("missing shell") { step.replace(step.find("CLOSED_SHELL"),12,"OPEN_SHELL"); }
    SECTION("unknown units") { step.replace(step.find(".MILLI."),7,".CENTI."); }
    SECTION("lost face bound") { step.replace(step.find("FACE_OUTER_BOUND"),16,"MISSING"); }
    SECTION("bad point") { step.replace(step.find("0.,0.,0."),8,"nan,0.,0."); }
    SECTION("broken reference") {
        const auto index = step.find("VERTEX_POINT('',#");
        step.insert(index+17,"99999");
    }
    auto walls = load_mech_step(step,"bad",MechGroup::Enclosure);
    REQUIRE(walls.size() == 1);
    CHECK_FALSE(walls.front().complete);
    a.bodies.push_back(walls.front());
    CHECK(audit_mech(a,limits).status == MechStatus::Unknown);
}

}  // namespace
