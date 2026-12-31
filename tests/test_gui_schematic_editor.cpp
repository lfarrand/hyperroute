// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_schematic_editor.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <random>

namespace {
using namespace kr;
using Editor = GuiSchematicEditor;
using Tool = Editor::Tool;
using Kind = Editor::Kind;
using Point = Editor::Point;
namespace fs = std::filesystem;

struct Workspace {
    fs::path dir = fs::temp_directory_path() / ("kr-sch-" + std::to_string(std::random_device{}()));
    fs::path file = dir / "audio.kicad_sch";
    Editor e;
    Workspace() { REQUIRE(fs::create_directory(dir)); }
    ~Workspace() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
    void place(const std::string& name, Point p) {
        e.choose(name);
        e.click(p);
    }
    void wire(Point a, Point b) {
        e.activate(Tool::Wire);
        e.click(a);
        e.click(b);
    }
    void circuit() {
        place("Device:R", {50.8, 50.8});
        place("Device:C", {63.5, 50.8});
        place("Device:LED", {57.15, 63.5});
        wire({50.8, 46.99}, {63.5, 46.99});
        wire({50.8, 54.61}, {63.5, 54.61});
        wire({53.34, 63.5}, {53.34, 54.61});
        wire({60.96, 63.5}, {68.58, 63.5});
        wire({68.58, 63.5}, {68.58, 46.99});
        wire({68.58, 46.99}, {63.5, 46.99});
        place("power:GND", {50.8, 54.61});
        place("power:+5V", {50.8, 46.99});
        place("power:PWR_FLAG", {63.5, 46.99});
        place("power:PWR_FLAG", {63.5, 54.61});
    }
    void history() {
        const auto after = e.document().files();
        e.undo();
        CHECK(e.document().files() != after);
        e.redo();
        CHECK(e.document().files() == after);
    }
};

TEST_CASE_METHOD(Workspace, "Built-in symbols have their own library identity on Unicode paths", "[gui_schematic_editor]") {
    place("Device:R", {50.8, 50.8});
    const auto target = dir / u8"\u96fb\u8def.kicad_sch";
    e.save_as(target);
    e.open(target);
    REQUIRE(e.objects().size() == 1);
    CHECK(e.objects().front().reference == "R1");
    const auto& contents = e.document().files().begin()->second;
    CHECK(contents.find("Device:R") != std::string::npos);
    CHECK(contents.find("HyperRoute:R") == std::string::npos);
}

TEST_CASE_METHOD(Workspace, "Schematic palette creates named, rotated and mirrored parts", "[gui_schematic_editor]") {
    CHECK_FALSE(e.dirty());
    CHECK(e.document().files().begin()->second.find("20260306") != std::string::npos);
    CHECK(e.library().size() == 30);
    std::vector<std::string> names;
    for (const auto& [id, part] : e.library()) names.push_back(id);
    for (const auto& id : names) {
        INFO(id);
        e.choose(id);
        CHECK_FALSE(e.ghost().pins.empty());
        CHECK(e.ghost().issues.empty());
    }
    e.choose("Device:R");
    e.rotate();
    e.mirror('y');
    e.click({25.4, 25.4});
    REQUIRE(e.objects().size() == 1);
    CHECK(e.objects()[0].reference == "R1");
    CHECK(e.objects()[0].angle == 90);
    CHECK(e.objects()[0].mirror == "y");
    CHECK(std::abs(e.sheet().pins.at(0).contact.x - 29.21) < 1e-6);
    e.click({50.8, 25.4});
    CHECK(e.objects().back().reference == "R2");
    history();
    e.activate(Tool::Select);
    e.click({25.4, 25.4});
    REQUIRE(e.selected());
    auto item = *e.selected();
    item.reference = "R8";
    item.value = "4k7";
    item.footprint = "My:R";
    item.datasheet = "resistor.pdf";
    item.a = {38.1, 38.1};
    e.edit(item);
    REQUIRE(e.selected());
    CHECK(e.selected()->reference == "R8");
    CHECK(e.selected()->footprint == "My:R");
    CHECK(e.selected()->value == "4k7");
    CHECK(e.selected()->datasheet == "resistor.pdf");
    CHECK(e.sheet().pins.at(0).reference == "R8");
    e.mirror('y');
    CHECK(e.selected()->mirror.empty());
    e.rotate();
    CHECK(e.selected()->angle == 180);
    history();
    e.select_box({20, 20}, {60, 40});
    REQUIRE(e.selection().size() == 2);
    e.move({1.3, 2.4});
    CHECK(std::abs(e.objects()[0].a.x - 39.37) < 1e-6);
    history();
    e.select_box({20, 20}, {60, 50});
    e.erase();
    CHECK(e.objects().empty());
    history();
    e.new_schematic();
    CHECK_FALSE(e.dirty());
    CHECK_FALSE(e.document().preview_undo());
}

TEST_CASE_METHOD(Workspace, "Transformed pin contacts and extracted nets agree", "[gui_schematic_editor]") {
    e.choose("Device:R");
    e.rotate();
    e.mirror('y');
    e.click({25.4, 25.4});
    e.activate(Tool::Label);
    e.label = "NODE1";
    e.click({29.21, 25.4});
    e.click({21.59, 25.4});
    e.save_as(file);
    e.open(file);
    REQUIRE(e.netlist().components.size() == 1);
    const auto& pins = e.netlist().components[0].pins;
    REQUIRE(pins.size() == 2);
    CHECK(pins[0].net_name == "/NODE1");
    CHECK(pins[1].net_name == "/NODE2");
    e.activate(Tool::Select);
    e.click({25.4, 25.4});
    REQUIRE(e.selected());
    REQUIRE(e.selected()->kind == Kind::Symbol);
    e.mirror('x');
    REQUIRE(e.selected());
    CHECK(e.selected()->mirror.empty());
    CHECK(e.selected()->angle == 270);
    e.set_grid(0.635);
    CHECK(std::abs(e.snap_target({10.9, 10.9}).at.x - 10.795) < 1e-6);
    e.set_grid(0.254);
    CHECK(std::abs(e.snap_target({10.9, 10.9}).at.x - 10.922) < 1e-6);
    REQUIRE_THROWS(e.set_grid(0));
}

TEST_CASE_METHOD(Workspace, "Snaps, corner posture and T connections use one gesture", "[gui_schematic_editor]") {
    place("Device:R", {50.8, 50.8});
    e.set_grid(2.54);
    CHECK(e.snap_target({50.9, 47.1}).name == "Pin R1.1");
    e.activate(Tool::Wire);
    e.click({50.9, 47.1});
    const Point end{63.5, 38.1};
    auto line = e.route(end);
    REQUIRE(line.size() == 3);
    CHECK(line[1].y == line[0].y);
    e.flip_corner();
    CHECK(e.route(end)[1].x == line[0].x);
    e.diagonal = true;
    const auto diagonal = e.route(end)[1] - line[0];
    CHECK(std::abs(std::abs(diagonal.x) - std::abs(diagonal.y)) < 1e-6);
    e.diagonal = false;
    e.click(end);
    CHECK(e.objects().size() == 3);
    CHECK(e.snap_target({63.45, 38.2}).contact == Editor::Contact::Wire);
    history();
    wire({55.88, 25.4}, {55.88, 38.1});
    CHECK(e.objects().size() == 5);
    CHECK(e.objects().back().kind == Kind::Junction);
    e.undo();
    CHECK(e.objects().size() == 3);
    e.redo();
    e.activate(Tool::Select);
    e.click({55.88, 38.1});
    REQUIRE(e.selected());
    CHECK(e.selected()->kind == Kind::Junction);
    e.erase();
    history();
    e.click({50.8, 50.8});
    e.move({2.54, 0});
    CHECK(e.snap_target({53.34, 46.99}).contact == Editor::Contact::Pin);
    history();
    e.activate(Tool::Bus);
    e.click({10.16, 10.16});
    e.click({25.4, 10.16});
    history();
    e.click({15.24, 10.16});
    REQUIRE(e.selected());
    auto bus = *e.selected();
    REQUIRE(bus.kind == Kind::Bus);
    bus.width = 0.4;
    bus.b.x = 30.48;
    e.edit(bus);
    CHECK(e.selected()->width == 0.4);
    history();
    e.click({15.24, 10.16});
    e.rotate();
    e.mirror('x');
    REQUIRE(e.selected());
    CHECK(e.selected()->b.y > e.selected()->a.y);
    e.erase();
    history();
}

TEST_CASE_METHOD(Workspace, "Label orientation, scope and markers are editable", "[gui_schematic_editor]") {
    e.label = "DATA0";
    double y = 25.4;
    for (auto tool : {Tool::Label, Tool::Global, Tool::Hierarchical, Tool::Junction, Tool::NoConnect}) {
        e.activate(tool);
        e.rotate();
        e.click({25.4, y});
        history();
        e.click({25.4, y});
        REQUIRE(e.selected());
        if (e.selected()->kind == Kind::Label) {
            CHECK(e.selected()->label == tool);
            CHECK(e.selected()->angle == 90);
            auto item = *e.selected();
            item.value = "CLOCK";
            item.label = Tool::Global;
            item.angle = 180;
            e.edit(item);
            CHECK(e.selected()->value == "CLOCK");
            CHECK(e.selected()->label == Tool::Global);
            history();
            e.click({25.4, y});
        }
        e.move({2.5, 0});
        history();
        e.click({27.94, y});
        e.erase();
        CHECK(e.objects().empty());
        history();
        y += 12.7;
    }
    CHECK(e.label == "DATA3");
    e.activate(Tool::Label);
    e.label = "BUS09";
    e.click({0, 0});
    CHECK(e.label == "BUS10");
}

TEST_CASE_METHOD(Workspace, "Save and reopen preserve every connected component pin", "[gui_schematic_editor]") {
    circuit();
    REQUIRE(e.dirty());
    REQUIRE_THROWS(e.save());
    e.save_as(file);
    CHECK_FALSE(e.dirty());
    CHECK(e.document().files().contains("audio.kicad_sch"));
    CHECK(e.viewer().current().file == "audio.kicad_sch");
    e.undo();
    CHECK(e.dirty());
    e.redo();
    CHECK_FALSE(e.dirty());
    e.open(file);
    CHECK_FALSE(e.preview_sync());
    const auto check = [](const ExtractedSchematicNetlist& nl) {
        std::map<std::string, std::string> pins;
        for (const auto& c : nl.components)
            for (const auto& p : c.pins) pins[c.reference + "." + p.number] = p.net_name;
        const std::map<std::string, std::string> expected{
            {"R1.1", "+5V"}, {"R1.2", "GND"}, {"C1.1", "+5V"}, {"C1.2", "GND"},
            {"LED1.1", "GND"}, {"LED1.2", "+5V"}};
        CHECK(pins == expected);
    };
    check(e.netlist());
    check(extract_schematic_netlist_file(file.string()));
    const auto board = dir / "audio.kicad_pcb";
    const std::string pcb = R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (general (thickness 1.6)) (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
        (setup (pad_to_mask_clearance 0))
        (gr_rect (start 0 0) (end 60 40) (stroke (width 0.1) (type solid))
            (fill no) (layer "Edge.Cuts") (uuid "10000000-0000-4000-8000-000000000001"))))";
    std::ofstream(board, std::ios::binary) << pcb;
    const auto preview = e.preview_sync();
    REQUIRE(preview);
    CHECK(preview->added_footprints.size() == 3);
    CHECK(preview->added_nets.size() == 2);
    CHECK(fs::file_size(board) == pcb.size());
    REQUIRE_THROWS(e.open(dir / "missing.kicad_sch"));
    place("Device:R", {76.2, 76.2});
    e.save();
    e.open(file);
    CHECK(e.netlist().components.size() == 4);
    place("Device:C", {88.9, 76.2});
    std::ofstream(file, std::ios::app) << "\n";
    REQUIRE_THROWS(e.save());
    CHECK(e.dirty());
}

