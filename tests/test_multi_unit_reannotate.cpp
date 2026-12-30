// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/multi_unit_reannotate.hpp"
#include "kr/schematic_writer.hpp"
#include "kicad_drc.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <tuple>

namespace {
using namespace kr;

std::string uid(const std::string& key) {
    return deterministic_schematic_uuid("649", key);
}

void replace_once(std::string& text, const std::string& before, const std::string& after) {
    const auto pos = text.find(before);
    REQUIRE(pos != std::string::npos);
    text.replace(pos, before.size(), after);
}

const auto left = uid("left");
const auto right = uid("right");
const auto fabric = uid("fabric");
const auto child = uid("child");

struct Fixture {
    SchematicProjectSpec spec;
    UnitProject project;
    std::vector<std::string> footprints;

    Fixture() {
        spec.project_name = "gates";
        project.root_file = spec.root_sheet.file_name = "gates.kicad_sch";
        auto& sub = spec.root_sheet.sub_sheets.emplace_back();
        sub.sheetname = "Analog";
        sub.sheetfile = "analog.kicad_sch";
        sub.uuid = child;
        sub.x_mm = 200.66;
        sub.y_mm = 25.4;
        spec.child_sheets.emplace_back().file_name = sub.sheetfile;
        project.pcb = R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6)) (paper "A4")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.SilkS" user "F.Silkscreen")
            (39 "F.Mask" user) (44 "Edge.Cuts" user) (49 "F.Fab" user))
          (setup (pad_to_mask_clearance 0))
          (gr_rect (start 10 10) (end 155 145) (stroke (width 0.05) (type solid)) (fill no)
            (layer "Edge.Cuts") (uuid "10000000-0000-4000-8000-000000000649"))
        )";
        add(left, "U3", "Quad", 30, 30);
        add(right, "U1", "Quad", 60, 30);
        add(fabric, "U2", "Banks", 30, 80);
        for (int i : {0, 1}) {
            const std::string net = i ? "VSS" : "VDD";
            auto& flag = spec.root_sheet.symbols.emplace_back();
            flag.reference = "#FLG0" + std::to_string(i + 1);
            flag.lib_id = "power:PWR_FLAG";
            flag.x_mm = 200.66;
            flag.y_mm = 101.6 + i * 12.7;
            auto& label = spec.root_sheet.global_labels.emplace_back();
            label.text = net;
            label.x_mm = flag.x_mm;
            label.y_mm = flag.y_mm;
            const auto y = std::to_string(54 + 2 * i);
            project.pcb += "(segment (start 30 " + y + ") (end 60 " + y +
                           ") (width 0.25) (layer \"F.Cu\") (net \"" + net + "\") (uuid \"" + uid(net) + "\"))\n";
        }
    }

    void add(const std::string& id, const std::string& ref, const std::string& kind,
             int x, int y, bool bottom = false, bool locked = false) {
        const bool amp = kind == "Quad";
        const bool bank = kind == "Banks";
        const int units = amp ? 5 : bank ? 8 : 1;
        const auto lib_id = "Test:" + kind;
        auto& lib = spec.shared_lib_symbols.emplace_back();
        lib.lib_id = lib_id;
        lib.default_value = kind;
        lib.default_footprint = "Test:" + kind + "Package";
        auto& package = project.packages[id];
        project.bom[id] = {ref, kind, false};
        project.variants["Full"][id] = {ref, kind, false};
        if (bank) project.variants["Lite"][id] = {ref, "Alt", true};
        const std::string layer = bottom ? "B.Cu" : "F.Cu";
        std::string fp = "(footprint \"" + lib.default_footprint + "\" (layer \"" + layer +
            "\") (uuid \"" + id + "\") (at " + std::to_string(x) + " " + std::to_string(y) +
            ") (property \"Reference\" \"" + ref + "\" (at 0 -3 0) (layer \"F.SilkS\") (effects (font (size 1 1))))"
            " (property \"Value\" \"" + kind + "\" (at 0 -5 0) (layer \"F.Fab\") (effects (font (size 1 1))))"
            " (attr smd) ";
        if (locked) fp += "(locked yes)";
        int index = 0;
        for (int n = 1; n <= units; ++n) {
            const bool power = amp && n == units;
            const bool on_child = n % 2 == 0;
            auto& sheet = on_child ? spec.child_sheets.front() : spec.root_sheet;
            auto& symbol = sheet.symbols.emplace_back();
            symbol.uuid = uid(id + "/" + std::to_string(n));
            symbol.reference = ref;
            symbol.lib_id = lib_id;
            symbol.value = kind;
            symbol.footprint = lib.default_footprint;
            symbol.unit = n;
            symbol.x_mm = 25.4 + 25.4 * footprints.size();
            symbol.y_mm = 25.4 + 15.24 * n;
            const auto path = (on_child ? "/" + child : "") + "/" + symbol.uuid;
            package.slots.push_back({path, power ? "" : amp ? "amp" : bank ? "bank" : "single", power});
            if (n == 1) fp += "(path \"" + path + "\") (sheetname \"/\") (sheetfile \"gates.kicad_sch\")";
            const int count = power ? 2 : amp ? 3 : 1;
            for (int i = 0; i < count; ++i) {
                auto& pin = lib.pins.emplace_back();
                pin.unit = n;
                pin.number = std::to_string(++index);
                pin.name = power ? (i ? "VSS" : "VDD") : amp ? (i == 2 ? "OUT" : i ? "-" : "+") : "IO";
                pin.electrical_type = power ? "power_in" : amp ? (i == 2 ? "output" : "passive") :
                                      bank && n > 4 ? "output" : "bidirectional";
                pin.at_x_mm = -5.08;
                pin.at_y_mm = i * 2.54;
                auto& label = sheet.global_labels.emplace_back();
                label.text = power ? pin.name : "NET_" + ref + "_" + pin.number;
                label.x_mm = symbol.x_mm + pin.at_x_mm;
                label.y_mm = symbol.y_mm - pin.at_y_mm;
                fp += "(pad \"" + pin.number + "\" smd rect (at 0 " + std::to_string(2 * (index - 1)) +
                      ") (size 1 1) (layers \"" + layer + "\") (net \"" + label.text + "\") (pinfunction \"" +
                      pin.name + "\") (pintype \"" + pin.electrical_type + "\") (uuid \"" +
                      uid(id + "pad" + pin.number) + "\"))\n";
            }
        }
        footprints.push_back(fp + ")\n");
    }

    UnitProject finish(bool reverse = false) {
        for (const auto& file : generate_schematic_project(spec)) project.sheets[file.relative_path] = file.content;
        if (reverse) std::reverse(footprints.begin(), footprints.end());
        for (const auto& fp : footprints) project.pcb += fp;
        project.pcb += ")\n";
        return project;
    }
};

