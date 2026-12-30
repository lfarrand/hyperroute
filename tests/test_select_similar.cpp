// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/select_similar.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <limits>
#include <random>

namespace {
using namespace kr;
using enum SimilarTest;
using enum SimilarExclusion;
using Ids = std::vector<std::string>;
namespace fs = std::filesystem;

const std::string original = R"((kicad_pcb (version 20260206)
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net "GND") (net "CLK") (net "DATA")
  (footprint "R:0603" (layer "F.Cu") (uuid r1)
    (property "Reference" "R1") (property "Value" "1k" (hide yes))
    (property "MPN" "A") (property "Lot" "123")
    (pad "1" thru_hole circle (uuid p1) (at 0 0) (size 2 2) (drill 1) (layers "*.Cu") (net "GND"))
    (pad "1" thru_hole circle (uuid p2) (at 3 0) (size 2 2) (drill 1) (layers "*.Cu") (net "GND"))
    (pad "1" thru_hole circle (uuid p3) (at 6 0) (size 2 2) (drill 1) (layers "*.Cu") (net "CLK")))
  (footprint "R:0603" (layer "F.Cu") (uuid r2)
    (property "Reference" "R2") (property "Value" "2k") (property "MPN" "A"))
  (footprint "R:0603" (layer "F.Cu") (uuid r3) (locked yes)
    (property "Reference" "R3") (property "Value" "1k") (property "MPN" "B")
    (pad "1" thru_hole circle (uuid p4) (size 2 2) (drill 1) (layers "*.Cu") (net "GND")))
  (footprint "R:0603" (layer "B.Cu") (uuid r4) (property "Value" "1k"))
  (footprint "C:0603" (layer "F.Cu") (uuid c1) (property "Value" "1k"))
  (segment (uuid s1) (start 0 0) (end 1 0) (width 0.2) (layer "F.Cu") (net "CLK"))
  (segment (uuid s2) (start 0 1) (end 1 1) (width 0.3) (layer "F.Cu") (net "DATA"))
  (arc (uuid a) (start 1 0) (mid 2 1) (end 3 0) (width 0.2) (layer "F.Cu") (net "CLK"))
  (via (uuid v1) (at 1 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND"))
  (via (uuid v2) (at 2 2) (size 0.6) (drill 0.4) (layers "F.Cu" "B.Cu") (net "GND"))
)
)";

struct Board {
    static fs::path unique_dir() {
        static std::atomic<std::uint64_t> seq{0};
        return fs::temp_directory_path() /
            ("kr-similar-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
             std::to_string(std::random_device{}()) + "-" + std::to_string(++seq));
    }
    fs::path dir = unique_dir();
    fs::path path = dir / "test.kicad_pcb";
    GuiDocument doc;
    SimilarQuery parts{"uuid:r1", {{"Type", Equal}, {"Footprint", Equal}, {"Side", Equal}}};

    Board() {
        REQUIRE(fs::create_directory(dir));
        std::ofstream(path, std::ios::binary) << original;
        std::ofstream(dir / "test.kicad_pro") << R"({"net_settings":{"netclass_assignments":{
            "CLK":"Fast","DATA":"Fast","GND":"Power"}}})";
        doc.open(path);
    }
    ~Board() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        CHECK_FALSE(ec);
    }
    std::string text() const { return doc.snapshot().design->board; }
};

TEST_CASE_METHOD(Board, "A template masks other objects and counts each exclusion once", "[item435]") {
    const auto result = SelectSimilar(doc, parts).selection();
    CHECK(result.matched == Ids{"uuid:r1", "uuid:r2", "uuid:r3"});
    CHECK(result.editable == Ids{"uuid:r1", "uuid:r2"});
    CHECK(result.masked == Ids{"uuid:p1", "uuid:p2", "uuid:p3", "uuid:p4", "uuid:r4", "uuid:c1",
                               "uuid:s1", "uuid:s2", "uuid:a", "uuid:v1", "uuid:v2"});
    REQUIRE(result.excluded.size() == 1);
    CHECK(result.excluded.at("uuid:r3") == std::vector{Locked});
    REQUIRE(result.shared.size() == 2);
    CHECK_FALSE(result.shared.at("Value"));
    CHECK(result.shared.at("MPN") == SimilarValue{std::string("A")});

    parts.tests["Side"] = Different;
    CHECK(SelectSimilar(doc, parts).selection().editable == Ids{"uuid:r4"});
    parts.tests["Side"] = Any;
    parts.tests["Footprint"] = Different;
    CHECK(SelectSimilar(doc, parts).selection().matched == Ids{"uuid:c1"});
    parts.tests["Footprint"] = Any;
    parts.tests["Locked"] = Equal;
    parts.tests["Value"] = Different;
    CHECK(SelectSimilar(doc, parts).selection().editable == Ids{"uuid:r2"});
    parts.tests["Net"] = Different;
    CHECK(SelectSimilar(doc, parts).selection().matched.empty());
    parts.id = "uuid:missing";
    CHECK_THROWS_AS(SelectSimilar(doc, parts), std::invalid_argument);
}