TEST_CASE_METHOD(Workspace, "Reused sheet edits and history require explicit consent", "[gui_schematic_editor]") {
    SchematicProjectSpec spec;
    spec.root_sheet.file_name = file.filename().string();
    spec.child_sheets.emplace_back().file_name = "child.kicad_sch";
    for (auto name : {"Left", "Right"}) {
        auto& sheet = spec.root_sheet.sub_sheets.emplace_back();
        sheet.sheetname = name;
        sheet.sheetfile = spec.child_sheets.front().file_name;
    }
    write_schematic_project_files(dir.string(), generate_schematic_project(spec));
    e.open(file);
    e.visit(1);
    place("Device:R", {25.4, 25.4});
    REQUIRE(e.pending());
    CHECK(e.pending()->instances.size() == 2);
    e.confirm(false);
    CHECK_FALSE(e.dirty());
    e.click({25.4, 25.4});
    e.confirm(true);
    REQUIRE(e.sheet().pins.size() == 2);
    CHECK(e.sheet().pins[0].reference == "R1");
    e.visit(2);
    REQUIRE(e.sheet().pins.size() == 2);
    CHECK(e.sheet().pins[0].reference == "R2");
    e.undo();
    CHECK(e.pending());
    e.confirm(true);
    CHECK_FALSE(e.dirty());
    e.redo();
    CHECK(e.pending());
    e.confirm(true);
    REQUIRE_THROWS(e.save_as(dir / "child.kicad_sch"));
    e.save();
    e.open(file);
    CHECK(e.viewer().sheets().at(2).pins.at(0).reference == "R2");
    place("Device:C", {50.8, 25.4});
    std::ofstream(dir / "child.kicad_sch", std::ios::app) << "\n";
    REQUIRE_THROWS(e.save());
    CHECK(e.dirty());
    Editor other;
    other.open(file);
    CHECK(other.objects().empty());
}

