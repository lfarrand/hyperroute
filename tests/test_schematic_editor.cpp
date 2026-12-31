// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/schematic_editor.hpp"
#include "gui_runner.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>

namespace {
using namespace kr;
using Kind = RemoveSchematicObject::Kind;
const std::string main_file = "circuit.kicad_sch";
const std::string child = "load.kicad_sch";

SchematicEditor::Files sheets(bool shared = false) {
    SchematicProjectSpec project;
    project.project_name = "circuit";
    project.root_sheet.file_name = main_file;
    SchematicSubSheet load;
    load.sheetfile = child;
    load.sheetname = "Load";
    load.x_mm = 88.9;
    load.y_mm = 41.91;
    load.pins.push_back({"IN", "input", 88.9, 46.99, 180, 1.27, "left", {}});
    project.root_sheet.sub_sheets.push_back(load);
    if (shared) {
        load.sheetname = "Spare";
        load.page = "3";
        load.y_mm += 50.8;
        load.pins.front().y_mm += 50.8;
        project.root_sheet.sub_sheets.push_back(load);
    }
    project.child_sheets.emplace_back().file_name = child;
    SchematicEditor::Files result;
    for (const auto& file : generate_schematic_project(project)) result[file.relative_path] = file.content;
    return result;
}

SchematicSymbol part(std::string id, std::string ref, std::string value, double x, double y) {
    SchematicSymbol symbol;
    symbol.lib_id = id;
    symbol.reference = ref;
    symbol.value = value;
    symbol.uuid = deterministic_schematic_uuid("test", ref);
    symbol.x_mm = x;
    symbol.y_mm = y;
    symbol.in_bom = symbol.on_board = !ref.starts_with("#");
    return symbol;
}

SchematicWire wire(double x1, double y1, double x2, double y2) {
    return {x1, y1, x2, y2, 0, "default", {}};
}

SchematicLabel label(std::string name, double x, double y) {
    return {name, x, y, 0, 1.27, "left bottom", {}};
}

SchematicEditor circuit() {
    SchematicEditor editor(main_file, sheets());
    editor.apply({main_file, {
        part("Device:R", "R1", "1k", 50.8, 50.8),
        wire(50.8, 46.99, 60.96, 46.99), label("DATA0", 60.96, 46.99),
        SchematicBusEntry{60.96, 46.99, 2.54, -2.54, 0, "default", {}},
        SchematicBus{63.5, 44.45, 63.5, 54.61, 0, "default", {}},
        label("DATA[0..1]", 63.5, 54.61),
        wire(76.2, 46.99, 88.9, 46.99), label("DATA0", 76.2, 46.99),
        wire(50.8, 54.61, 55.88, 54.61),
        part("power:GND", "#PWR01", "GND", 50.8, 54.61),
        part("power:PWR_FLAG", "#FLG01", "PWR_FLAG", 55.88, 54.61)
    }});
    editor.apply({child, {
        part("Device:R", "R2", "2k", 50.8, 50.8),
        wire(38.1, 46.99, 50.8, 46.99),
        SchematicHierarchicalLabel{"IN", "input", 38.1, 46.99, 180, 1.27, "left", {}}
    }});
    return editor;
}

SchematicGesture fix() {
    return {child, {part("power:GND", "#PWR02", "GND", 50.8, 54.61)}};
}

std::string report(const std::string& path) {
    return R"({"source":"circuit.kicad_sch","kicad_version":"10.0.9","coordinate_units":"mm",
        "sheets":[{"uuid_path":")" + path + R"(","violations":[
        {"type":"pin_not_connected","description":"Open pin","severity":"error",
         "items":[{"uuid":"pin","pos":{"x":50.8,"y":54.61}}]},
        {"type":"label","description":"Label","severity":"warning",
         "items":[{"uuid":"label","pos":{"x":0,"y":-2.54}}]}]}]})";
}

