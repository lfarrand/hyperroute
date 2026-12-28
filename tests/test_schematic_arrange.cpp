// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/schematic_arrange.hpp"

#include <cstdlib>

namespace {
using namespace kr;
using Edit = SchematicArrangement;
const std::string root = "circuit.kicad_sch";
const std::string child_file = "load.kicad_sch";

std::string id(const std::string& ref) { return deterministic_schematic_uuid("arrange", ref); }

SchematicSymbol resistor(const std::string& ref, double x, double y) {
    SchematicSymbol s;
    s.lib_id = "Device:R";
    s.uuid = id(ref);
    s.reference = ref;
    s.value = "1k";
    s.x_mm = x;
    s.y_mm = y;
    return s;
}

SchematicWire wire(double a, double b, double x, double y) {
    return {a, b, x, y, 0, "default", {}};
}

SchematicSheetSpec pair_sheet() {
    SchematicSheetSpec sheet;
    sheet.symbols = {resistor("R1", 25.4, 50.8), resistor("R2", 101.6, 50.8)};
    sheet.wires = {wire(25.4, 46.99, 101.6, 46.99), wire(101.6, 54.61, 25.4, 54.61)};
    return sheet;
}

Edit::Files generate(SchematicSheetSpec sheet, bool repeated = false) {
    SchematicProjectSpec project;
    project.project_name = "circuit";
    project.root_sheet.file_name = root;
    if (repeated) {
        sheet.file_name = child_file;
        project.child_sheets.push_back(sheet);
        for (const auto& name : {"Load", "Spare"}) {
            SchematicSubSheet sub;
            sub.sheetname = name;
            sub.sheetfile = child_file;
            sub.page = name == std::string("Load") ? "2" : "3";
            sub.x_mm = sub.page == "2" ? 50.8 : 152.4;
            sub.y_mm = 50.8;
            sub.pins.push_back({"IN", "input", sub.x_mm, 55.88, 180, 1.27, "left", {}});
            project.root_sheet.sub_sheets.push_back(sub);
        }
    } else {
        sheet.file_name = root;
        project.root_sheet = sheet;
    }
    Edit::Files files;
    for (auto& file : generate_schematic_project(project)) files[file.relative_path] = file.content;
    return files;
}

std::string object(const std::string& text, const std::string& kind, std::size_t index = 0) {
    auto tree = parse_kicad_sexpr(text);
    auto* n = tree.find_all(kind).at(index);
    return text.substr(n->byte_start, n->byte_end - n->byte_start);
}

double coordinate(const std::string& text, int axis = 1) {
    return parse_kicad_sexpr(text).find("at")->number_at(axis);
}

const Edit::Selection first{root, {id("R1")}, {}};

TEST_CASE("Move one resistor away from a label and shorten both wires in one edit", "[arrange]") {
    auto sheet = pair_sheet();
    sheet.labels.push_back({"DATA", 27.94, 49.53, 0, 1.27, "left bottom", {}});
    auto files = generate(sheet);
    auto& text = files.at(root);
    text.insert(text.find("(paper"), "\n\t  ");
    const auto before = files;
    const auto pins = Edit::pin_groups(root, files);
    REQUIRE(pins.size() == 2);
    const char* cli = std::getenv("KR_ARRANGE_KICAD");
    Edit edit(root, files, first, cli ? cli : "");
    REQUIRE(edit.changed());
    REQUIRE(files == before);
    REQUIRE(edit.skipped().empty());
    REQUIRE_FALSE(edit.apply(files, {}));
    REQUIRE(edit.apply(files, edit.impact()));
    REQUIRE(text == edit.preview());
    REQUIRE_FALSE(edit.apply(files, edit.impact()));
    REQUIRE(Edit::pin_groups(root, files) == pins);
    REQUIRE(object(text, "symbol", 1) == object(before.at(root), "symbol", 1));
    REQUIRE(object(text, "label") == object(before.at(root), "label"));
    const auto part = object(text, "symbol");
    const auto x = coordinate(part);
    REQUIRE(x > 35);
    REQUIRE(x < 101.6);
    REQUIRE(coordinate(object(part, "property")) > 35);
    REQUIRE(coordinate(object(before.at(root), "label")) ==
            coordinate(object(object(before.at(root), "symbol"), "property")));
    auto tree = parse_kicad_sexpr(text);
    auto wires = tree.find_all("wire");
    REQUIRE(wires[0]->find("pts")->find_all("xy")[0]->number_at(1) == x);
    REQUIRE(wires[1]->find("pts")->find_all("xy")[1]->number_at(1) == x);
    Edit second(root, files, first);
    REQUIRE_FALSE(second.changed());
    REQUIRE(second.preview() == text);
    REQUIRE(edit.undo(files));
    REQUIRE(files == before);
    REQUIRE_FALSE(edit.undo(files));
    text += "\n";
    REQUIRE_FALSE(edit.apply(files, edit.impact()));
}

TEST_CASE("Each repeated instance has its own pins and requires confirmation", "[arrange]") {
    auto sheet = pair_sheet();
    sheet.hierarchical_labels.push_back({"IN", "input", 101.6, 46.99, 180, 1.27, "left", {}});
    auto files = generate(sheet, true);
    const auto original = files;
    const auto pins = Edit::pin_groups(root, files);
    Edit::Selection choice{child_file, {id("R1")}, {}};
    Edit edit(root, files, choice);
    auto impact = edit.impact();
    REQUIRE(impact.instances.size() == 2);
    for (const auto& instance : impact.instances) {
        int count = 0;
        for (const auto& group : pins)
            for (const auto& pin : group.second)
                if (pin.first.starts_with(instance.uuid_path + "/")) ++count;
        REQUIRE(count == 4);
    }
    impact.instances.pop_back();
    REQUIRE_FALSE(edit.apply(files, impact));
    REQUIRE(edit.apply(files, edit.impact()));
    REQUIRE(files.at(root) == original.at(root));
    REQUIRE(Edit::pin_groups(root, files) == pins);
    REQUIRE_FALSE(Edit(root, files, choice).changed());
    REQUIRE(edit.undo(files));
    REQUIRE(files == original);
}

TEST_CASE("A crossing without a dot stays open and a bus tap stays fixed", "[arrange]") {
    auto sheet = pair_sheet();
    sheet.wires.push_back(wire(63.5, 25.4, 63.5, 76.2));
    sheet.labels.push_back({"COLUMN", 63.5, 25.4, 90, 1.27, "left", {}});
    sheet.labels.push_back({"D0", 101.6, 46.99, 0, 1.27, "left", {}});
    sheet.buses.push_back({104.14, 25.4, 104.14, 76.2, 0, "default", {}});
    sheet.bus_entries.push_back({101.6, 46.99, 2.54, -2.54, 0, "default", {}});
    sheet.junctions.push_back({76.2, 54.61, 0, {}});
    sheet.wires.push_back(wire(76.2, 54.61, 76.2, 88.9));
    auto files = generate(sheet);
    const auto before = files.at(root);
    auto groups = Edit::pin_groups(root, files);
    Edit edit(root, files, first);
    REQUIRE(edit.apply(files, edit.impact()));
    const auto& text = files.at(root);
    REQUIRE(coordinate(object(text, "symbol")) > 25.4);
    REQUIRE(coordinate(object(text, "symbol")) < 63.5);
    REQUIRE(object(text, "wire", 2) == object(before, "wire", 2));
    for (auto kind : {"bus", "bus_entry", "junction", "label"})
        REQUIRE(object(text, kind) == object(before, kind));
    REQUIRE(parse_kicad_sexpr(text).find_all("junction").size() == 1);
    REQUIRE(Edit::pin_groups(root, files) == groups);
    REQUIRE_FALSE(groups.contains("net:/COLUMN"));
    sheet.junctions.push_back({63.5, 46.99, 0, {}});
    REQUIRE(Edit::pin_groups(root, generate(sheet)) != groups);
}

TEST_CASE("A fixed contact prevents the edit and identifies the obstacle", "[arrange]") {
    auto sheet = pair_sheet();
    auto choice = first;
    std::string reason;
    SECTION("Explicit junction") {
        sheet.junctions.push_back({25.4, 46.99, 0, {}});
        reason = "junction";
    }
    SECTION("No-connect") {
        sheet.wires.pop_back();
        sheet.no_connects.push_back({25.4, 54.61, {}});
        reason = "no_connect";
    }
    SECTION("Pinned wire") {
        sheet.wires.front().uuid = id("track");
        choice.fixed.insert(id("track"));
        reason = "fixed wire";
    }
    SECTION("Pinned part") {
        choice.fixed.insert(id("R1"));
        reason = "fixed";
    }
    SECTION("Overlapping pins") {
        sheet.symbols.push_back(resistor("R3", 25.4, 50.8));
        reason = id("R3");
    }
    SECTION("Midspan contact") {
        sheet.wires.front().x1_mm = 12.7;
        reason = "inside";
    }
    SECTION("Different axes") {
        sheet.wires.back().x1_mm = 25.4;
        sheet.wires.back().y1_mm = 88.9;
        reason = "directions";
    }
    SECTION("Diagonal") {
        sheet.wires.back().y1_mm = 88.9;
        reason = "Diagonal";
    }
    auto files = generate(sheet);
    Edit edit(root, files, choice);
    REQUIRE_FALSE(edit.changed());
    REQUIRE(edit.skipped().at(id("R1")).find(reason) != std::string::npos);
    REQUIRE(edit.preview() == files.at(root));
}

TEST_CASE("Keep the occupied title block, border and sheet boxes clear", "[arrange]") {
    auto sheet = pair_sheet();
    sheet.title_block.title = "TEST FIXTURE";
    sheet.symbols = {resistor("R1", 25.4, 165.1), resistor("R2", 203.2, 165.1)};
    sheet.wires = {wire(25.4, 161.29, 203.2, 161.29)};
    auto files = generate(sheet);
    auto choice = first;
    choice.symbols.insert(id("R2"));
    choice.symbols.insert(id("missing"));
    Edit edit(root, files, choice);
    REQUIRE(edit.changed());
    REQUIRE(edit.skipped().at(id("R2")).find("title") != std::string::npos);
    REQUIRE(edit.skipped().contains(id("missing")));
    REQUIRE(object(edit.preview(), "title_block") == object(files.at(root), "title_block"));
    REQUIRE(object(edit.preview(), "symbol", 1) == object(files.at(root), "symbol", 1));
    REQUIRE(coordinate(object(edit.preview(), "symbol")) < 92);
    REQUIRE(coordinate(object(edit.preview(), "symbol")) > 25.4);
    choice.title_height = 0;
    REQUIRE_THROWS_AS(Edit(root, files, choice), std::invalid_argument);
}

TEST_CASE("Resolve text collisions on free parts without touching unattached wires", "[arrange]") {
    auto sheet = pair_sheet();
    sheet.wires = {wire(31.75, 10.16, 31.75, 88.9)};
    sheet.symbols[0].angle_deg = 90;
    sheet.symbols[0].mirror = "x";
    sheet.labels.push_back({"BUS", 27.94, 49.53, 90, 1.27, "right", {}});
    auto files = generate(sheet);
    auto initial = files;
    auto choice = first;
    choice.symbols.insert(id("R2"));
    Edit edit(root, files, choice);
    REQUIRE(edit.apply(files, edit.impact()));
    REQUIRE(edit.skipped().contains(id("R2")));
    REQUIRE(object(files.at(root), "wire") == object(initial.at(root), "wire"));
    REQUIRE(Edit::pin_groups(root, files) == Edit::pin_groups(root, initial));
    REQUIRE_FALSE(Edit(root, files, choice).changed());
    REQUIRE(edit.undo(files));
    REQUIRE(files == initial);
}
}  // namespace