std::string path(const UnitProject& p, const std::string& id, std::size_t unit) {
    return p.packages.at(id).slots.at(unit - 1).path;
}

auto connectivity(const UnitProject& p) {
    std::map<std::pair<std::string, std::string>, std::string> result;
    for (const auto& fp : read_kicad_pcb(p.pcb).footprints)
        for (const auto& pad : fp.pads) result[{fp.uuid, pad.pad_number}] = pad.net_name;
    return result;
}

TEST_CASE("Four amplifiers and eight bank units share three physical identities", "[multi_unit]") {
    auto project = Fixture().finish();
    MultiUnitPackager::validate(project);
    CHECK(project.packages.size() == 3);
    const auto before = project;
    auto swap = MultiUnitPackager::preview_swap(project, path(project, left, 1), path(project, right, 2));
    CHECK(project == before);
    REQUIRE(swap.moves().size() == 6);
    auto expected = connectivity(project);
    for (const auto& move : swap.moves()) {
        CHECK(move.net == connectivity(before).at({move.from_uuid, move.from_pad}));
        expected.at({move.to_uuid, move.to_pad}) = move.net;
    }
    swap.apply(project);
    CHECK(path(project, left, 1) == path(before, right, 2));
    CHECK(path(project, right, 2) == path(before, left, 1));
    CHECK(connectivity(project) == expected);
    CHECK(project.bom == before.bom);
    CHECK(project.variants == before.variants);
    CHECK(project.pcb.find("(path \"" + path(before, right, 2) + "\")") != std::string::npos);
    swap.undo(project);
    CHECK(project == before);
}

