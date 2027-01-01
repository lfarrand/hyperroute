// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_inspector.hpp"
#include "kr/input_sha256.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <future>

namespace {
using namespace kr;
namespace fs = std::filesystem;

const std::string board = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user) (25 "Edge.Cuts" user))
 (footprint "Lib:A" (layer "F.Cu") (at 10 5)
  (property "Reference" "R1") (property "Value" "1k") (property "Lot" "A" (hide yes)))
 (footprint "Lib:B" (layer "B.Cu") (at 25 10 90)
  (property "Reference" "R2") (property "Value" "2k") (property "Lot" "B"))
 (segment (start 1 1) (end 4 1) (width 0.2) (layer "F.Cu") (net "A"))
 (segment (start 1 2) (end 4 2) (width 0.3) (layer "B.Cu") (net "B"))
 (via (at 4 1) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "A"))
 (gr_text "Side" (at 6 6) (layer "F.SilkS"))
 (gr_line (start 10 20) (end 15 20) (layer "F.SilkS"))
 (zone (net "B") (layer "B.Cu") (polygon (pts (xy 1 1) (xy 2 1) (xy 1 2))))
 (arc (start 1 5) (mid 2 6) (end 3 5) (width 0.2) (layer "F.Cu") (net "A"))))pcb";
const std::string project = R"({"net_settings":{"classes":[{"name":"Default"},{"name":"Power"}],
 "netclass_assignments":{"A":["Power"], "other" : ["Default"]}},"keep":  123})";

struct Inspector {
    fs::path root = krtest::create_test_directory(fs::temp_directory_path() / "kr-inspector");
    fs::path path = root / "board.kicad_pcb";
    GuiDocument doc;
    GuiInspector panel{doc};

    Inspector() {
        std::ofstream(path, std::ios::binary) << board;
        std::ofstream(root / "board.kicad_pro", std::ios::binary) << project;
        doc.open(path);
    }
    ~Inspector() { fs::remove_all(root); }

    void all() {
        for (const auto& [id, label] : panel.objects()) panel.select(id, true);
    }
    std::string digest() const {
        const auto d = doc.snapshot().design;
        return input_sha256(d->board) + input_sha256(*d->project);
    }
    void reject(const std::string& field, const std::string& value) {
        CAPTURE(field, value);
        const auto rev = doc.revision();
        const auto hash = digest();
        const auto settings = doc.settings();
        CHECK_THROWS_AS(panel.edit(field, value), std::invalid_argument);
        CHECK(doc.revision() == rev);
        CHECK(digest() == hash);
        CHECK(doc.settings() == settings);
        CHECK_FALSE(doc.preview());
    }
};

TEST_CASE_METHOD(Inspector, "The inspector follows tool switches, history and reload", "[889]") {
    REQUIRE(panel.rows().empty());
    doc.activate(GuiPcbTool::Route);
    CHECK_FALSE(panel.rows().contains("Pair gap"));
    panel.edit("Width", "10 mil");
    CHECK(panel.rows().at("Width").value == "0.254 mm");
    doc.undo();
    CHECK(panel.rows().at("Width").value == "0.25 mm");
    CHECK_FALSE(doc.can_undo());
    doc.redo();
    doc.activate(GuiPcbTool::Pair);
    panel.edit("Pair gap", "150um");
    panel.edit("Angle", "Free");
    CHECK(panel.rows().at("Angle").value == "Free");
    CHECK(panel.rows().at("Pair gap").value == "0.15 mm");
    doc.activate(GuiPcbTool::Via);
    CHECK_FALSE(panel.rows().contains("Width"));
    panel.edit("Diameter", "1mm");
    panel.edit("Drill", ".5 mm");
    panel.edit("Via structure", "Micro");
    CHECK(panel.rows().at("Via structure").value == "Micro");
    doc.activate(GuiPcbTool::Place);
    CHECK(panel.rows().size() == 2);
    panel.edit("Layer", "B.Cu");
    panel.edit("Grid", "0.000001mm");
    CHECK(panel.rows().at("Grid").value == "0.000001 mm");
    doc.activate(GuiPcbTool::Pair);
    CHECK(panel.rows().at("Layer").value == "B.Cu");
    CHECK(panel.rows().at("Width").value == "0.254 mm");
    CHECK_FALSE(doc.dirty());
    panel.select(4, false);
    CHECK(panel.rows().at("Reference").value == "R1");
    panel.select(4, true);
    CHECK(panel.rows().contains("Pair gap"));
    doc.open(path);
    CHECK(panel.rows().empty());
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.settings() == GuiToolSettings{});
}