TEST_CASE_METHOD(Board, "Hidden layers need permission and never override locks", "[item435]") {
    parts.tests["Side"] = Any;
    const HiddenLayers back{"B.Cu"};
    SelectSimilar batch(doc, parts, back);
    REQUIRE(batch.selection().matched.size() == 4);
    CHECK(batch.selection().editable.size() == 2);
    CHECK(batch.selection().excluded.size() == 2);
    CHECK(batch.selection().excluded.at("uuid:r4") == std::vector{HiddenLayer});
    CHECK(batch.preview({{"Value", "5k"}}).changed == Ids{"uuid:r1", "uuid:r2"});
    CHECK_THROWS_AS(batch.apply(), std::logic_error);
    REQUIRE(batch.apply(back));
    CHECK(read_kicad_pcb(text()).footprints.at(3).value == "1k");
    parts.tests["Visible"] = Different;
    parts.include_hidden = true;
    SelectSimilar hidden(doc, parts, back);
    CHECK(hidden.selection().editable == Ids{"uuid:r4"});
    CHECK(hidden.preview({{"Value", "9k"}}).changed == Ids{"uuid:r4"});
    REQUIRE(hidden.apply(back));
    CHECK(read_kicad_pcb(text()).footprints.at(3).value == "9k");
    parts.tests["Visible"] = Any;
    parts.include_hidden = false;
    const auto all = SelectSimilar(doc, parts, {"F.Cu", "B.Cu"}).selection();
    CHECK(all.editable.empty());
    CHECK(all.excluded.at("uuid:r3") == std::vector{Locked, HiddenLayer});
}

TEST_CASE_METHOD(Board, "The preview changes only reviewed atoms and one Undo restores all bytes", "[item435]") {
    SelectSimilar batch(doc, parts);
    const auto revision = doc.revision();
    const SimilarProperties edits{{"Value", "10k"}, {"MPN", "A\"B"}};
    auto expected = original;
    for (auto token : {"\"1k\"", "\"2k\""}) expected.replace(expected.find(token), 4, "\"10k\"");
    for (int i = 0; i < 2; ++i) expected.replace(expected.find("\"A\""), 3, R"("A\"B")");
    const auto& preview = batch.preview(edits);
    CHECK(preview.changed == Ids{"uuid:r1", "uuid:r2"});
    CHECK(preview.text == expected);
    CHECK(text() == original);
    CHECK_FALSE(doc.preview());
    batch.cancel();
    CHECK_FALSE(batch.apply());
    CHECK_FALSE(doc.dirty());
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.revision() == revision);
    CHECK(text() == original);

    CHECK(batch.preview({{"Value", "1k"}}).changed == Ids{"uuid:r2"});
    batch.preview(edits);
    REQUIRE(batch.apply());
    CHECK_FALSE(batch.apply());
    CHECK(text() == expected);
    CHECK(doc.revision() == revision + 1);
    doc.undo();
    CHECK(text() == original);
    CHECK_FALSE(doc.can_undo());
    doc.redo();
    CHECK(text() == expected);
    CHECK_FALSE(doc.can_redo());
    CHECK_THROWS_AS(batch.preview(edits), std::logic_error);
}