TEST_CASE("Geographical cycles update all slots and sparse BOMs", "[multi_unit]") {
    auto project = Fixture().finish();
    const auto before = project;
    const auto edit = GeoReannotator::preview(project);
    REQUIRE(edit.renames().size() == 3);
    CHECK(edit.renames().at(left) == RefDesRename{"U3", "U1"});
    CHECK(edit.renames().at(right) == RefDesRename{"U1", "U2"});
    CHECK(edit.renames().at(fabric) == RefDesRename{"U2", "U3"});
    edit.apply(project);
    CHECK(connectivity(project) == connectivity(before));
    CHECK(project.packages == before.packages);
    CHECK(project.variants.at("Lite").at(fabric) == UnitBomRow{"U3", "Alt", true});
    CHECK(project.variants.at("Full") == project.bom);
    const auto netlist = extract_schematic_netlist_memory(project.root_file, project.sheets);
    REQUIRE(netlist.components.size() == 18);
    for (const auto& [id, package] : project.packages) {
        const auto& ref = project.bom.at(id).reference;
        for (const auto& slot : package.slots)
            CHECK(std::count_if(netlist.components.begin(), netlist.components.end(), [&](const auto& c) {
                return c.path == slot.path && c.reference == ref;
            }) == 1);
    }
    CHECK(GeoReannotator::preview(project).result() == project);
    edit.undo(project);
    CHECK(project == before);
}

struct TemporaryFiles {
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
        ("kr649-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporaryFiles() { REQUIRE(std::filesystem::create_directory(dir)); }
    ~TemporaryFiles() { std::filesystem::remove_all(dir); }
};

TEST_CASE("Live electrical and board parity after swap and geographical rename", "[multi_unit][live649]") {
    const auto cli = krtest::find_kicad_cli();
    if (cli.empty()) {
        REQUIRE_FALSE(krtest::require_live_kicad());
        SKIP("External board checker unavailable");
    }
    auto p = Fixture().finish();
    TemporaryFiles files;
    auto verify = [&] {
        for (const auto& [file, text] : p.sheets) std::ofstream(files.dir / file) << text;
        std::ofstream(files.dir / "gates.kicad_pcb") << p.pcb;
        for (const bool board : {false, true}) {
            const auto report = files.dir / "report.txt";
            const auto input = files.dir / (board ? "gates.kicad_pcb" : "gates.kicad_sch");
            const auto command = "\"" + cli + (board ? "\" pcb drc --schematic-parity" : "\" sch erc") +
                " --severity-error --exit-code-violations --output \"" + report.string() + "\" \"" + input.string() + "\"";
            const auto rc = krtest::run_cmd_quiet(command);
            std::ifstream in(report);
            const std::string summary{std::istreambuf_iterator<char>(in), {}};
            INFO(summary);
            CHECK(rc == 0);
        }
    };
    MultiUnitPackager::preview_swap(p, path(p, left, 1), path(p, right, 2)).apply(p);
    verify();
    GeoReannotator::preview(p).apply(p);
    verify();
}

TEST_CASE("An inconsistent revision cannot yield a partial rename", "[multi_unit]") {
    auto p = Fixture().finish();
    auto& slots = p.packages.at(left).slots;
    SECTION("missing gate") { slots.erase(slots.begin() + 1); }
    SECTION("duplicate owner") { slots[2].path = slots[0].path; }
    SECTION("missing power unit") { slots.pop_back(); }
    SECTION("unowned rails") { slots.back().power = false; }
    SECTION("second power unit") { slots.front().power = true; }
    SECTION("swappable supply") { slots.back().swap_group = "amp"; }
    SECTION("incomplete board") { p.packages.erase(right); }
    SECTION("stale pin net") { replace_once(p.pcb, "NET_U3_2", "NET_U3_3"); }
    SECTION("wrong electrical class") { replace_once(p.pcb, "(pintype \"passive\")", "(pintype \"output\")"); }
    SECTION("duplicate pad") { replace_once(p.pcb, "(pad \"2\"", "(pad \"1\""); }
    SECTION("orphaned sheet") { p.sheets.erase("analog.kicad_sch"); }
    SECTION("edited child instance") { replace_once(p.sheets.at("analog.kicad_sch"), "(reference \"U3\")", "(reference \"U4\")"); }
    SECTION("unrelated board UUID") { replace_once(p.pcb, right, uid("unknown")); }
    SECTION("duplicate reference") { replace_once(p.pcb, "\"U1\"", "\"U3\""); }
    SECTION("partial BOM") { p.bom.erase(right); }
    SECTION("stale variant") { p.variants.at("Lite").at(fabric).reference = "U1"; }
    SECTION("orphaned override") { p.variants.at("Full")[uid("lost")] = {"U1", "", true}; }
    const auto original = p;
    CHECK_THROWS(GeoReannotator::preview(p));
    CHECK(p == original);
}

TEST_CASE("Cross-sheet banks and gates exchange only equivalent terminals", "[multi_unit]") {
    auto p = Fixture().finish();
    const auto original = p;
    const auto a = path(p, fabric, 1);
    const auto b = path(p, fabric, 4);
    const auto edit = MultiUnitPackager::preview_swap(p, a, b);
    CHECK(edit.moves() == std::vector<UnitPinMove>{
        {a, "bidirectional", "NET_U2_1", fabric, "1", fabric, "4"},
        {b, "bidirectional", "NET_U2_4", fabric, "4", fabric, "1"}});
    edit.apply(p);
    CHECK(connectivity(p).at({fabric, "4"}) == "NET_U2_1");
    CHECK(connectivity(p).at({fabric, "1"}) == "NET_U2_4");
    edit.undo(p);
    CHECK(p == original);
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, a, path(p, fabric, 5)));
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, a, path(p, right, 2)));
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, path(p, left, 5), path(p, right, 5)));
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, a, a));
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, a, "/missing"));
    CHECK(p == original);
    p.bom.clear();
    p.variants.clear();
    const auto without_bom = MultiUnitPackager::preview_swap(p, a, b);
    CHECK(without_bom.moves() == edit.moves());
    CHECK(without_bom.result().bom.empty());
}

