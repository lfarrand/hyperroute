// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_pcb.hpp"
#include "kr/library_repair.hpp"
#include "kr/native_dialogs.hpp"
#include "kr/input_sha256.hpp"
#include "test_environment.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>

#ifdef KR_TEST_HISTORY_PANEL
#include "gui_history_panel.hpp"
#include "imgui_internal.h"
#endif

namespace {
using namespace kr;
namespace fs = std::filesystem;
using Catch::Approx;
using Kind = LibraryKind;

const std::string start = R"((kicad_pcb (version 20260206) (generator "pcbnew")
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
    (net "GND")
)";
const std::string part = R"((footprint "Lost:D" (layer "F.Cu") (at 10 20)
    (property "Reference" "D1") (property "Value" "red")
    (pad "1" smd circle (at 2 0) (size 2 2) (layers "F.Cu"))
    (pad "2" smd circle (at -2 0) (size 2 2) (layers "F.Cu"))
    (model "lost/D.step")))";
const Box far{0, 0, 100, 50};
const LibraryReplacements all{
    {{Kind::symbol, "Lost", "D"}, {Kind::symbol, "Local", "LED"}},
    {{Kind::footprint, "Lost", "D"}, {Kind::footprint, "Local", "LED"}},
    {{Kind::model, "lost", "D.step"}, {Kind::model, "models", "LED.step"}}};

std::string replace(std::string text, const std::string& old, const std::string& value) {
    return text.replace(text.find(old), old.size(), value);
}

std::string bytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Project {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-history");
    fs::path board = dir / "demo.kicad_pcb";
    GuiDocument doc;

    ~Project() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
    void write(const fs::path& file, const std::string& value) {
        fs::create_directories((dir / file).parent_path());
        std::ofstream out(dir / file, std::ios::binary);
        out << value;
        out.close();
        REQUIRE(out.good());
    }
    RepairFiles hashes() const {
        RepairFiles result;
        for (const auto& item : fs::recursive_directory_iterator(dir))
            if (item.is_regular_file()) result[item.path().lexically_relative(dir).generic_string()] =
                input_sha256(bytes(item.path()));
        return result;
    }
    void batch() {
        std::string pcb = start;
        for (int i = 1; i <= 20; ++i)
            pcb += replace(replace(part, "D1", "D" + std::to_string(i)), "10 20",
                           std::to_string(i * 10) + " 20") + "\r\n";
        write(board, pcb + ")\r\n");
        write("demo.kicad_pro", "{}\r\n");
        write("demo.kicad_dru", "(version 1)\n");
        write("demo.kicad_sch", R"((kicad_sch (sheet (property "Sheetfile" "sub/page.kicad_sch"))
            (symbol (lib_id "Lost:D") (property "Reference" "D5") (property "Footprint" "Lost:D") (pin "1") (pin "2"))))");
        write("sub/page.kicad_sch", R"((kicad_sch (lib_symbols (symbol "Lost:D"))
            (symbol (lib_id "Lost:D") (property "Value" "Lost:D") (pin "2") (pin "1"))))");
        write("sym-lib-table", R"((sym_lib_table (lib (name "Local") (type "KiCad")
            (uri "${KIPRJMOD}/local.kicad_sym"))))");
        write("fp-lib-table", R"((fp_lib_table (lib (name "Local") (type "KiCad")
            (uri "${KIPRJMOD}/local.pretty"))))");
        write("local.kicad_sym", R"((kicad_symbol_lib (symbol "LED"
            (symbol "LED_1_1" (pin passive line (number "2")) (pin passive line (number "1"))))))");
        write("local.pretty/LED.kicad_mod", R"((footprint "LED" (pad "1") (pad "2")))");
        write("models/LED.step", "ISO-10303-21;\n");
        doc.open(board);
    }
    void accept(GuiCommand command) {
        command.base_revision = doc.revision();
        doc.stage(command);
        doc.accept();
        CHECK_FALSE(doc.history_toast(far, 0));
    }
    void check(const std::string& label, Box box) {
        const auto design = doc.snapshot().design->board;
        doc.undo();
        GuiPcb canvas;
        canvas.resize({800, 400});
        canvas.load(doc.snapshot(), true);
        const auto toast = doc.history_toast(far, 100);
        REQUIRE(toast);
        CHECK(toast->text == "Undo: " + label);
        CHECK(toast->affected.x0 == Approx(box.x0));
        CHECK(toast->affected.x1 == Approx(box.x1));
        CHECK(toast->affected.y0 == Approx(box.y0));
        CHECK(toast->affected.y1 == Approx(box.y1));
        REQUIRE(toast->show);
        const auto original = canvas.board().raw_text;
        canvas.show_history(*toast->show);
        CHECK(canvas.board().raw_text == original);
        CHECK(canvas.camera().center.x == Approx((box.x0 + box.x1) / 2));
        CHECK(canvas.camera().center.y == Approx((box.y0 + box.y1) / 2));
        CHECK_FALSE(doc.history_toast(canvas.camera().viewport(), 100)->show);
        doc.redo();
        CHECK(doc.snapshot().design->board == design);
        CHECK(doc.history_toast(far, 100)->text == "Redo: " + label);
        REQUIRE(doc.history_toast(far, 100)->show);
        CHECK_FALSE(doc.history_toast(canvas.camera().viewport(), 100)->show);
        box.x1 -= 1;
        CHECK(doc.history_toast(box, 100)->show);
    }
};

