// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_schematic_subsheet_nav.hpp"

#include <catch2/catch_test_macros.hpp>

#ifdef KR_HAS_IMGUI
#include "imgui_internal.h"
#include <cstring>
#include <cstdio>
#endif

#include <algorithm>
#include <fstream>
#include <limits>
#include <random>

namespace {
using namespace kr;
using namespace kr::schematic;
namespace fs = std::filesystem;
using Files = SchematicEditor::Files;

struct Project {
    fs::path dir = fs::temp_directory_path() / ("kr-sub-" + std::to_string(std::random_device{}()));
    GuiSchematicEditor editor;
    SubSheetNavigation nav;
    const std::string root = "Root.kicad_sch";

    Project() { REQUIRE(fs::create_directory(dir)); }
    ~Project() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }

    void open(const Files& files) {
        for (const auto& [name, bytes] : files) {
            fs::create_directories((dir / name).parent_path());
            REQUIRE(std::ofstream(dir / name, std::ios::binary) << bytes);
        }
        editor.open(dir / root);
    }

    void blank() {
        SchematicProjectSpec project;
        project.project_name = "Root";
        project.root_sheet.file_name = root;
        open({{root, generate_schematic_project(project).front().content}});
    }

    void nested() {
        open({{root, R"((kicad_sch (uuid ABCD)
            (sheet (at 1 2) (size 40 30) (uuid FA)
                (property "Sheetname" "Power") (property "Sheetfile" "power/main.kicad_sch"))
            (sheet (at 50 2) (size 40 30) (uuid 12)
                (property "Sheetname" "Aux") (property "Sheetfile" "power/main.kicad_sch"))))"},
            {"power/main.kicad_sch", R"((kicad_sch (uuid 02)
            (sheet (at 10 20) (size 30 40) (uuid BC)
                (property "Sheetname" "Buck") (property "Sheetfile" "buck.kicad_sch"))))"},
            {"power/buck.kicad_sch", "(kicad_sch (uuid 03))"}});
    }

    void check_view(std::size_t i, Camera expected) {
        REQUIRE(&editor.sheet() == &editor.viewer().sheets().at(i));
        CHECK(editor.sheet().camera.center.x == expected.center.x);
        CHECK(editor.sheet().camera.center.y == expected.center.y);
        CHECK(editor.sheet().camera.scale == expected.scale);
    }
};

TEST_CASE_METHOD(Project, "Hierarchy visits track full instance paths and historical cameras", "[subsheet]") {
    nested();
    const Camera first{{-8.25, 3.625}, 0.375}, second{{71, -34}, 8.5}, third{{-40, 120}, 40};
    editor.sheet().camera = first;
    CHECK_FALSE(nav.navigate_parent(editor));
    CHECK_FALSE(nav.back(editor));
    CHECK_FALSE(nav.on_canvas_double_click(editor, {-10, -10}));
    editor.activate(GuiSchematicEditor::Tool::Wire);
    CHECK_FALSE(nav.on_canvas_double_click(editor, {3, 4}));
    editor.activate(GuiSchematicEditor::Tool::Select);
    REQUIRE(nav.on_canvas_double_click(editor, {3, 4}));
    editor.sheet().camera = second;
    REQUIRE(nav.on_canvas_double_click(editor, {10, 20}));
    editor.sheet().camera = third;
    const auto path = build_breadcrumbs(editor.viewer());
    REQUIRE(path.size() == 3);
    CHECK(path[0].label == "Root");
    CHECK(path[1].label == "Power");
    CHECK(path[2].label == "Buck");
    CHECK(path[2].file_name == "power/buck.kicad_sch");
    for (std::size_t i = 0; i < path.size(); ++i) {
        CHECK(path[i].sheet_index == i);
        CHECK(path[i].depth == i);
        CHECK(path[i].is_current == (i == 2));
    }
    CHECK_FALSE(nav.navigate_to_breadcrumb(editor, 42));
    CHECK_FALSE(nav.navigate_to_breadcrumb(editor, 2));
    REQUIRE(nav.navigate_to_breadcrumb(editor, 0));
    check_view(0, first);
    editor.sheet().camera = third;
    REQUIRE(nav.back(editor));
    check_view(2, third);
    REQUIRE(nav.back(editor));
    check_view(1, second);
    REQUIRE(nav.back(editor));
    check_view(0, first);
    REQUIRE(nav.forward(editor));
    check_view(1, second);
    REQUIRE(nav.forward(editor));
    check_view(2, third);
    REQUIRE(nav.forward(editor));
    check_view(0, third);
    REQUIRE(nav.back(editor));
    REQUIRE(nav.navigate_parent(editor));
    check_view(1, second);
    CHECK_FALSE(nav.forward(editor));
    REQUIRE(nav.navigate_parent(editor));
    check_view(0, third);
    REQUIRE(nav.on_canvas_double_click(editor, {60, 10}));
    REQUIRE(nav.on_canvas_double_click(editor, {20, 30}));
    const auto aux = build_breadcrumbs(editor.viewer());
    CHECK(aux.at(1).label == "Aux");
    CHECK(aux.at(2).sheet_index == 4);
    CHECK(editor.sheet().camera.scale == 0);
    CHECK(build_breadcrumbs(Viewer{}).empty());
}