TEST_CASE_METHOD(Inspector, "Invalid input cannot change the design or consume Redo", "[889]") {
    doc.activate(GuiPcbTool::Pair);
    panel.edit("Width", "20mil");
    doc.undo();
    for (auto bad : {"", " ", "<mixed>", "NaN", "inf mm", "-1mm", "0um", "3", "2.cm", "1. mm",
                     "1e3um", "1..5mm", "1mm!", "1 mm ", "0.0001um", "100.000001mm",
                     "999999999999999999999999um", "0.0000001mm", "1\nmm"}) reject("Width", bad);
    reject("Drill", "0.6mm");
    reject("Angle", "135");
    reject("Via structure", "Large");
    reject("Layer", "Edge.Cuts");
    reject("Value", "R1");
    CHECK_THROWS(panel.select(999, true));
    panel.select(4, false);
    for (auto bad : {"361deg", "-360.000001 degrees", "40 mil", "1e2", "--1", "NaN"}) reject("Rotation", bad);
    reject("Reference", "R2");
    reject("Locked", "maybe");
    reject("Layer", "F.SilkS");
    CHECK(doc.can_redo());
    CHECK_FALSE(doc.can_undo());
    doc.redo();
    CHECK(doc.settings().width_nm == 508000);
}

TEST_CASE_METHOD(Inspector, "Only the specified field changes across a mixed selection", "[889]") {
    all();
    REQUIRE(doc.selection().size() == 9);
    for (auto name : {"Reference", "Value", "Field: Lot", "Footprint", "Layer", "Width", "Rotation", "Net class"}) {
        CHECK(panel.rows().at(name).mixed);
        CHECK(panel.rows().at(name).value == "<mixed>");
    }
    CHECK_FALSE(panel.rows().at("Locked").mixed);
    reject("Reference", "R3");
    const auto before = digest();
    panel.edit("Value", "10k");
    auto expected = board;
    expected.replace(expected.find("1k"), 2, "10k");
    expected.replace(expected.find("2k"), 2, "10k");
    CHECK(doc.snapshot().design->board == expected);
    const auto after = digest();
    CHECK_FALSE(panel.rows().at("Value").mixed);
    CHECK(panel.rows().at("Value").value == "10k");
    doc.undo();
    CHECK(digest() == before);
    CHECK_FALSE(doc.can_undo());
    CHECK(panel.rows().at("Value").mixed);
    doc.redo();
    CHECK(digest() == after);
    CHECK_FALSE(doc.can_redo());
    CHECK(panel.rows().at("Value").value == "10k");
    panel.edit("Field: Lot", "Batch \"X\"");
    CHECK(panel.rows().at("Field: Lot").value == "Batch \"X\"");
    CHECK(doc.snapshot().design->board.find("(hide yes)") != std::string::npos);
    panel.edit("Width", "10mil");
    CHECK(panel.rows().at("Width").targets.size() == 3);
    CHECK(panel.rows().at("Width").value == "0.254 mm");
    panel.edit("Diameter", ".7mm");
    panel.edit("Drill", "400um");
    reject("Diameter", "0.4mm");
    CHECK(panel.rows().at("Drill").value == "0.4 mm");
    panel.edit("Locked", "yes");
    reject("Text", "Wrong");
    panel.select(4, false);
    panel.edit("Locked", "no");
    panel.select(5, true);
    CHECK(panel.rows().at("Locked").mixed);
    const auto previous = digest();
    reject("Value", "3k");
    panel.edit("Locked", "no");
    doc.undo();
    CHECK(digest() == previous);
    CHECK(panel.rows().at("Locked").mixed);
}

