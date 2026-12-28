// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/canvas_focus_notes.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>

namespace {
using namespace kr;

CanvasView initial_view() {
    return {{{"F.Cu", true}, {"B.Cu", false}, {"In1.Cu", true}, {"F.Fab", false},
             {"B.Fab", true}, {"Edge.Cuts", true}},
            "F.Cu", InactiveLayers::Dim, true, 0.65, {{FocusChip::Kind::Net, "Prior", 0xabcdef}}};
}

TEST_CASE("Canvas layers keep the visibility mask separate from the active layer", "[canvas439]") {
    CanvasFocus canvas(initial_view());
    using Mode = InactiveLayers;
    for (auto mode : {Mode::Dim, Mode::Hide, Mode::Show}) {
        canvas.inactive(mode);
        CHECK(canvas.presentation("F.Cu") == Mode::Show);
        CHECK(canvas.presentation("In1.Cu") == mode);
        CHECK(canvas.presentation("B.Cu") == Mode::Hide);
        CHECK(canvas.presentation("unknown") == Mode::Hide);
    }
    auto check = [&](LayerGroup group, std::vector<std::string> expected) {
        canvas.group(group);
        std::vector<std::string> shown;
        for (const auto& [name, on] : canvas.view().layers) {
            if (on) shown.push_back(name);
        }
        CHECK(shown == expected);
    };
    check(LayerGroup::Front, {"F.Cu", "F.Fab"});
    check(LayerGroup::Back, {"B.Cu", "B.Fab"});
    CHECK(canvas.view().active == "B.Cu");
    check(LayerGroup::Copper, {"B.Cu", "F.Cu", "In1.Cu"});
    check(LayerGroup::Fab, {"B.Fab", "F.Fab"});
    check(LayerGroup::All, {"B.Cu", "B.Fab", "Edge.Cuts", "F.Cu", "F.Fab", "In1.Cu"});
    CHECK_THROWS_AS(canvas.activate("unknown"), std::invalid_argument);
    canvas.show("F.Cu", false);
    CHECK(canvas.presentation("F.Cu") == Mode::Hide);
}

TEST_CASE("Canvas filters cannot remove an edit lock", "[canvas439]") {
    using P = PcbFilter;
    using S = SheetFilter;
    constexpr P pcb[] = {P::Footprints, P::Pads, P::Tracks, P::Vias, P::Zones, P::Graphics, P::Text};
    constexpr S sheet[] = {S::Symbols, S::WiresAndBuses, S::Labels, S::Graphics, S::Text};
    SelectionFilter filter;
    for (auto type : pcb) {
        filter.none_pcb();
        CHECK(filter.selects(S::Symbols));
        CHECK_FALSE(filter.selects(type, false));
        filter.set(type, true);
        for (auto candidate : pcb) CHECK(filter.selects(candidate, false) == (type == candidate));
        CHECK_FALSE(filter.selects(type, true));
        filter.set(P::LockedItems, true);
        CHECK_FALSE(filter.selects(P::LockedItems, true));
        CHECK(filter.selects(type, true));
        CHECK_FALSE(filter.can_edit(true, true));
        filter.set(type, false);
        CHECK_FALSE(filter.selects(type, true));
    }
    filter.all_pcb();
    for (auto type : sheet) {
        filter.none_sheet();
        for (auto item : pcb) CHECK(filter.selects(item, true));
        CHECK_FALSE(filter.selects(type));
        filter.set(type, true);
        for (auto candidate : sheet) CHECK(filter.selects(candidate) == (type == candidate));
        CHECK_FALSE(filter.can_edit(true, true));
    }
    filter.all_sheet();
    for (auto type : sheet) CHECK(filter.selects(type));
    CHECK_FALSE(filter.can_edit(false, false));
    CHECK(filter.can_edit(false, true));
}

TEST_CASE("Canvas focus restores all view controls after a flip and a layer change", "[canvas439]") {
    CanvasFocus canvas(initial_view());
    const GuiCamera camera{{800, 600}, {50, 20}, 2};
    const Vec2 p{80, 5};
    CHECK(canvas.screen(camera, p).x == 340);
    const auto world = canvas.world(camera, {340, 270});
    CHECK(world.x == p.x);
    CHECK(world.y == p.y);
    CHECK_THROWS_AS(canvas.focus({}, {""}), std::invalid_argument);
    CHECK(canvas.banner().empty());
    canvas.focus({"VCC", "GND", "GND"}, {"U1", "GND"});
    CHECK(canvas.banner() == "Focus Mode");
    const auto chips = canvas.view().chips;
    REQUIRE(chips.size() == 4);
    CHECK(chips[0].name == "GND");
    CHECK(chips[0].kind == FocusChip::Kind::Net);
    CHECK(chips[2].kind == FocusChip::Kind::Part);
    CHECK(chips[0].rgb != chips[2].rgb);
    canvas.background(-1);
    CHECK(canvas.view().background == 0);
    canvas.background(2);
    CHECK(canvas.view().background == 1);
    CHECK_THROWS_AS(canvas.background(std::numeric_limits<double>::quiet_NaN()), std::invalid_argument);
    canvas.background(0.18);
    canvas.flip();
    canvas.group(LayerGroup::Back);
    canvas.activate("B.Cu");
    canvas.inactive(InactiveLayers::Hide);
    CHECK(canvas.screen(camera, p).x == 460);
    CHECK(canvas.world(camera, {460, 270}).x == p.x);
    CHECK(canvas.intensity("N", "U2") == 0.18);
    CHECK(canvas.intensity("VCC", "U2") == 1);
    CHECK(canvas.intensity("N", "U1") == 1);
    canvas.focus({"GND", "VCC"}, {"GND", "U1"});
    CHECK(canvas.view().chips == chips);
    canvas.focus({"A", "B", "C", "D", "E", "F", "G"}, {});
    CHECK(canvas.view().chips.at(6).rgb == 0x9e3779);
    canvas.focus({}, {"U2"});
    CHECK(canvas.intensity("VCC", "U1") == 0.18);
    CHECK(canvas.bottom_hints.back().keys == "Esc");
    canvas.escape();
    canvas.escape();
    CHECK(canvas.banner().empty());
    CHECK(canvas.view() == initial_view());
    CHECK(canvas.intensity("N", "U2") == 1);
}

using Kind = CanvasAnchor::Kind;

const std::string pad = R"((pad "1" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net "GND") (uuid p1)))";
const std::string segment =
    R"((segment (start 12 10) (end 28 10) (width 0.5) (layer "F.Cu") (net "GND") (uuid t1)))";

std::string change(std::string s, const std::string& before, const std::string& after) {
    return s.replace(s.find(before), before.size(), after);
}

GuiDesign design(const std::string& pads = pad, const std::string& tracks = segment) {
    GuiDesign d;
    d.board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (net "GND")
      (footprint "R" (layer "F.Cu") (uuid part) (at 10 10)
       (property "Reference" "R1" (at 0 0) (layer "F.SilkS")) )" + pads + ")" + tracks + ")";
    return d;
}