TEST_CASE("Package compatibility covers supply rails, copper and all assembly options", "[multi_unit]") {
    auto p = Fixture().finish();
    SECTION("same group assigned to unrelated devices") {
        p.packages.at(fabric).slots[0].swap_group = "amp";
        CHECK_THROWS(MultiUnitPackager::preview_swap(p, path(p, fabric, 1), path(p, right, 2)));
        return;
    }
    SECTION("different positive supply") {
        auto& root = p.sheets.at(p.root_file);
        replace_once(root, "(global_label \"VDD\"", "(global_label \"LOW\"");
        replace_once(p.pcb, "(net \"VDD\") (pinfunction", "(net \"LOW\") (pinfunction");
    }
    SECTION("routed signal") {
        p.pcb.insert(p.pcb.rfind(')'), R"((segment (start 30 30) (end 35 30) (width 0.25)
                         (layer "F.Cu") (net "NET_U3_1")))");
    }
    SECTION("different stuffing") { p.variants.at("Full").at(right).dnp = true; }
    SECTION("different alternate") { p.variants.at("Lite")[left] = {"U3", "Other", false}; }
    SECTION("different default part numbers") { p.bom.at(left).part_number = "Other"; }
    MultiUnitPackager::validate(p);
    const auto original = p;
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, path(p, left, 1), path(p, right, 2)));
    CHECK(p == original);
}

TEST_CASE("Apply and Undo require every byte of the approved revision", "[multi_unit]") {
    auto p = Fixture().finish();
    const auto rename = GeoReannotator::preview(p);
    const auto swap = MultiUnitPackager::preview_swap(p, path(p, left, 1), path(p, right, 2));
    SECTION("edited sheet file") { p.sheets.at("analog.kicad_sch") += "\n"; }
    SECTION("edited board file") { p.pcb += "\n"; }
    SECTION("edited override") { p.variants.at("Lite").at(fabric).dnp = false; }
    SECTION("edited assignment") { p.packages.at(right).fixed_reference = true; }
    SECTION("intervening edit after commit") {
        rename.apply(p);
        p.sheets.at(p.root_file) += "\n";
    }
    const auto edited = p;
    CHECK_THROWS(rename.apply(p));
    CHECK_THROWS(swap.apply(p));
    CHECK_THROWS(rename.undo(p));
    CHECK(p == edited);
}