TEST_CASE_METHOD(Inspector, "Pose, labels and project assignments use the same history", "[889]") {
    panel.select(4, false);
    panel.edit("Reference", "R3");
    panel.edit("Footprint", "Lib:New");
    CHECK(panel.rows().at("Footprint").value == "Lib:New");
    CHECK(panel.rows().at("Reference").value == "R3");
    panel.edit("Layer", "B.Cu");
    CHECK(panel.rows().at("Layer").value == "B.Cu");
    panel.select(9, true);
    panel.edit("Rotation", "-12.5 degrees");
    const auto rotated = doc.snapshot().design->board;
    CHECK(rotated.find("(at 6 6 -12.5)") != std::string::npos);
    CHECK(read_kicad_pcb(rotated).footprints[0].rotation_deg == 347.5);
    CHECK(panel.rows().at("Rotation").value == "347.5 deg");
    panel.edit("Rotation", "90deg");
    panel.edit("Text", "Label");
    CHECK(panel.rows().at("Text").value == "Label");
    panel.select(10, true);
    panel.edit("Layer", "F.Cu");
    CHECK(panel.rows().at("Layer").value == "F.Cu");
    panel.select(6, false);
    panel.select(7, true);
    const auto prior = digest();
    reject("Net class", "Unknown");
    panel.edit("Net class", "Power");
    CHECK(panel.rows().at("Net class").value == "Power");
    const auto edited = digest();
    CHECK(doc.snapshot().design->project->find("\"other\" : [\"Default\"]") != std::string::npos);
    CHECK(doc.snapshot().design->project->ends_with("\"keep\":  123}"));
    doc.undo();
    CHECK(digest() == prior);
    CHECK(panel.rows().at("Net class").mixed);
    doc.redo();
    CHECK(digest() == edited);
    panel.edit("Net class", "Default");
    CHECK(panel.rows().at("Net class").value == "Default");
    doc.save();
    doc.open(path);
    CHECK(doc.selection().empty());
    panel.select(6, false);
    CHECK(panel.rows().at("Net class").value == "Default");
}

TEST_CASE_METHOD(Inspector, "Class edits preserve other project records", "[889]") {
    for (const auto& suffix : {"", ",\"netclass_assignments\":null", ",\"netclass_assignments\":{}"}) {
        std::ofstream(root / "board.kicad_pro") << R"({"net_settings":{"classes":[{"name":"Power"}])" << suffix << "}}";
        doc.open(path);
        panel.select(6, false);
        panel.edit("Net class", "Power");
        CHECK(panel.rows().at("Net class").value == "Power");
        doc.undo();
        CHECK_FALSE(doc.dirty());
    }
}

TEST_CASE_METHOD(Inspector, "Canvas records match the inspector and stale indices clear", "[889]") {
    GuiPcb view;
    view.load(doc.snapshot(), true);
    for (auto id : view.draw_order()) {
        const auto key = GuiInspector::record(view, view.object(id));
        if (key) CHECK(panel.objects().contains(*key));
    }
    panel.select(5, false);
    GuiCommand c;
    c.base_revision = doc.revision();
    c.edits.remove_top_level_indices.push_back(4);
    doc.stage(c);
    CHECK_THROWS(panel.edit("Value", "3k"));
    REQUIRE(doc.preview());
    doc.accept();
    CHECK(panel.rows().empty());
    doc.undo();
    CHECK(panel.objects().size() == 9);
    doc.redo();
    CHECK(panel.objects().size() == 8);
}

TEST_CASE_METHOD(Inspector, "Save the edited track for the KiCad DRC check", "[889]") {
    const std::string source = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 10 10) (end 50 35) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "U3" (layer "F.Cu") (at 20 20)
  (property "Reference" "U3" (at 0 -2) (layer "F.SilkS") (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "OUT"))
  (pad "2" smd rect (at 10 0) (size 1 1) (layers "F.Cu") (net "OUT")))
 (segment (start 20 20) (end 30 20) (width 0.21) (layer "F.Cu") (net "OUT"))))pcb";
    const auto file = root / "live.kicad_pcb";
    std::ofstream(file, std::ios::binary) << source;
    doc.open(file);
    panel.select(panel.objects().rbegin()->first, false);
    panel.edit("Width", "10 mil");
    CHECK(panel.rows().at("Width").value == "0.254 mm");
    doc.save();
    doc.open(file);
    CHECK(read_kicad_pcb(doc.snapshot().design->board).segments.at(0).width_um == 254);
    if (const auto out = krtest::environment("KR_ITEM889_LIVE_DIR"))
        fs::copy_file(file, fs::path(*out) / "inspector.kicad_pcb");
}

TEST_CASE("Three inspector replays return the same bytes with one or four workers", "[889]") {
    auto replay = [] {
        Inspector f;
        f.all();
        f.panel.edit("Width", "300um");
        f.panel.edit("Value", "10k");
        f.panel.edit("Net class", "Power");
        f.doc.undo();
        f.doc.redo();
        return f.digest();
    };
    const auto expected = replay();
    for (int pass = 0; pass < 3; ++pass) {
        for (int count : {1, 4}) {
            std::vector<std::future<std::string>> results;
            for (int i = 0; i < count; ++i) results.push_back(std::async(std::launch::async, replay));
            for (auto& result : results) CHECK(result.get() == expected);
        }
    }
}
} // namespace