TEST_CASE_METHOD(Project, "Block hits use area then UUID and a sheet-space tolerance", "[subsheet]") {
    open({{root, R"((kicad_sch (uuid f)
        (sheet (at 0 0) (size 20 20) (uuid 1)
            (property "Sheetname" "Large") (property "Sheetfile" "c.kicad_sch"))
        (sheet (at 7 8) (size 5 4) (uuid 3)
            (property "Sheetname" "B") (property "Sheetfile" "c.kicad_sch"))
        (sheet (at 7 8) (size 4 5) (uuid 2)
            (property "Sheetname" "A") (property "Sheetfile" "c.kicad_sch")
            (pin "EN" input (at 7 10 180) (uuid 9)))
        (sheet (at 1 2) (size broken 1) (uuid 5)
            (property "Sheetname" "Broken") (property "Sheetfile" "c.kicad_sch"))
        (sheet (uuid 4) (property "Sheetname" "Hidden") (property "Sheetfile" "c.kicad_sch"))))"},
        {"c.kicad_sch", "(kicad_sch (uuid 0))"}});
    REQUIRE(nav.blocks(editor).size() == 3);
    for (double scale : {0.5, 3.0, 19.0, 48.0}) {
        const Camera camera{{37, -12}, scale};
        const auto cursor = camera.project({8, 10});
        const auto* hit = nav.hit_test_sheet_block(camera.center + cursor * (1 / scale));
        REQUIRE(hit);
        CHECK(hit->uuid == "2");
        CHECK(hit->sheet_index == 3);
        REQUIRE(hit->pins.size() == 1);
        CHECK(hit->pins[0].name == "EN");
        CHECK(hit->pins[0].x_mm == 7);
        CHECK(hit->pins[0].y_mm == 10);
    }
    const auto* hit = nav.hit_test_sheet_block({11.5, 9});
    REQUIRE(hit);
    CHECK(hit->name == "B");
    CHECK_FALSE(nav.hit_test_sheet_block({20.125, 0}));
    CHECK_FALSE(nav.hit_test_sheet_block({7, 8}, -1));
    REQUIRE(nav.on_canvas_double_click(editor, {20.125, 0}, 0.125));
    CHECK(editor.sheet().name == "Large");
}

TEST_CASE_METHOD(Project, "Shared parents create relative children with one path per use", "[subsheet]") {
    nested();
    editor.visit(3);
    const NewSubSheet spec{"Filter", "filter.kicad_sch", {80, 30}, {20, 15}, {{"CLK", "input"}}};
    const auto command = create_subsheet_block(editor, spec);
    CHECK(command.child == "power/filter.kicad_sch");
    CHECK(command.impact.instances.size() == 2);
    const auto original = editor.document().files();
    const auto files = command.apply(original);
    CHECK(command.apply(files, true) == original);
    CHECK(command.apply(original) == files);
    CHECK_THROWS(command.apply(files));
    auto changed = files;
    changed[command.child] += "\n";
    CHECK_THROWS(command.apply(changed, true));
    auto stale = original;
    stale[command.child] = "";
    CHECK_THROWS(command.apply(stale));
    open(files);
    REQUIRE(editor.viewer().sheets().size() == 7);
    const auto parent = parse_kicad_sexpr(files.at(command.parent));
    const auto* instances = parent.find_all("sheet").back()->find("instances");
    REQUIRE(instances);
    REQUIRE(instances->find("project"));
    CHECK(instances->find("project")->find_all("path").size() == 2);
    editor.visit(4);
    REQUIRE(nav.on_canvas_double_click(editor, {81, 31}));
    CHECK(editor.sheet().path == "/abcd/12/" + command.uuid);
    CHECK(editor.netlist().loaded_sheets.size() == 4);
}