TEST_CASE("Canvas notes keep the target and the decision when the order changes", "[canvas439]") {
    CanvasNotes notes;
    const auto other = change(change(pad, "p1", "p2"), "at 2", "at 4");
    const CanvasAnchors board("a", design(other + pad));
    const std::string text = "Check \"R1\".\nUse \\ and \t here.";
    CHECK(notes.attach(board, Kind::Pad, "p1", {0.1, -0.0}, text) == 1);
    CHECK(notes.attach(board, Kind::Segment, "t1", {40, -12}, "Trace") == 2);
    notes.resolve(1, board);
    notes.reorder(1, 2);
    const auto json = notes.save();
    auto copy = CanvasNotes::load(json);
    REQUIRE(copy.size() == 2);
    CHECK(copy.save() == json);
    CHECK(copy.note(2).text == text);
    CHECK(copy.note(2).resolved);
    CHECK_FALSE(copy.note(1).resolved);
    const CanvasAnchors reordered("a", design(pad + other));
    const CanvasAnchors skipped("a", design("(pad 0)" + pad + other));
    CHECK(copy.leader(2, skipped).state == AnchorState::Current);
    const auto p = copy.leader(2, reordered);
    REQUIRE(p.state == AnchorState::Current);
    REQUIRE(p.target_um);
    CHECK(p.target_um->x == 12000);
    CHECK(p.target_um->y == 10000);
    CHECK(p.label_um.x == 0.1);
    const auto t = copy.leader(1, board);
    REQUIRE(t.target_um);
    CHECK(t.target_um->x == 20000);
    CHECK(t.target_um->y == 10000);
    CHECK(t.label_um.x == 40);
    CHECK(t.label_um.y == -12);
    copy.reorder(2, 1);
    CHECK(copy.note(1).anchor.uuid == "p1");
    CHECK_THROWS_AS(copy.reorder(0, 1), std::invalid_argument);
    CHECK_THROWS_AS(copy.reorder(1, 3), std::invalid_argument);
    CHECK_THROWS_AS(copy.note(0), std::out_of_range);
}