TEST_CASE("Only an explicit junction joins two wires at a crossing", "[item420]") {
    SchematicEditor editor(main_file, sheets());
    const auto before = editor.files();
    REQUIRE(editor.apply({child, {
        part("Device:R", "R1", "1k", 25.4, 29.21),
        part("Device:R", "R2", "1k", 38.1, 41.91),
        wire(25.4, 25.4, 50.8, 25.4), wire(38.1, 12.7, 38.1, 38.1)
    }}));
    const auto joined = [&] {
        const auto nl = extract_schematic_netlist_memory(main_file, editor.files());
        REQUIRE(nl.components.size() == 2);
        return std::any_of(nl.nets.begin(), nl.nets.end(), [](const auto& net) {
            return net.nodes == std::vector<std::pair<std::string, std::string>>{{"R1", "1"}, {"R2", "1"}};
        });
    };
    CHECK_FALSE(joined());
    const auto crossed = editor.files();
    CHECK(parse_kicad_sexpr(crossed.at(child)).find_all("junction").empty());
    const auto id = deterministic_schematic_uuid("test", "dot");
    REQUIRE(editor.apply({child, {AddJunction{{38.1, 25.4, 0, id}}}}));
    CHECK(parse_kicad_sexpr(editor.files().at(child)).find_all("junction").size() == 1);
    CHECK(joined());
    CHECK(editor.undo());
    CHECK(editor.files() == crossed);
    CHECK(editor.undo());
    CHECK(editor.files() == before);
    CHECK_FALSE(editor.undo());
    CHECK(editor.redo());
    CHECK(editor.redo());
    CHECK_FALSE(editor.redo());
    CHECK(joined());
    CHECK(editor.apply({child, {RemoveSchematicObject{Kind::Junction, id}}}));
    CHECK_FALSE(joined());
}

TEST_CASE("A gesture commits all changes or none", "[item420]") {
    auto editor = circuit();
    const auto before = editor.files();
    SchematicSymbolUpdate move;
    move.target_uuid = deterministic_schematic_uuid("test", "R2");
    move.x_mm = 55.88;
    move.y_mm = 60.96;
    move.value = "4k7";
    move.set_properties.emplace_back("Tolerance", "1%");
    CHECK_THROWS(editor.apply({child, {move, RemoveSchematicObject{Kind::Wire, "missing"}}}));
    CHECK(editor.files() == before);
    REQUIRE(editor.apply({child, {move}}));
    const auto after = editor.files();
    const auto root = parse_kicad_sexpr(after.at(child));
    const auto* symbol = root.find("symbol");
    REQUIRE(symbol);
    CHECK(symbol->find("at")->number_at(1) == 55.88);
    CHECK(symbol->find("at")->number_at(2) == 60.96);
    CHECK(after.at(child).find("\"4k7\"") != std::string::npos);
    CHECK(after.at(child).find("\"Tolerance\" \"1%\"") != std::string::npos);
    CHECK(editor.undo());
    CHECK(editor.files() == before);
    CHECK(editor.redo());
    CHECK(editor.files() == after);
    CHECK(editor.undo());
    CHECK_FALSE(editor.apply({child, {}}));
    CHECK(editor.apply(fix()));
    CHECK_FALSE(editor.redo());
}

TEST_CASE("The preview lists each path to a shared sheet", "[item420]") {
    auto files = sheets(true);
    SchematicEditor editor(main_file, files);
    const auto impact = editor.preview(child);
    REQUIRE(impact.instances.size() == 2);
    CHECK(impact.instances[0].name_path == "/Load/");
    CHECK(impact.instances[1].name_path == "/Spare/");
    CHECK(impact.instances[0].uuid_path != impact.instances[1].uuid_path);
    auto partial = impact;
    partial.instances.pop_back();
    const SchematicGesture change{child, {label("RESET", 0, 0)}};
    CHECK_THROWS(editor.apply(change));
    CHECK_THROWS(editor.apply(change, partial));
    CHECK(editor.files() == files);
    editor.bind_erc(editor.revision(), report(impact.instances[1].uuid_path));
    CHECK(editor.select(0).sheet == impact.instances[1]);
    CHECK(editor.apply(change, impact));
    CHECK(editor.files().at(main_file) == files.at(main_file));
    CHECK(editor.markers().empty());
    CHECK_THROWS(editor.apply(fix(), impact));
    CHECK_THROWS(editor.undo());
    CHECK_FALSE(editor.preview_redo());
    CHECK(editor.undo(editor.preview_undo()));
    CHECK_FALSE(editor.preview_undo());
    CHECK_THROWS(editor.redo());
    CHECK(editor.redo(editor.preview_redo()));
    CHECK(editor.undo(editor.preview_undo()));
    CHECK(editor.files() == files);
    CHECK_THROWS(editor.apply(change, impact));
    CHECK_THROWS(editor.preview("missing"));
    files.erase(child);
    CHECK_THROWS(SchematicEditor(main_file, files));
    files[child] = files.at(main_file);
    CHECK_THROWS(SchematicEditor(main_file, files));
    CHECK_THROWS(SchematicEditor("../circuit.kicad_sch", files));
}