TEST_CASE_METHOD(Workspace, "A library alias keeps its graphics after closing the source library", "[gui_schematic_editor]") {
    const auto lib = dir / "Parts.kicad_sym";
    std::ofstream(lib) << R"((kicad_symbol_lib (symbol "T" (property "Reference" "TP")
        (symbol "T_1_1" (circle (center 0 1) (radius 1))
        (pin passive line (at 0 0 90) (length 1) (name "A") (number "1"))))
        (symbol "Probe" (extends "T") (property "Value" "Probe"))))";
    e.load_library(lib);
    place("Parts:Probe", {10.16, 10.16});
    e.save_as(file);
    Editor other;
    other.open(file);
    other.choose("Parts:Probe");
    CHECK(other.ghost().strokes.at(0).radius == 1);
    other.click({25.4, 25.4});
    CHECK(other.objects().back().reference == "TP2");
}

TEST_CASE_METHOD(Workspace, "KiCad ERC locates an error then clears after wiring", "[gui_schematic_editor][live420]") {
    if (!krtest::environment("KR_ITEM420_LIVE_DIR")) SKIP("Set KR_ITEM420_LIVE_DIR for live ERC.");
    place("Device:R", {50.8, 50.8});
    e.run_erc();
    REQUIRE_FALSE(e.document().markers().empty());
    e.jump(0);
    CHECK(e.sheet().camera.center.x == e.document().markers()[0].x_mm);
    CHECK(e.sheet().camera.scale == 24);
    e.new_schematic();
    circuit();
    e.save_as(file);
    e.open(file);
    e.run_erc();
    REQUIRE(e.checked());
    for (const auto& m : e.document().markers()) {
        INFO(m.description);
        CHECK(m.severity != "error");
    }
}
}  // namespace