TEST_CASE_METHOD(Project, "History tracks placements, rotations, values and forks", "[item910]") {
    write(board, start + part + ")");
    doc.open(board);
    CHECK_FALSE(doc.history_toast(far, 0));
    const auto moved = replace(part, "10 20", "30 20");
    doc.apply_placement(read_kicad_pcb(start + moved + ")"), doc.revision());
    check("Move D1", {7000, 19000, 33000, 21000});
    GuiCommand edit;
    const auto rotated = replace(moved, "30 20", "30 20 90");
    const auto index = read_kicad_pcb(doc.snapshot().design->board).footprints.at(0).top_level_index;
    edit.edits.replace_top_level_raw.emplace_back(index, rotated);
    accept(edit);
    check("Rotate D1", {27000, 17000, 33000, 23000});
    edit.edits.replace_top_level_raw.front().second = replace(rotated, "red", "green");
    accept(edit);
    check("Change D1 value from red to green", {29000, 17000, 31000, 23000});
    doc.undo();
    edit = {};
    edit.edits.upsert_properties.push_back({"Revision", "B"});
    accept(edit);
    CHECK_FALSE(doc.can_redo());
    check("Add board property Revision", {29000, 17000, 31000, 23000});
    edit.edits.upsert_properties.front().value = "C";
    accept(edit);
    check("Edit board property Revision", {29000, 17000, 31000, 23000});
    doc.open(board);
    CHECK_FALSE(doc.history_toast(far, 0));
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE_METHOD(Project, "History uses the full copper and drawing extents", "[item910]") {
    write(board, start + part + ")");
    doc.open(board);
    GuiCommand command;
    command.edits.append_raw_elements = {
        R"((segment (start 50 40) (end 55 45) (width 0.5) (layer "F.Cu") (net "GND")))"};
    accept(command);
    check("Add track on F.Cu", {49750, 39750, 55250, 45250});
    command.edits.append_raw_elements = {
        R"((via (at 60 30) (size 2) (drill 1) (layers "F.Cu" "B.Cu") (net "GND")))"};
    accept(command);
    check("Add via", {59000, 29000, 61000, 31000});
    command.edits.append_raw_elements = {
        R"((gr_rect (start 5 10) (end 40 25) (stroke (width 0.1) (type default)) (layer "Edge.Cuts")))"};
    accept(command);
    check("Add board drawing", {4950, 9950, 40050, 25050});
    command.edits.append_raw_elements = {
        R"((zone (net "GND") (layer "F.Cu") (name "Pour")
             (polygon (pts (xy 2 3) (xy 4 3) (xy 4 5) (xy 2 5)))))"};
    accept(command);
    check("Add zone Pour", {2000, 3000, 4000, 5000});
    command.edits.append_raw_elements = {
        R"((arc (start 14 7) (mid 17 4) (end 20 7) (width 0.4) (layer "F.Cu") (net "GND")))"};
    accept(command);
    doc.undo();
    CHECK(doc.history_toast(far, 100)->text == "Undo: Add arc on F.Cu");
    command = {};
    command.project = "{}";
    command.rules = "(version 1)";
    accept(command);
    doc.undo();
    CHECK(doc.history_toast(far, 100)->text == "Undo: Edit project settings and 1 more");
}