TEST_CASE("Canvas notes flag a moved pad and reject an uncertain target after reload", "[canvas439]") {
    CanvasNotes notes;
    const CanvasAnchors board("a", design());
    notes.attach(board, Kind::Pad, "p1", {1, 2}, "Pad");
    notes.attach(board, Kind::Segment, "t1", {}, "Trace");
    const auto json = notes.save();
    auto copy = CanvasNotes::load(json);
    const CanvasAnchors moved("a", design(change(pad, "at 2", "at 5")));
    const auto line = copy.leader(1, moved);
    CHECK(line.state == AnchorState::Moved);
    REQUIRE(line.target_um);
    CHECK(line.target_um->x == 15000);
    CHECK(line.label_um.x == 1);
    CHECK_THROWS_AS(copy.resolve(1, moved), std::invalid_argument);
    auto check = [&](std::size_t n, const GuiDesign& revision, AnchorState state) {
        const CanvasAnchors updated("a", revision);
        const auto alert = copy.leader(n, updated);
        CHECK(alert.state == state);
        CHECK_FALSE(alert.target_um);
        CHECK_THROWS_AS(copy.resolve(n, updated), std::invalid_argument);
    };
    const auto half = change(segment, "28 10", "20 10");
    const auto rest = change(change(segment, "12 10", "20 10"), "t1", "t2");
    check(2, design(pad, half + rest), AnchorState::Changed);
    check(2, design(pad, change(half, "t1", "t3") + rest), AnchorState::Missing);
    check(2, design(pad, half + segment), AnchorState::Ambiguous);
    check(2, design(pad, ""), AnchorState::Missing);
    check(1, design(change(pad, "size 1", "size 2")), AnchorState::Changed);
    check(1, design(change(pad, "GND", "VCC")), AnchorState::Changed);
    check(1, design(change(pad, "p1", "p2")), AnchorState::Missing);
    check(1, design(""), AnchorState::Missing);
    check(1, design(pad + pad), AnchorState::Ambiguous);
    auto changed = design();
    changed.rules = "rules";
    check(1, changed, AnchorState::Changed);
    changed.project = "project";
    check(2, changed, AnchorState::Changed);
    CHECK(copy.leader(1, CanvasAnchors("b", design())).state == AnchorState::Missing);
    CHECK(copy.save() == json);
}

TEST_CASE("Canvas notes reject invalid input", "[canvas439]") {
    CanvasNotes notes;
    const CanvasAnchors board("a", design(pad + change(pad, "(uuid p1)", "")));
    const CanvasAnchors duplicate("a", design(pad + pad));
    CHECK_THROWS_AS(notes.attach(duplicate, Kind::Pad, "p1", {}, "x"), std::invalid_argument);
    CHECK_THROWS_AS(notes.attach(board, Kind::Segment, "p1", {}, "x"), std::invalid_argument);
    CHECK_THROWS_AS(notes.attach(board, Kind::Pad, "", {}, "x"), std::invalid_argument);
    CHECK_THROWS_AS(notes.attach(board, Kind::Pad, "p1", {}, ""), std::invalid_argument);
    const auto infinity = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(notes.attach(board, Kind::Pad, "p1", {0, infinity}, "x"), std::invalid_argument);
    CHECK(CanvasNotes::load(notes.save()).size() == 0);
    notes.attach(board, Kind::Pad, "p1", {4, 5}, "x");
    const auto s = notes.save();
    for (const auto& invalid : {s + "?", change(s, "version\":1", "version\":2"),
                                change(s, "\"pad\"", "\"via\""), change(s, "[4,5]", "[4]"),
                                change(s, "false", "0"), change(s, "p1", ""),
                                change(s, "fingerprint\":\"", "fingerprint\":\"z")}) {
        CHECK_THROWS_AS(CanvasNotes::load(invalid), std::invalid_argument);
    }
}
}  // namespace