TEST_CASE("A child of a shared sheet has a path for each parent", "[item420]") {
    auto files = sheets(true);
    auto nested = sheets().at(main_file);
    nested.replace(nested.find(child), child.size(), "leaf.kicad_sch");
    files["leaf.kicad_sch"] = files.at(child);
    files[child] = nested;
    SchematicEditor editor(main_file, files);
    const auto impact = editor.preview("leaf.kicad_sch");
    REQUIRE(impact.instances.size() == 2);
    CHECK(impact.instances[0].name_path == "/Load/Load/");
    CHECK(impact.instances[1].name_path == "/Spare/Load/");
    CHECK(impact.instances[0].uuid_path != impact.instances[1].uuid_path);
    CHECK_THROWS(editor.apply({"leaf.kicad_sch", {label("SIG", 0, 0)}}, editor.preview(child)));
    CHECK(editor.files() == files);
}

TEST_CASE("Replace geometry and change labels in one step", "[item420]") {
    SchematicEditor editor(main_file, sheets());
    auto segment = wire(0, 0, 10, 0);
    segment.uuid = deterministic_schematic_uuid("test", "segment");
    SchematicBus bus{12, 2, 12, 20, 0, "default", deterministic_schematic_uuid("test", "bus")};
    SchematicBusEntry entry{10, 0, 2, 2, 0, "default", deterministic_schematic_uuid("test", "entry")};
    auto net = label("D0", 0, 0);
    net.uuid = deterministic_schematic_uuid("test", "net");
    REQUIRE(editor.apply({child, {segment, bus, entry, net}}));
    const auto before = editor.files();
    SchematicLabelUpdate rename;
    rename.target_uuid = net.uuid;
    rename.text = "D1";
    segment.x2_mm = entry.x_mm = 15;
    bus.x1_mm = bus.x2_mm = 17;
    CHECK(editor.apply({child, {
        RemoveSchematicObject{Kind::Wire, segment.uuid}, segment,
        RemoveSchematicObject{Kind::Bus, bus.uuid}, bus,
        RemoveSchematicObject{Kind::BusEntry, entry.uuid}, entry, rename
    }}));
    const auto root = parse_kicad_sexpr(editor.files().at(child));
    CHECK(root.find("label")->atom_at(1) == "D1");
    CHECK(root.find("bus_entry")->find("at")->number_at(1) == 15);
    CHECK(root.find("bus")->find("pts")->find("xy")->number_at(1) == 17);
    CHECK(root.find("wire")->find("pts")->find_all("xy").at(1)->number_at(1) == 15);
    CHECK(root.find_all("junction").empty());
    CHECK_THROWS(editor.apply({child, {segment}}));
    CHECK(editor.undo());
    CHECK(editor.files() == before);
    const auto nc = deterministic_schematic_uuid("test", "nc");
    const auto resistor = part("Device:R", "R1", "1k", 10, 10);
    CHECK(editor.apply({child, {resistor, SchematicNoConnect{10, 6.19, nc}}}));
    CHECK(editor.apply({child, {RemoveSchematicObject{Kind::Label, net.uuid},
                                RemoveSchematicObject{Kind::Symbol, resistor.uuid},
                                RemoveSchematicObject{Kind::NoConnect, nc}}}));
    CHECK_THROWS(editor.apply({child, {RemoveSchematicObject{Kind::Label, {}}}}));
    CHECK_THROWS(editor.apply({child, {RemoveSchematicObject{Kind::Junction, nc}}}));
}

