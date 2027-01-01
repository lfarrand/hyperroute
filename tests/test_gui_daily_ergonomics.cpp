// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_daily_ergonomics.hpp"
#include "test_environment.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

namespace {
using namespace kr;
using Catch::Approx;
using Kind = QuickPlacement::Kind;
using D = EditDimension;
using Arrow = GuiRotationCard::Arrow;
namespace fs = std::filesystem;

TEST_CASE("Quick place selects a local symbol and a valid package", "[gui_daily_ergonomics][gui_model]") {
    const auto r = parse_quick_place("10k 0603");
    CHECK(r.kind == Kind::Resistor);
    CHECK(r.part.magnitude == 10000);
    CHECK(r.symbol.value == "10k");
    CHECK(r.symbol.reference == "R?");
    CHECK(r.symbol.footprint == "Resistor_SMD:R_0603_1608Metric");
    CHECK(parse_quick_place("10k 1608").symbol.footprint == r.symbol.footprint);
    CHECK(parse_quick_place("10k 1608Metric").symbol.footprint == r.symbol.footprint);
    CHECK(parse_quick_place("10k 0603Metric").symbol.footprint == "Resistor_SMD:R_0201_0603Metric");
    const auto c = parse_quick_place("100nF 0402 50V X7R");
    CHECK(c.kind == Kind::Capacitor);
    CHECK(c.part.magnitude == 1e-7);
    CHECK(c.part.volts == 50);
    CHECK(c.part.dielectric == "X7R");
    CHECK(c.symbol.footprint == "Capacitor_SMD:C_0402_1005Metric");
    REQUIRE(c.symbol.extra_properties.size() == 2);
    CHECK(c.symbol.extra_properties[0].value == "50V");
    CHECK(c.symbol.extra_properties[1].key == "Dielectric");
    const auto l = parse_quick_place("4.7uH 4020");
    CHECK(l.kind == Kind::Inductor);
    CHECK(l.part.magnitude == 4.7e-6);
    CHECK(l.symbol.footprint == "Inductor_SMD:L_Coilcraft_XAL4020-XXX");
    for (const auto* part : {&r, &c, &l}) {
        CHECK(builtin_schematic_lib_symbol(part->symbol.lib_id).has_value());
        CHECK(part->symbol.lib_id == "Device:" + part->symbol.reference.substr(0, 1));
    }
    const auto rated = parse_quick_place(" 4k7\t0805 1% 125mW ");
    CHECK(rated.part.magnitude == 4700);
    CHECK(rated.part.tolerance_percent == 1);
    CHECK(rated.part.watts == .125);
    CHECK(rated.symbol.extra_properties.at(1).key == "Power");
    CHECK(quick_place("0R 0603").value().magnitude == 0);
    CHECK(quick_place("2R2 2512").value().magnitude == 2.2);
    CHECK(quick_place("1M5 3216").value().magnitude == 1.5e6);
    CHECK(quick_place("2.2kOhm 1206").value().magnitude == 2200);
    CHECK(quick_place("1uH 2520").value().magnitude == 1e-6);
}

TEST_CASE("Quick place rejects unknown or ambiguous fields", "[gui_daily_ergonomics][gui_model]") {
    for (auto bad : {"", "1", "0603", "10 0603", "100n 0603", "R 0603", "k7 0603", "4.7k7 0603",
                     "0F 0603", "-0R 0603", "0H 4020", "3mR 0603", "10k 9999", "10k 0603mm",
                     "4k7 0805 1% 2%", "2F 2512", "2F 0402 1W", "1F 0402 X5R X7R", "10k 0603 0W",
                     "2k 0603 101%", "1F 0603 1m%", "1F 0603 50V!", "3k 0603 1W 2W", "4k7x 0603",
                     "10k 0603 1W\n", "1e308G 0805", "1e-320pF 0603", "10k 0603 -1V"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(parse_quick_place(bad), std::invalid_argument);
        CHECK_FALSE(quick_place(bad));
    }
}

TEST_CASE("Measurement fields require the whole value and the correct unit", "[gui_daily_ergonomics][gui_model]") {
    CHECK(edit_measurement(" \t+1.25mm\r\n", D::length) == 1250);
    CHECK(edit_measurement("1um", D::length) == 1);
    CHECK(edit_measurement("1mil", D::length) == 25.4);
    CHECK(edit_measurement("1in", D::length) == 25400);
    CHECK(edit_measurement("-37.5deg", D::angle) == -37.5);
    CHECK(edit_measurement("35ps", D::time) == 35);
    CHECK(edit_measurement(".25ns", D::time) == 250);
    CHECK(edit_measurement("5Ohm", D::resistance) == 5);
    CHECK(edit_measurement("10kOhm", D::resistance) == 10000);
    CHECK(edit_measurement("1e+2nF", D::capacitance) == 1e-7);
    CHECK(edit_measurement("1E-1mH", D::inductance) == .0001);
    CHECK(edit_measurement("5V", D::voltage) == 5);
    CHECK(edit_measurement("100mA", D::current) == .1);
    for (auto bad : {"4x#", "12mm extra", "35ps", "NaN", "Inf", "-inf", "", " \r\n\t", " 0 ",
                     "NaNmm", "-Infmm", "nan(1)mm", "0x10mm", "1e+mm", "1mm#", "3um\n5mm", "+-5mm",
                     "1 mm", "1.2.3mm", "1,000mm", "1e309mm", "1e308in", "1e-999mm", "1mm mm"}) {
        CAPTURE(bad);
        CHECK_FALSE(edit_measurement(bad, D::length));
    }
    CHECK_FALSE(edit_measurement(std::string_view("4mm\0x", 5), D::length));
    CHECK_FALSE(edit_measurement("1e308kV", D::voltage));
    CHECK_FALSE(edit_measurement("0e999999999999kV", D::voltage));
    CHECK_FALSE(edit_measurement("3xV", D::voltage));
    CHECK_FALSE(edit_measurement("3mA", D::voltage));
    CHECK_FALSE(edit_measurement("4kkOhm", D::resistance));
}

struct Board {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-daily");
    GuiDocument doc;
    void open(const std::string& bytes) {
        const auto file = dir / "daily.kicad_pcb";
        std::ofstream(file, std::ios::binary) << bytes;
        doc.open(file);
    }
    ~Board() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
};

TEST_CASE_METHOD(Board, "One Undo restores all values in a natural Tab sequence", "[gui_daily_ergonomics][gui_model]") {
    const std::vector<std::string> refs{"R10", "C10", "R3", "R1", "R9", "C2", "R7", "R8", "R6", "C1", "R5", "R2", "R4"};
    std::string bytes = "(kicad_pcb\n";
    for (const auto& ref : refs)
        bytes += "(footprint R (layer F.Cu) (at 1 2) (property Reference " + ref +
                 ") (property Value \"old " + ref + "\" (effects (font (size 1 1)))))\n";
    bytes += ")\n";
    open(bytes);
    ValueTabs tabs(doc.snapshot(), refs);
    CHECK_THROWS(tabs.commit(doc));
    CHECK_THROWS(tabs.tab(""));
    for (auto ref : {"C1", "C2", "C10", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10"}) {
        REQUIRE(tabs.current() == ref);
        CHECK(tabs.current_value() == std::string("old ") + ref);
        tabs.tab(std::string(ref) + " \"new\"");
        CHECK_FALSE(doc.can_undo());
        CHECK_FALSE(doc.preview());
    }
    CHECK(tabs.current().empty());
    CHECK(tabs.current_value().empty());
    tabs.commit(doc);
    const auto edited = doc.snapshot();
    const auto board = read_kicad_pcb(edited.design->board);
    REQUIRE(board.footprints.size() == refs.size());
    for (const auto& fp : board.footprints) CHECK(fp.value == fp.reference + " \"new\"");
    CHECK_THROWS(tabs.commit(doc));
    doc.undo();
    CHECK_FALSE(doc.can_undo());
    CHECK_FALSE(doc.dirty());
    CHECK(doc.snapshot().design->board == bytes);
    doc.redo();
    CHECK(doc.snapshot().design->board == edited.design->board);
}

TEST_CASE_METHOD(Board, "Value tabs cannot change a locked part or another board", "[gui_daily_ergonomics][gui_model]") {
    open("(kicad_pcb (footprint R (property Reference R1) (property Value old)))");
    ValueTabs tabs(doc.snapshot(), {"R1"});
    tabs.tab("new");
    Board other;
    other.open("(kicad_pcb (footprint R (locked yes) (property Reference R1) (property Value other)))");
    REQUIRE(doc.revision() == other.doc.revision());
    CHECK_THROWS_AS(tabs.commit(other.doc), std::logic_error);
    CHECK_THROWS_AS(ValueTabs(other.doc.snapshot(), {"R1"}), std::invalid_argument);
    CHECK_FALSE(other.doc.can_undo());
    CHECK_FALSE(other.doc.preview());
}

TEST_CASE("Value tabs reject ambiguous fields", "[gui_daily_ergonomics][gui_model]") {
    for (std::string field : {"(property Value other)", "(property Reference R2)"}) {
        auto design = std::make_shared<GuiDesign>();
        design->board = "(kicad_pcb (footprint R (property Reference R1) (property Value old)" + field + "))";
        CHECK_THROWS_AS(ValueTabs(GuiSnapshot{1, design}, {"R1"}), std::invalid_argument);
    }
}

const std::string traces = R"((kicad_pcb (version 20260206) (generator pcbnew)
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net "N") (net "GND")
  (footprint "R" (layer "F.Cu") (at 10.05 10)
    (property "Reference" "R1") (property "Value" "1k")
    (pad "1" smd rect (at 1 0 90) (size 0.6 0.4) (layers "F.Cu") (net "N")))
  (footprint "C" (layer "F.Cu") (at 20 10)
    (property "Reference" "C1") (property "Value" "1nF")
    (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net "N")))
  (segment (start 20 10) (end 11.05 10) (width 0.1) (layer "F.Cu") (net "N"))
  (segment (start 11.05 10) (end 11.05 15) (width 0.1) (layer "F.Cu") (net "N"))
))";