TEST_CASE_METHOD(Board, "Invalid edits and obsolete previews cannot replay or consume another command", "[item435]") {
    SelectSimilar batch(doc, parts);
    batch.preview({{"Value", "x"}});
    CHECK_THROWS_AS(batch.preview({{"Value", "x"}, {"Lot", "extra"}}), std::invalid_argument);
    CHECK_FALSE(batch.apply());
    CHECK_THROWS_AS(batch.preview({{"Reference", "R9"}}), std::invalid_argument);
    CHECK_THROWS_AS(batch.preview({{"Value", 3.0}}), std::invalid_argument);
    CHECK(batch.preview({{"MPN", "A"}}).changed.empty());
    CHECK_FALSE(batch.apply());
    CHECK_FALSE(doc.can_undo());

    batch.preview({{"Value", "y"}});
    GuiCommand other;
    other.base_revision = doc.revision();
    other.edits.upsert_properties.push_back({"Other", "kept"});
    doc.stage(other);
    CHECK_THROWS_AS(batch.apply(), std::logic_error);
    REQUIRE(doc.preview());
    doc.accept();
    const auto saved = text();
    CHECK_THROWS_AS(batch.apply(), std::logic_error);
    CHECK(text() == saved);
    doc.undo();
    CHECK_THROWS_AS(batch.apply(), std::logic_error);
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.can_redo());
}

TEST_CASE_METHOD(Board, "Layer, class, type and dimension tests use native copper records", "[item435]") {
    SimilarQuery tracks{"uuid:s1", {{"Class", Equal}, {"Layer", Equal}, {"Width", Equal}}};
    SelectSimilar batch(doc, tracks);
    CHECK(batch.selection().editable == Ids{"uuid:s1", "uuid:a"});
    CHECK(batch.preview({{"Width", 250.0}}).changed == batch.selection().editable);
    REQUIRE(batch.apply());
    const auto board = read_kicad_pcb(text());
    CHECK(board.segments.at(0).width_um == 250);
    CHECK(board.segments.at(1).width_um == 300);
    CHECK(board.arcs.at(0).width_um == 250);
    tracks.tests["Width"] = Different;
    CHECK(SelectSimilar(doc, tracks).selection().editable == Ids{"uuid:s2"});
    tracks.tests["Width"] = Any;
    tracks.tests["Type"] = Different;
    CHECK(SelectSimilar(doc, tracks).selection().editable == Ids{"uuid:a"});
    doc.undo();
    CHECK(text() == original);
}

TEST_CASE_METHOD(Board, "A via is visible on either layer and dimensions change as one pair", "[item435]") {
    const HiddenLayers front{"F.Cu"};
    SimilarQuery vias{"uuid:v1", {{"Type", Equal}, {"Drill", Different}}};
    SelectSimilar batch(doc, vias, front);
    CHECK(batch.selection().editable == Ids{"uuid:v2"});
    CHECK_THROWS_AS(batch.preview({{"Width", "500"}}), std::invalid_argument);
    CHECK_THROWS_AS(batch.preview({{"Width", 400.0}}), std::invalid_argument);
    for (double d : {0.0, -1.0, 0.0001, 200.0001, std::numeric_limits<double>::infinity()}) {
        CHECK_THROWS_AS(batch.preview({{"Drill", d}}), std::invalid_argument);
    }
    batch.preview({{"Width", 800.0}, {"Drill", 650.0}});
    REQUIRE(batch.apply(front));
    const auto board = read_kicad_pcb(text());
    CHECK(board.vias.at(0).drill_um == 300);
    CHECK(board.vias.at(1).drill_um == 650);
    CHECK(board.vias.at(1).size_um == 800);
    doc.undo();
    CHECK(text() == original);
}

TEST_CASE_METHOD(Board, "Repeated pad numbers stay distinct and a locked footprint protects its pads", "[item435]") {
    SimilarQuery pads{"uuid:p1", {{"Type", Equal}, {"Net", Equal}}};
    SelectSimilar batch(doc, pads);
    CHECK(batch.selection().editable == Ids{"uuid:p1", "uuid:p2"});
    CHECK(batch.selection().excluded.at("uuid:p4") == std::vector{Locked});
    CHECK_THROWS_AS(batch.preview({{"Value", "parent"}}), std::invalid_argument);
    auto expected = original;
    for (int i = 0; i < 2; ++i) expected.replace(expected.find("(drill 1)"), 9, "(drill 0.800000)");
    CHECK(batch.preview({{"Drill", 800.0}}).text == expected);
    REQUIRE(batch.apply());
    CHECK(text() == expected);
    doc.undo();
    CHECK(text() == original);
}