TEST_CASE("A new edit or a history step cancels the ERC selection", "[item420]") {
    auto editor = circuit();
    const auto instance = editor.preview(child).instances.at(0);
    const auto json = report(instance.uuid_path);
    const auto rev = editor.revision();
    editor.bind_erc(rev, json);
    REQUIRE(editor.markers().size() == 2);
    const auto pin = editor.select(0);
    CHECK(pin.sheet == instance);
    CHECK(pin.type == "pin_not_connected");
    CHECK(pin.x_mm == 50.8);
    CHECK(pin.y_mm == 54.61);
    CHECK(editor.select(1).x_mm == 0);
    CHECK(editor.select(1).y_mm == -2.54);
    CHECK(editor.selection() == 1);
    CHECK_THROWS(editor.select(2));
    CHECK_THROWS(editor.bind_erc(rev, "{"));
    CHECK_THROWS(editor.bind_erc(rev, report("/unknown")));
    auto wrong_units = json;
    wrong_units.replace(json.find("\"mm\""), 4, "\"in\"");
    CHECK_THROWS(editor.bind_erc(rev, wrong_units));
    CHECK_THROWS(editor.apply({child, {RemoveSchematicObject{Kind::Wire, "missing"}}}));
    CHECK(editor.markers().size() == 2);
    const auto faulty = editor.files();
    REQUIRE(editor.apply(fix()));
    const auto fixed = editor.files();
    CHECK(editor.markers().empty());
    CHECK_FALSE(editor.selection());
    CHECK_THROWS(editor.select(0));
    CHECK_THROWS(editor.bind_erc(rev, json));
    editor.bind_erc(editor.revision(), json);
    CHECK(editor.undo());
    CHECK(editor.markers().empty());
    CHECK(editor.files() == faulty);
    CHECK_THROWS(editor.bind_erc(rev, json));
    editor.bind_erc(editor.revision(), json);
    CHECK(editor.redo());
    CHECK(editor.markers().empty());
    CHECK(editor.files() == fixed);
    CHECK_THROWS(editor.run_erc("kr-no-such-erc-program"));
}

using Pins = std::map<std::string, std::set<std::string>>;

Pins expected_pins() {
    return {{"/DATA0", {"R1.1", "R2.1"}}, {"GND", {"R1.2", "R2.2"}}};
}

TEST_CASE("The sheet pin and the power label connect both resistors", "[item420]") {
    auto editor = circuit();
    REQUIRE(editor.apply(fix()));
    const auto nl = kr::extract_schematic_netlist_memory(main_file, editor.files());
    Pins pins;
    for (const auto& net : nl.nets) {
        for (const auto& [ref, number] : net.nodes) {
            if (ref.starts_with("R")) pins[net.name].insert(ref + "." + number);
        }
    }
    CHECK(pins == expected_pins());
    const auto root = kr::parse_kicad_sexpr(editor.files().at(main_file));
    CHECK(root.find_all("bus_entry").size() == 1);
    CHECK(root.find_all("bus").size() == 1);
}