TEST_CASE("Geographical scan directions, prefix counters, face ordering and snake reset", "[multi_unit]") {
    const auto fourth = uid("fourth");
    const auto back1 = uid("back1");
    const auto back2 = uid("back2");
    const auto other = uid("other");
    Fixture f;
    f.add(fourth, "U5", "Single", 60, 80);
    f.add(back1, "U6", "Single", 30, 20, true);
    f.add(back2, "U4", "Single", 60, 20, true);
    f.add(other, "R9", "Single", 10, 10);
    auto copy = f;
    const auto p = f.finish();
    const auto reversed = copy.finish(true);
    auto order = [&](GeoScan scan, const std::vector<std::string>& ids) {
        const auto edit = GeoReannotator::preview(p, scan);
        CHECK(edit.renames() == GeoReannotator::preview(reversed, scan).renames());
        CHECK(edit.renames().at(other).new_ref == "R1");
        std::size_t n = 0;
        for (const auto& id : ids) CHECK(edit.renames().at(id).new_ref == "U" + std::to_string(++n));
    };
    order({}, {left, right, fabric, fourth, back1, back2});
    order({.along = GeoScan::Axis::Y}, {left, fabric, right, fourth, back1, back2});
    order({.snake = true}, {right, left, fabric, fourth, back1, back2});
    order({.along = GeoScan::Axis::Y, .snake = true}, {fabric, left, right, fourth, back1, back2});
    order({.bottom_first = true, .reverse_x = true}, {back2, back1, right, left, fourth, fabric});
    order({.reverse_y = true}, {fabric, fourth, left, right, back1, back2});
}

TEST_CASE("Fixed references, DNP policy and ties remain deterministic", "[multi_unit]") {
    Fixture f;
    const auto tie = uid("tie");
    const auto locked = uid("locked");
    f.add(tie, "U8", "Single", 30, 30);
    f.add(locked, "U4", "Single", 80, 80, false, true);
    auto p = f.finish();
    p.packages.at(right).fixed_reference = true;
    const auto edit = GeoReannotator::preview(p, {.fix_dnp = true});
    CHECK(edit.renames().at(right).new_ref == "U1");
    CHECK(edit.renames().at(fabric).new_ref == "U2");
    CHECK(edit.renames().at(locked).new_ref == "U4");
    CHECK(edit.renames().at(std::min(left, tie)).new_ref == "U3");
    CHECK(edit.renames().at(std::max(left, tie)).new_ref == "U5");
    CHECK(GeoReannotator::preview(p).renames().at(fabric).new_ref == "U5");
    p.bom.clear();
    p.variants.clear();
    CHECK(GeoReannotator::preview(p, {.fix_dnp = true}).renames().at(fabric).new_ref == "U5");
}

TEST_CASE("Embedded board variant reference fields follow their physical owner", "[multi_unit]") {
    auto p = Fixture().finish();
    const std::string variant = R"((variant (name "Lite") (dnp yes)
        (field (name "Reference") (value "U3")) (field (name "MPN") (value "U3"))))";
    replace_once(p.pcb, "(attr smd)", "(attr smd)" + variant);
    CHECK(GeoReannotator::preview(p, {.fix_dnp = true}).renames().at(left).new_ref == "U3");
    const auto edit = GeoReannotator::preview(p);
    CHECK(edit.result().pcb.find(R"((name "Reference") (value "U1"))") != std::string::npos);
    CHECK(edit.result().pcb.find(R"((name "MPN") (value "U3"))") != std::string::npos);
    replace_once(p.pcb, "(value \"U3\")", "(value \"U8\")");
    CHECK_THROWS(GeoReannotator::preview(p));
}

TEST_CASE("Two occurrences of one sheet symbol retain independent package identities", "[multi_unit]") {
    SchematicProjectSpec spec;
    UnitProject p;
    spec.root_sheet.uuid = uid("root");
    p.root_file = spec.root_sheet.file_name = "shared.kicad_sch";
    auto& sheet = spec.child_sheets.emplace_back();
    sheet.file_name = "channel.kicad_sch";
    auto& lib = sheet.lib_symbols.emplace_back();
    lib.lib_id = "Test:Single";
    auto& pin = lib.pins.emplace_back();
    pin.number = "1";
    pin.name = "IO";
    auto& symbol = sheet.symbols.emplace_back();
    symbol.uuid = uid("shared symbol");
    symbol.lib_id = lib.lib_id;
    symbol.reference = "U2";
    symbol.value = "Single";
    symbol.footprint = "Test:Pad";
    p.pcb = "(kicad_pcb (version 20260206) (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))";
    for (int i : {0, 1}) {
        const auto& id = i ? right : left;
        const std::string ref = i ? "U1" : "U2";
        auto& sub = spec.root_sheet.sub_sheets.emplace_back();
        sub.sheetname = i ? "B" : "A";
        sub.uuid = uid(sub.sheetname);
        sub.sheetfile = sheet.file_name;
        const auto instance = "/" + sub.uuid + "/" + symbol.uuid;
        p.packages[id].slots.push_back({instance, "logic", false});
        p.pcb += "(footprint \"Test:Pad\" (layer \"F.Cu\") (at " + std::to_string(10 + i * 10) +
                 " 10) (uuid \"" + id + "\") (path \"" + instance + "\") (property \"Reference\" \"" +
                 ref + "\") (property \"Value\" \"Single\") (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\")))";
    }
    p.pcb += ")";
    for (const auto& file : generate_schematic_project(spec)) p.sheets[file.relative_path] = file.content;
    auto& raw = p.sheets.at(sheet.file_name);
    const std::string first = "(path \"/" + spec.root_sheet.uuid + "/" + uid("A") + "\"";
    replace_once(raw, first, "(path \"/" + spec.root_sheet.uuid + "/" + uid("B") +
                 "\" (reference \"U1\") (unit 1))" + first);
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, path(p, left, 1), path(p, right, 1)));
    const auto edit = GeoReannotator::preview(p);
    const auto& next = edit.result().sheets.at(sheet.file_name);
    CHECK(next.find("(property \"Reference\" \"U1\"") != std::string::npos);
    CHECK(next.find(uid("B") + "\" (reference \"U2\")") != std::string::npos);
    CHECK(edit.result().packages == p.packages);
    replace_once(raw, "(property \"Reference\" \"U2\"", "(property \"Reference\" \"U9\"");
    CHECK_THROWS(GeoReannotator::preview(p));
}