NewSubSheet power() {
    return {"Power", "power.kicad_sch", {50.8, 25.4}, {30.48, 20.32},
            {{"VIN", "input"}, {"VOUT", "output"}, {"GND", "passive"}}};
}

void add_probe(std::string& text, const std::string& path, std::string ref, Point at, Point end) {
    SchematicEditSpec edit;
    auto& probe = edit.add_symbols.emplace_back();
    probe.lib_id = "Connector:TestPoint";
    probe.reference = std::move(ref);
    probe.value = "Test";
    probe.x_mm = at.x;
    probe.y_mm = at.y;
    edit.add_wires.push_back({at.x, at.y, end.x, end.y, 0, "default", {}});
    text = apply_schematic_edits(text, edit, "Root", path).updated_text;
}

TEST_CASE_METHOD(Project, "Cross-sheet net nodes survive creation, synchronization and a wired move", "[subsheet]") {
    blank();
    const auto command = create_subsheet_block(editor, power());
    const auto files = command.apply(editor.document().files());
    CHECK(files == create_subsheet_block(editor, power()).apply(editor.document().files()));
    const auto child = parse_kicad_sexpr(files.at(command.child));
    REQUIRE(child.find_all("hierarchical_label").size() == 3);
    CHECK(child.find("hierarchical_label")->atom_at(1) == "VIN");
    CHECK(child.find("hierarchical_label")->find("shape")->atom_at(1) == "input");
    auto wired = files;
    const auto path = editor.sheet().path;
    add_probe(wired.at(root), path, "TP1", {38.1, 27.94}, {50.8, 27.94});
    add_probe(wired.at(command.child), path + "/" + command.uuid, "TP2", {38.1, 25.4}, {25.4, 25.4});
    open(wired);
    const auto expected = extract_schematic_netlist_memory(root, wired);
    REQUIRE(expected.components.size() == 2);
    REQUIRE(expected.nets.size() == 1);
    const std::vector<std::pair<std::string, std::string>> nodes{{"TP1", "1"}, {"TP2", "1"}};
    REQUIRE(expected.nets.front().nodes == nodes);
    // Remove the wired input and reconstruct it from the child alone.
    SchematicEditSpec drop;
    auto& update = drop.update_sheets.emplace_back();
    update.target_uuid = command.uuid;
    update.remove_pins.push_back("VIN");
    auto missing = wired;
    missing.at(root) = apply_schematic_edits(missing.at(root), drop).updated_text;
    open(missing);
    CHECK(editor.netlist().nets.at(0).nodes != nodes);
    const auto repair = sync_sheet_pins_with_child(editor, command.uuid);
    CHECK(repair.missing == std::vector<std::string>{"VIN"});
    const auto repaired = extract_schematic_netlist_memory(root, repair.apply(missing));
    REQUIRE(repaired.nets.size() == 1);
    CHECK(repaired.nets.front().nodes == nodes);
    CHECK(repaired.nets.front().name == expected.nets.front().name);
    auto renamed = wired;
    auto& content = renamed.at(command.child);
    content.replace(content.find("VIN"), 3, "OTHER");
    open(renamed);
    const auto replacement = sync_sheet_pins_with_child(editor, command.uuid);
    open(replacement.apply(renamed));
    CHECK(nav.blocks(editor).at(0).pins.back().y_mm != 27.94);
    CHECK(editor.netlist().nets.at(0).nodes != nodes);
    open(renamed);
    const auto explicit_rename = sync_sheet_pins_with_child(editor, command.uuid, {{"VIN", "OTHER"}});
    CHECK(extract_schematic_netlist_memory(root, explicit_rename.apply(renamed)).nets.at(0).nodes == nodes);
    open(wired);
    const auto& original = nav.blocks(editor).at(0);
    REQUIRE(original.pins.size() == 3);
    const auto pin_id = original.pins[0].uuid;
    const auto move = move_resize_subsheet_block(editor, command.uuid, {60, 30}, {35, 25});
    const auto moved = move.apply(wired);
    CHECK(move.apply(moved, true) == wired);
    open(moved);
    const auto& block = nav.blocks(editor).at(0);
    CHECK(block.uuid == command.uuid);
    CHECK(block.pins.at(0).uuid == pin_id);
    CHECK(block.pins.at(0).x_mm == 60);
    CHECK(block.pins.at(0).y_mm == 32.54);
    CHECK(block.pins.at(1).x_mm == 95);
    CHECK(block.pins.at(1).angle_deg == 0);
    CHECK(block.size.y == 25);
    CHECK(editor.netlist().nets.at(0).nodes == nodes);
    CHECK(editor.netlist().nets.at(0).name == expected.nets.at(0).name);
    CHECK_THROWS(move_resize_subsheet_block(editor, command.uuid, {}, {5, 1}));
    CHECK_THROWS(move_resize_subsheet_block(editor, command.uuid, {}, {5, 0}));
    const auto sync = sync_sheet_pins_with_child(editor, command.uuid);
    CHECK(sync.after == sync.before);
    CHECK(sync.apply(moved) == moved);
}