TEST_CASE("KiCad checks the open pin and reads both saved sheets", "[item420][live420]") {
    const auto* output = std::getenv("KR_ITEM420_LIVE_DIR");
    if (!output || !*output) SKIP("Set KR_ITEM420_LIVE_DIR for the KiCad 10.0.9 check.");
    auto editor = circuit();
    const auto instance = editor.preview(child).instances.at(0);
    const auto check_open_pin = [&] {
        editor.run_erc();
        std::size_t errors = 0;
        for (std::size_t i = 0; i < editor.markers().size(); ++i) {
            const auto marker = editor.select(i);
            INFO(marker.description);
            if (marker.severity != "error") continue;
            ++errors;
            CHECK(marker.sheet == instance);
            CHECK(marker.type == "pin_not_connected");
            CHECK(marker.x_mm == 50.8);
            CHECK(marker.y_mm == 54.61);
        }
        REQUIRE(errors == 1);
    };
    check_open_pin();
    REQUIRE(editor.apply(fix()));
    CHECK(editor.markers().empty());
    CHECK_FALSE(editor.selection());
    REQUIRE(editor.undo());
    check_open_pin();
    REQUIRE(editor.redo());
    REQUIRE(editor.markers().empty());
    editor.run_erc();
    for (const auto& marker : editor.markers()) {
        INFO(marker.description);
        CHECK(marker.severity != "error");
    }

    std::vector<GeneratedSchematicFile> saved;
    for (const auto& [name, bytes] : editor.files()) saved.push_back({name, bytes, {}});
    write_schematic_project_files(output, saved);
    SchematicEditor::Files files;
    for (const auto& file : saved) {
        std::ifstream stream(std::filesystem::path(output) / file.relative_path, std::ios::binary);
        REQUIRE(stream.good());
        files[file.relative_path] = std::string(std::istreambuf_iterator<char>(stream), {});
    }
    REQUIRE(files == editor.files());
    SchematicEditor reloaded(main_file, files);
    reloaded.run_erc();
    REQUIRE(reloaded.markers().size() == editor.markers().size());
    for (std::size_t i = 0; i < editor.markers().size(); ++i) {
        const auto a = editor.select(i);
        const auto b = reloaded.select(i);
        CHECK(a.sheet == b.sheet);
        CHECK(a.item_uuid == b.item_uuid);
        CHECK(a.type == b.type);
        CHECK(a.severity == b.severity);
        CHECK(a.x_mm == b.x_mm);
        CHECK(a.y_mm == b.y_mm);
    }

    GuiProcessRunner runner;
    REQUIRE(runner.start("kicad-cli", {"sch", "export", "netlist", "--format", "kicadsexpr",
                                       "-o", "circuit.net", main_file}, output));
    while (runner.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    REQUIRE(runner.snapshot().exit_code == 0);
    std::ifstream stream(std::filesystem::path(output) / "circuit.net");
    REQUIRE(stream.good());
    const auto netlist = parse_kicad_sexpr(std::string(std::istreambuf_iterator<char>(stream), {}));
    REQUIRE(netlist.find("nets"));
    Pins pins;
    for (auto* net : netlist.find("nets")->find_all("net")) {
        for (auto* node : net->find_all("node")) {
            pins[net->find("name")->atom_at(1)].insert(node->find("ref")->atom_at(1) + "." +
                                                       node->find("pin")->atom_at(1));
        }
    }
    CHECK(pins == expected_pins());
}

}  // namespace

TEST_CASE("KiCad checks all built-in symbols with the project library", "[item420][item1044][live420]") {
    if (!std::getenv("KR_ITEM420_LIVE_DIR")) SKIP("Set KR_ITEM420_LIVE_DIR for live ERC.");
    SchematicProjectSpec spec;
    spec.project_name = "all";
    spec.root_sheet.file_name = "all.kicad_sch";
    int i = 0;
    for (const auto& [id, lib] : builtin_schematic_symbols()) {
        const double x = 25.4 + 38.1 * (i % 6);
        const double y = 25.4 + 31.75 * (i / 6);
        spec.root_sheet.symbols.push_back(part(id, lib.ref_prefix + std::to_string(++i), lib.default_value, x, y));
        for (const auto& pin : lib.pins)
            spec.root_sheet.no_connects.push_back({x + pin.at_x_mm, y - pin.at_y_mm, {}});
    }
    REQUIRE(i == 30);
    const auto file = generate_schematic_project(spec).front();
    SchematicEditor editor(file.relative_path, {{file.relative_path, file.content}});
    editor.run_erc("kicad-cli", true);
    for (const auto& marker : editor.markers()) FAIL_CHECK(marker.description);
    CHECK(editor.markers().empty());
}