TEST_CASE_METHOD(Board, "Duplicate properties are not editable and masks can have no shared key", "[item435]") {
    auto input = original;
    input.insert(input.find("(property \"Value\" \"1k\"))"), "(property \"Value\" \"2k\") ");
    std::ofstream(path, std::ios::binary) << input;
    doc.open(path);
    SelectSimilar batch(doc, {"uuid:r1", {}});
    CHECK(batch.selection().excluded.at("uuid:r4") == std::vector{NoEditableProperty});
    CHECK(batch.selection().shared.empty());
    CHECK_THROWS_AS(batch.preview({{"Value", "test"}}), std::invalid_argument);
    CHECK(text() == input);
}

TEST_CASE("A shared schematic file needs confirmation for every instance and has one Undo", "[item435]") {
    SchematicProjectSpec project;
    project.root_sheet.file_name = "top.kicad_sch";
    auto& child = project.child_sheets.emplace_back();
    child.file_name = "load.kicad_sch";
    for (int i = 0; i < 2; ++i) {
        auto& instance = project.root_sheet.sub_sheets.emplace_back();
        instance.sheetname = "Load" + std::to_string(i);
        instance.sheetfile = child.file_name;
        instance.page = std::to_string(i + 2);
        instance.y_mm = 50 + i * 50;
    }
    for (int i = 1; i <= 3; ++i) {
        auto& symbol = child.symbols.emplace_back();
        symbol.lib_id = "Device:R";
        symbol.reference = "R" + std::to_string(i);
        symbol.value = "1k";
        symbol.footprint = i == 3 ? "R:0805" : "R:0603";
        symbol.uuid = deterministic_schematic_uuid("item435", symbol.reference);
        symbol.x_mm = 25.4 * i;
    }
    SchematicEditor::Files files;
    for (const auto& f : generate_schematic_project(project)) files[f.relative_path] = f.content;
    SchematicEditor editor(project.root_sheet.file_name, files);
    const auto& symbols = child.symbols;
    SelectSimilar batch(editor, child.file_name, {symbols[0].uuid, {{"Footprint", Equal}}});
    CHECK(batch.selection().masked == Ids{symbols[2].uuid});
    const auto review = batch.preview({{"Value", "47k"}, {"Footprint", "R:1206"}});
    CHECK(review.changed == Ids{symbols[0].uuid, symbols[1].uuid});
    REQUIRE(review.sheets);
    CHECK(review.sheets->instances.size() == 2);
    CHECK(editor.files() == files);
    CHECK_THROWS_AS(batch.apply(), std::invalid_argument);
    CHECK(editor.files() == files);
    auto changed = files;
    changed.at(child.file_name) += "\n";
    editor = SchematicEditor(project.root_sheet.file_name, changed);
    CHECK(editor.revision() == review.sheets->revision);
    CHECK_THROWS_AS(batch.apply({}, review.sheets), std::logic_error);
    CHECK(editor.files() == changed);
    editor = SchematicEditor(project.root_sheet.file_name, files);
    REQUIRE(batch.apply({}, review.sheets));
    CHECK(editor.files().at(child.file_name) == review.text);
    CHECK(editor.files().at(project.root_sheet.file_name) == files.at(project.root_sheet.file_name));
    const auto root = parse_kicad_sexpr(review.text);
    const auto records = root.find_all("symbol");
    REQUIRE(records.size() == 3);
    for (std::size_t i = 0; i < records.size(); ++i) {
        std::map<std::string, std::string> values;
        for (auto* p : records[i]->find_all("property")) values[p->atom_at(1)] = p->atom_at(2);
        CHECK(values.at("Value") == (i < 2 ? "47k" : "1k"));
        CHECK(values.at("Footprint") == (i < 2 ? "R:1206" : "R:0805"));
    }
    REQUIRE(editor.undo(editor.preview_undo()));
    CHECK(editor.files() == files);
    CHECK_FALSE(editor.preview_undo());
    REQUIRE(editor.redo(editor.preview_redo()));
    CHECK(editor.files().at(child.file_name) == review.text);
}

}  // namespace