TEST_CASE_METHOD(Workspace, "Save and reuse the project symbol library", "[gui_schematic_editor][item1044]") {
    place("Device:R", {50.8, 50.8});
    e.save_as(file);
    CHECK_FALSE(fs::exists(dir / "sym-lib-table"));
    e.register_symbol_library = true;
    e.save();
    CHECK_FALSE(e.dirty());
    REQUIRE(fs::exists(dir / "audio.kicad_pro"));
    Editor other;
    other.open(file);
    REQUIRE(other.register_symbol_library);
    CHECK(other.document().files() == e.document().files());
    other.save();
    Editor plain;
    plain.save_as(dir / "unrelated.kicad_sch");
    plain.open(dir / "unrelated.kicad_sch");
    CHECK_FALSE(plain.register_symbol_library);
    other.load_library(dir / "HyperRoute.kicad_sym");
    for (const auto& [id, part] : builtin_schematic_symbols()) {
        const auto target = "HyperRoute:" + id.substr(id.find(':') + 1);
        CHECK(other.library().at(target).pins.size() == part.pins.size());
    }
    place("Device:R", {63.5, 50.8});
    e.save();
    const auto& text = e.document().files().at("audio.kicad_sch");
    CHECK(text.find("Device:R") == std::string::npos);
    const auto root = parse_kicad_sexpr(text);
    REQUIRE(root.find("lib_symbols"));
    CHECK(root.find("lib_symbols")->find_all("symbol").size() == 1);
    CHECK(root.find_all("symbol").size() == 2);
    e.undo();
    CHECK(e.dirty());
    e.redo();
    CHECK_FALSE(e.dirty());
    e.save_as(dir / "other" / "new.kicad_sch");
    CHECK(fs::exists(dir / "other" / "sym-lib-table"));
    e.new_schematic();
    CHECK_FALSE(e.register_symbol_library);
}