bool allow(const KiCadFootprint&, const std::vector<KiCadSegment>&) { return true; }

void check_pose(const GuiDesign* design, double angle, double x, double y) {
    REQUIRE(design);
    const auto board = read_kicad_pcb(design->board);
    const auto& r = board.footprints.at(0);
    CHECK(r.rotation_deg == angle);
    CHECK(r.position_um.x == Approx(x));
    CHECK(r.position_um.y == Approx(y));
    const auto& pad = r.pads.at(0);
    CHECK(pad.rotation_deg == Approx(std::remainder(angle + 90, 360)));
    const auto& a = board.segments.at(0);
    const auto& b = board.segments.at(1);
    CHECK(a.net_name == "N");
    CHECK(b.net_name == "N");
    CHECK(a.end_um.x == Approx(pad.position_um.x).margin(.00051));
    CHECK(a.end_um.y == Approx(pad.position_um.y).margin(.00051));
    CHECK(point_in_shape(a.end_um, pad.copper_shape_world()));
    CHECK(point_in_shape(b.start_um, pad.copper_shape_world()));
    CHECK(point_in_shape(a.start_um, board.footprints.at(1).pads.at(0).copper_shape_world()));
    CHECK(b.end_um.y == 15000);
}

TEST_CASE_METHOD(Board, "Ctrl+R previews angles and moves attached tracks on each arrow", "[gui_daily_ergonomics][gui_model]") {
    open(traces);
    int checks = 0;
    GuiRotationCard card(doc, "R1", 200, [&](const auto& fp, const auto& changed) {
        ++checks;
        CHECK(fp.reference == "R1");
        CHECK(changed.size() == 2);
        return true;
    });
    for (double angle : {15., 37.5, 45., 135.}) {
        card.rotate(angle);
        check_pose(doc.preview(), angle, 10050, 10000);
        CHECK(doc.snapshot().design->board == traces);
        CHECK_FALSE(doc.can_undo());
    }
    card.nudge(Arrow::Right);
    check_pose(doc.preview(), 135, 10200, 10000);
    card.nudge(Arrow::Down);
    card.nudge(Arrow::Left);
    check_pose(doc.preview(), 135, 10000, 10200);
    card.nudge(Arrow::Up);
    check_pose(doc.preview(), 135, 10000, 10000);
    CHECK(checks == 8);
    const auto preview = doc.preview()->board;
    card.commit();
    CHECK_FALSE(doc.preview());
    CHECK(doc.snapshot().design->board == preview);
    CHECK_THROWS(card.commit());
    doc.undo();
    CHECK(doc.snapshot().design->board == traces);
    CHECK_FALSE(doc.can_undo());
    doc.redo();
    CHECK(doc.snapshot().design->board == preview);
}