TEST_CASE("A hidden substitution or conflicting fittedness refuses a swap", "[multi_unit]") {
    auto p = Fixture().finish();
    const std::string field = R"((variant (name "Other") (field (name "MPN") (value "A"))))";
    replace_once(p.pcb, "(attr smd)", "(attr smd)" + field);
    const auto after_first = p.pcb.find(field) + field.size();
    const auto second = p.pcb.find("(attr smd)", after_first);
    REQUIRE(second != std::string::npos);
    p.pcb.insert(second, R"((variant (name "Other") (field (name "MPN") (value "B"))))");
    MultiUnitPackager::validate(p);
    CHECK_THROWS(MultiUnitPackager::preview_swap(p, path(p, left, 1), path(p, right, 2)));
    p.variants["Other"][left] = {"U3", "A", true};
    CHECK_THROWS(GeoReannotator::preview(p));
}

TEST_CASE("A reference-derived net name that would drift aborts the staged edit", "[multi_unit]") {
    Fixture f;
    auto& sheet = f.spec.root_sheet;
    auto& wire = sheet.wires.emplace_back();
    wire.x1_mm = sheet.global_labels[0].x_mm;
    wire.y1_mm = sheet.global_labels[0].y_mm;
    wire.x2_mm = sheet.global_labels[1].x_mm;
    wire.y2_mm = sheet.global_labels[1].y_mm;
    sheet.global_labels.erase(sheet.global_labels.begin(), sheet.global_labels.begin() + 2);
    auto p = f.finish();
    replace_once(p.pcb, "NET_U3_1", "Net-(U3-+)");
    replace_once(p.pcb, "NET_U3_2", "Net-(U3-+)");
    MultiUnitPackager::validate(p);
    const auto original = p;
    CHECK_THROWS(GeoReannotator::preview(p));
    CHECK(p == original);
}

TEST_CASE("Signal pin roles and power ownership cannot be inferred from equal pin counts", "[multi_unit]") {
    Fixture f;
    SECTION("same electrical type with opposite polarity") {
        for (auto& lib : f.spec.shared_lib_symbols) {
            if (lib.lib_id == "Test:Quad") std::swap(lib.pins[3].name, lib.pins[4].name);
        }
        auto p = f.finish();
        MultiUnitPackager::validate(p);
        CHECK_THROWS(MultiUnitPackager::preview_swap(p, path(p, left, 1), path(p, right, 2)));
    }
    SECTION("two units both claiming a supply") {
        for (auto& lib : f.spec.shared_lib_symbols)
            if (lib.lib_id == "Test:Banks") lib.pins[0].electrical_type = lib.pins[1].electrical_type = "power_in";
        auto p = f.finish();
        for (std::size_t n = 0; n < 2; ++n) {
            auto& slot = p.packages.at(fabric).slots[n];
            slot.power = true;
            slot.swap_group.clear();
            replace_once(p.pcb, "(pintype \"bidirectional\")", "(pintype \"power_in\")");
        }
        CHECK_THROWS(MultiUnitPackager::validate(p));
    }
}

}  // namespace