TEST_CASE_METHOD(Project, "Pin sync preserves renamed contacts, reports differences and rejects stale changes",
                 "[subsheet]") {
    blank();
    const auto create = create_subsheet_block(editor, power());
    auto files = create.apply(editor.document().files());
    auto& child = files.at(create.child);
    const auto change = [&](const std::string& old, const std::string& replacement) {
        child.replace(child.find(old), old.size(), replacement);
    };
    change("\"VIN\"", "\"INPUT\"");
    change("(shape input)", "(shape output)");
    change("\"GND\"", "\"RESET\"");
    open(files);
    const auto old = nav.blocks(editor).at(0).pins.at(0);
    const auto sync = sync_sheet_pins_with_child(editor, create.uuid, {{"VIN", "INPUT"}});
    REQUIRE(sync.missing == std::vector<std::string>{"RESET"});
    CHECK(sync.orphaned == std::vector<std::string>{"GND"});
    CHECK(sync.changed_shape == std::vector<std::string>{"INPUT"});
    auto stale = files;
    stale.at(create.child) += "\n";
    CHECK_THROWS(sync.apply(stale));
    CHECK_THROWS(sync_sheet_pins_with_child(editor, create.uuid, {{"VIN", "absent"}}));
    CHECK_THROWS(sync_sheet_pins_with_child(editor, create.uuid, {{"absent", "RESET"}}));
    CHECK_THROWS(sync_sheet_pins_with_child(editor, create.uuid, {{"VIN", "VOUT"}}));
    CHECK_THROWS(sync_sheet_pins_with_child(editor, "unknown"));
    const auto updated = sync.apply(files);
    CHECK(sync.apply(updated, true) == files);
    open(updated);
    const auto& pins = nav.blocks(editor).at(0).pins;
    REQUIRE(pins.size() == 3);
    CHECK(pins[0].uuid == old.uuid);
    CHECK(pins[0].name == "INPUT");
    CHECK(pins[0].shape == "output");
    CHECK(pins[0].x_mm == old.x_mm);
    CHECK(pins[0].y_mm == old.y_mm);
    CHECK(pins[2].name == "RESET");
    CHECK(pins[2].y_mm != pins[0].y_mm);
    CHECK(sync_sheet_pins_with_child(editor, create.uuid).after == updated.at(root));
    CHECK(editor.netlist().loaded_sheets.size() == 2);
}