TEST_CASE_METHOD(Board, "Cancel and invalid moves cannot commit a previous preview", "[gui_daily_ergonomics][gui_model]") {
    open(traces);
    CHECK_THROWS(GuiRotationCard(doc, "R1", 0, allow));
    CHECK_THROWS(GuiRotationCard(doc, "R1", 100, {}));
    CHECK_THROWS(GuiRotationCard(doc, "R2", 100, allow));
    GuiRotationCard card(doc, "R1", 100, [](const auto& fp, const auto&) { return fp.rotation_deg < 45; });
    card.rotate(15);
    CHECK_THROWS(card.rotate(45));
    CHECK_FALSE(doc.preview());
    CHECK_THROWS(card.commit());
    card.rotate(37.5);
    const auto first = doc.preview()->board;
    CHECK_THROWS(card.rotate(std::numeric_limits<double>::infinity()));
    CHECK_FALSE(doc.preview());
    card.rotate(37.5);
    CHECK(doc.preview()->board == first);
    card.nudge(Arrow::Up);
    card.cancel();
    CHECK_THROWS(card.rotate(15));
    CHECK_FALSE(doc.preview());
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.snapshot().design->board == traces);
    {
        GuiRotationCard other(doc, "R1", 100, allow);
        other.rotate(15);
    }
    CHECK_FALSE(doc.preview());
}