TEST_CASE_METHOD(Project, "A single repair and Restore cover all sheets and twenty placed instances", "[item910]") {
    batch();
    const auto original = hashes();
    RepairFiles repaired;
    for (int run = 0; run < 3; ++run) {
        LibraryRepair repair(board);
        REQUIRE(repair.missing().size() == 3);
        CHECK(repair.missing().at(all.begin()->first) == 2);
        CHECK(repair.missing().at({Kind::footprint, "Lost", "D"}) == 21);
        CHECK(repair.missing().at({Kind::model, "lost", "D.step"}) == 20);
        repair.prepare(all);
        CHECK(repair.count() == 43);
        CHECK(hashes() == original);
        const auto rev = doc.revision();
        doc.apply_repair(repair);
        CHECK(doc.revision() == rev + 1);
        CHECK_FALSE(doc.dirty());
        REQUIRE(doc.can_restore());
        CHECK(LibraryRepair(board).missing().empty());
        const auto pcb = read_kicad_pcb(bytes(board));
        REQUIRE(pcb.footprints.size() == 20);
        for (const auto& fp : pcb.footprints) {
            CHECK(fp.library_id == "Local:LED");
            CHECK(pcb.root.items[fp.top_level_index].find("model")->atom_at(1) == "models/LED.step");
        }
        const auto page = parse_kicad_sexpr(bytes(dir / "sub/page.kicad_sch"));
        REQUIRE(page.find("symbol")->find("lib_name"));
        CHECK(page.find("symbol")->find("lib_name")->atom_at(1) == "Lost:D");
        CHECK(page.find("symbol")->find("lib_id")->atom_at(1) == "Local:LED");
        if (!run) repaired = hashes();
        CHECK(hashes() == repaired);
        doc.restore();
        CHECK(hashes() == original);
        REQUIRE(doc.redo_repair());
        const auto notice = doc.history_toast(far, 500);
        REQUIRE(notice->show);
        CHECK(notice->text == "Undo: Repair 43 library bindings");
        CHECK(notice->affected.x0 == 7000);
        CHECK(notice->affected.x1 == 203000);
        doc.redo();
        CHECK(hashes() == repaired);
        CHECK(doc.history_toast(far, 500)->text == "Redo: Repair 43 library bindings");
        doc.undo();
        CHECK(hashes() == original);
        CHECK_FALSE(doc.can_undo());
    }
}

TEST_CASE_METHOD(Project, "Repair refuses stale or incompatible groups before publication", "[item910]") {
    batch();
    LibraryRepair repair(board);
    CHECK_THROWS(doc.restore());
    CHECK_THROWS(doc.apply_repair(repair));
    CHECK_THROWS(repair.prepare({}));
    CHECK_THROWS(LibraryRepair(dir / "demo.hr"));
    SECTION("A replacement lost one pin") {
        write("local.kicad_sym", R"((kicad_symbol_lib (symbol "LED" (pin passive line (number "1")))))");
    }
    SECTION("The target changed after preview") {
        repair.prepare(all);
        write("local.pretty/LED.kicad_mod", R"((footprint "LED" (pad "1") (pad "3")))");
    }
    SECTION("The target has no pin number") {
        write("local.kicad_sym", R"((kicad_symbol_lib (symbol "LED" (pin passive line))))");
    }
    SECTION("The target inherits pins") {
        write("local.kicad_sym", R"((kicad_symbol_lib (symbol "LED" (extends "Base")) (symbol "Base")))");
    }
    SECTION("The target file disappeared") { fs::remove(dir / "models/LED.step"); }
    SECTION("The last instance has a different pad") {
        auto pcb = bytes(board);
        pcb.replace(pcb.rfind("pad \"2\""), 7, "pad \"A\"");
        write(board, pcb);
        doc.open(board);
        repair = LibraryRepair(board);
    }
    SECTION("A nested sheet changed after preview") {
        repair.prepare(all);
        write("sub/page.kicad_sch", "(kicad_sch)");
        const auto changed = hashes();
        CHECK_THROWS(doc.apply_repair(repair));
        CHECK(hashes() == changed);
        CHECK_FALSE(doc.can_undo());
        return;
    }
    const auto original = hashes();
    CHECK_THROWS(doc.apply_repair(repair));
    CHECK_THROWS(repair.prepare(all));
    CHECK_FALSE(repair.count());
    CHECK(hashes() == original);
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE_METHOD(Project, "Restore never overwrites an external edit", "[item910]") {
    batch();
    LibraryRepair repair(board);
    repair.prepare(all);
    doc.apply_repair(repair);
    const auto file = dir / "sub/page.kicad_sch";
    const auto saved = bytes(file);
    write(file, saved + " ");
    const auto external = hashes();
    CHECK_THROWS(doc.restore());
    CHECK(hashes() == external);
    CHECK(doc.can_restore());
    write(file, saved);
    doc.restore();
    fs::remove(file);
    CHECK_THROWS(LibraryRepair{board});
}

TEST_CASE_METHOD(Project, "Existing tracks and vias include both positions in the Show target", "[item910]") {
    const std::string track = R"((segment (start 5 10) (end 20 15) (width 0.2) (layer "F.Cu")
        (net "GND") (uuid "adb71359-22fd-4281-9661-973880ac84ea")))";
    const std::string via = R"((via (at 20 15) (size 2) (drill 1) (layers "F.Cu" "B.Cu")
        (net "GND") (uuid "adb71359-22fd-4281-9661-973880ac84eb")))";
    write(board, start + track + via + ")");
    doc.open(board);
    auto pcb = read_kicad_pcb(bytes(board));
    GuiCommand edit;
    edit.edits.replace_top_level_raw.emplace_back(pcb.segments.at(0).top_level_index,
                                                 replace(track, "20 15", "40 8"));
    accept(edit);
    check("Edit track on F.Cu", {4900, 7900, 40100, 15100});
    edit.edits.replace_top_level_raw.front() = {pcb.vias.at(0).top_level_index, replace(via, "20 15", "40 8")};
    accept(edit);
    check("Edit via", {19000, 7000, 41000, 16000});
    doc.save();
    doc.close();
    CHECK_FALSE(doc.history_toast(far, 0));
}