TEST_CASE_METHOD(Project, "New sheets reject unsafe paths, cycles and invalid ports without touching files",
                 "[subsheet]") {
    blank();
    const auto original = editor.document().files();
    auto spec = power();
    for (const auto* path : {"", "/bad.kicad_sch", "a/../bad.kicad_sch", "../bad.kicad_sch",
                             "a\\bad.kicad_sch", "C:/bad.kicad_sch", "bad.txt", "Root.kicad_sch",
                             "root.kicad_sch", "./bad.kicad_sch", "a//bad.kicad_sch"}) {
        CAPTURE(path);
        spec.file_name = path;
        CHECK_THROWS_AS(create_subsheet_block(editor, spec), std::invalid_argument);
    }
    spec = power();
    spec.ports.push_back(spec.ports.front());
    CHECK_THROWS(create_subsheet_block(editor, spec));
    spec = power();
    spec.ports[0].shape = "input)";
    CHECK_THROWS(create_subsheet_block(editor, spec));
    spec = power();
    spec.size.y = 2;
    CHECK_THROWS(create_subsheet_block(editor, spec));
    spec.at.x = std::numeric_limits<double>::infinity();
    CHECK_THROWS(create_subsheet_block(editor, spec));
    auto command = create_subsheet_block(editor, power());
    auto files = command.apply(original);
    command.new_child = R"((kicad_sch (uuid 9) (sheet (uuid 42)
        (property "Sheetname" "Loop") (property "Sheetfile" "Root.kicad_sch"))))";
    CHECK_THROWS_AS(command.apply(original), std::invalid_argument);
    CHECK(editor.document().files() == original);
    REQUIRE(std::ofstream(dir / power().file_name) << "unrelated");
    CHECK_THROWS(create_subsheet_block(editor, power()));
    open(files);
    CHECK_THROWS(create_subsheet_block(editor, power()));
    editor.visit(1);
    spec = power();
    spec.file_name = root;
    CHECK_THROWS(create_subsheet_block(editor, spec));
}
}  // namespace

#ifdef KR_HAS_IMGUI
namespace {
struct Header : Project {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    SubSheetDialog dialog;
    std::optional<SubSheetCommand> result;
    Header() {
        ImGui::SetCurrentContext(context);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1280, 720};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
    }
    ~Header() {
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous);
    }
    void frame(const char* next = nullptr) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1180, 620});
        ImGui::Begin("Schematic");
        result = draw_subsheet_breadcrumbs(editor, nav, dialog);
        draw_subsheet_hover(editor, nav, {500, 300}, {52, 28});
        if (next) {
            if (context->OpenPopupStack.empty()) {
                ImGui::PushID(&nav);
                ImGui::ActivateItemByID(ImGui::GetID(next));
                ImGui::PopID();
            } else {
                ImGui::ActivateItemByID(context->OpenPopupStack.back().Window->GetID(next));
            }
        }
        ImGui::End();
        ImGui::Render();
    }
};

TEST_CASE_METHOD(Header, "The header previews commands and submits only on confirmation", "[subsheet]") {
    blank();
    frame("New Sub-Sheet");
    frame("Preview creation");
    frame();
    CHECK_FALSE(dialog.error.empty());
    std::snprintf(dialog.name, sizeof dialog.name, "%s", "Power");
    std::snprintf(dialog.file, sizeof dialog.file, "%s", "power.kicad_sch");
    std::snprintf(dialog.pins, sizeof dialog.pins, "%s", "VIN, VOUT");
    dialog.at = {50, 25};
    frame("Preview creation");
    frame("Apply");
    REQUIRE(dialog.preview);
    CHECK_FALSE(result);
    frame();
    REQUIRE(result);
    open(result->apply(editor.document().files()));
    frame();
    CHECK_FALSE(result);
    REQUIRE(nav.blocks(editor).at(0).pins.size() == 2);
    frame("Sync Sheet Pins / Resize");
    frame();
    dialog.selected_uuid = nav.blocks(editor).at(0).uuid;
    frame("Sync Sheet Pins");
    frame("Cancel");
    REQUIRE(dialog.preview);
    CHECK(dialog.preview->before == dialog.preview->after);
    frame();
    CHECK_FALSE(result);
    REQUIRE(nav.on_canvas_double_click(editor, {52, 28}));
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, true);
    frame();
    CHECK(editor.sheet().name == "Root");
}
}  // namespace
#endif