TEST_CASE_METHOD(Board, "A rotation cannot accept or cancel another preview", "[gui_daily_ergonomics][gui_model]") {
    open(traces);
    GuiRotationCard card(doc, "R1", 100, allow);
    card.rotate(15);
    doc.cancel();
    ValueTabs tabs(doc.snapshot(), {"C1"});
    tabs.tab("1pF");
    doc.stage(tabs.finish());
    CHECK_THROWS(card.commit());
    CHECK_THROWS(card.rotate(45));
    REQUIRE(doc.preview());
    doc.accept();
    CHECK_THROWS(card.rotate(15));
    doc.undo();
    CHECK(doc.snapshot().design->board == traces);
}

TEST_CASE_METHOD(Board, "Preview checks foreign copper and broken connections", "[gui_daily_ergonomics][gui_model]") {
    SECTION("The moved pad hits a foreign via before the host check") {
        auto board = traces;
        board.insert(board.size() - 1, R"((via (at 10.05 9) (size 0.5) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND")))");
        open(board);
        bool checked = false;
        GuiRotationCard card(doc, "R1", 100, [&](const auto&, const auto&) { checked = true; return true; });
        CHECK_THROWS_AS(card.rotate(90), std::invalid_argument);
        CHECK_FALSE(checked);
    }
    SECTION("A track with only one pad cannot lose its contact") {
        auto board = traces;
        board.erase(board.find("(footprint \"C\""), board.find("(segment") - board.find("(footprint \"C\""));
        board.erase(board.find("(segment (start 11.05"), board.rfind(')') - board.find("(segment (start 11.05"));
        board.replace(board.find("(end 11.05 10)"), std::string("(end 11.05 10)").size(), "(end 8 10)");
        open(board);
        GuiRotationCard card(doc, "R1", 100, allow);
        CHECK_THROWS_AS(card.rotate(90), std::invalid_argument);
    }
    SECTION("The final connectivity check detects a broken arc connection") {
        auto board = traces;
        board.replace(board.find("(segment"), board.rfind(')') - board.find("(segment"),
                      R"((arc (start 11.05 10) (mid 15.525 5.525) (end 20 10) (width 0.1) (layer "F.Cu") (net "N")))");

        open(board);
        GuiRotationCard card(doc, "R1", 100, allow);
        CHECK_THROWS_AS(card.rotate(-90), std::invalid_argument);
        CHECK_THROWS(card.commit());
    }
    CHECK_FALSE(doc.preview());
    CHECK_FALSE(doc.can_undo());
}

}  // namespace