TEST_CASE_METHOD(Project, "A blocked sheet transaction preserves files and the redo branch", "[item910]") {
    batch();
    GuiCommand property;
    property.edits.upsert_properties.push_back({"Revision", "D"});
    accept(property);
    doc.undo();
    LibraryRepair repair(board);
    repair.prepare(all);
    const auto original = hashes();
    const auto revision = doc.revision();
    fs::create_directory(dir / "sub/page.kicad_sch.save");
    CHECK_THROWS(doc.apply_repair(repair));
    CHECK(hashes() == original);
    CHECK(doc.revision() == revision);
    CHECK(doc.can_redo());
    CHECK_FALSE(doc.can_restore());
    fs::remove(dir / "sub/page.kicad_sch.save");
    doc.apply_repair(repair);
    CHECK_FALSE(doc.can_redo());
    doc.restore();
    CHECK(hashes() == original);
}

TEST_CASE_METHOD(Project, "A symbol-only batch targets its placed part and a board can stand alone", "[item910]") {
    batch();
    LibraryRepair repair(board);
    repair.prepare({*all.begin()});
    doc.apply_repair(repair);
    CHECK(repair.count() == 2);
    CHECK(LibraryRepair(board).missing().size() == 2);
    doc.restore();
    const auto notice = doc.history_toast(far, 200);
    REQUIRE(notice->show);
    CHECK(notice->affected.x0 == 47000);
    CHECK(notice->affected.x1 == 53000);
    fs::remove(dir / "demo.kicad_sch");
    CHECK(LibraryRepair(board).missing().size() == 2);
}

TEST_CASE_METHOD(Project, "The native Edit menu and toast use the same supplied name", "[item910]") {
    write(board, "(kicad_pcb)");
    doc.open(board);
    NamedHistory history(doc);
    GuiCommand command;
    command.base_revision = doc.revision();
    command.edits.upsert_properties.push_back({"Revision", "E"});
    doc.stage(command);
    history.accept({"Set revision to E", "Revision"});
    CHECK(history.undo() == "Revision");
    CHECK(doc.history_toast(far, 100)->text == "Undo: Set revision to E");
    CHECK_FALSE(doc.history_toast(far, 100)->show);
    CHECK(history.redo() == "Revision");
    CHECK(doc.history_toast(far, 100)->text == "Redo: Set revision to E");
}

#ifdef KR_TEST_HISTORY_PANEL
TEST_CASE_METHOD(Project, "The desktop panel previews, applies, restores and focuses a batch", "[item910]") {
    batch();
    const auto before = hashes();
    GuiHistoryPanel panel;
    GuiPcb pcb;
    pcb.resize({800, 400});
    pcb.load(doc.snapshot(), true);
    pcb.pan({2000, 2000});
    auto* previous = ImGui::GetCurrentContext();
    auto* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1000, 800};
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    const auto frame = [&](const char* button = nullptr, bool dirty = false) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("History");
        panel.controls(doc, dirty, [](const auto& action) { action(); });
        panel.toast(doc, pcb);
        if (button) {
            auto* window = ImGui::FindWindowByName(std::string_view(button) == "Show" ? "##HistoryToast" : "History");
            REQUIRE(window);
            ImGui::ActivateItemByID(window->GetID(button));
        }
        ImGui::End();
        ImGui::Render();
    };
    frame(nullptr, true);
    frame("Scan libraries");
    frame();
    REQUIRE(panel.scan);
    for (const auto& [key, target] : all) panel.choices[key] = library_reference(target);
    frame("Preview repair");
    frame("Repair all selected");
    CHECK(hashes() == before);
    frame();
    CHECK(doc.can_restore());
    frame("Restore");
    frame();
    CHECK(hashes() == before);
    frame("Show");
    frame();
    CHECK_FALSE(doc.history_toast(pcb.camera().viewport(), 500)->show);
    frame("Redo");
    frame();
    CHECK(doc.can_restore());
    frame("Scan libraries");
    frame("Undo");
    frame();
    CHECK(hashes() == before);
    io.DeltaTime = 6;
    frame();
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}
#endif

}  // namespace
