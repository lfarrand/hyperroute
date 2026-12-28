// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "cross_probe_files.hpp"

#include <set>

namespace {
using probe_test::Files;
using Probe = kr::GuiCrossProbe;
using Status = Probe::Status;
using Kind = kr::GuiPcbKind;

TEST_CASE_METHOD(Files, "Cross probe keeps local nets separate and restores the view", "[cross_probe]") {
    const auto pcb = bytes(board), source = bytes(root), sheet = bytes(channel);
    auto& viewer = probe.viewer();
    viewer.visit(2);
    viewer.current().camera = {{7, 9}, 4};
    probe.layer(1, true);
    probe.layer(0, false);
    const auto order = probe.pcb().draw_order();
    probe.from_pin({1, 0});
    REQUIRE(probe.focus());
    CHECK(probe.pcb().visible(0));
    CHECK(probe.sheet() == 1);
    CHECK(probe.focus()->pad == Probe::Pad{0, 0});
    const auto left = probe.nets().at("/Left/SIG");
    CHECK(probe.highlight(Probe::Pin{1, 1}) == left);
    CHECK(probe.highlight(Probe::Pin{2, 0}) == 0);
    CHECK(probe.highlight(object(Kind::Pad, 1)) == 0);
    for (auto kind : {Kind::Segment, Kind::Via, Kind::Arc, Kind::Pad})
        CHECK(probe.highlight(object(kind)) == left);
    CHECK(probe.highlight(object(Kind::Pad, 0, 1)) == left);
    probe.step();
    CHECK(probe.focus()->pad == Probe::Pad{0, 1});
    probe.step();
    CHECK(probe.focus()->pin == Probe::Pin{1, 1});
    probe.step();
    CHECK(probe.focus()->pad == Probe::Pad{0, 0});
    probe.from_board(object(Kind::Zone), true);
    CHECK(probe.sheet() == 2);
    REQUIRE(probe.nets().size() == 2);
    CHECK(probe.nets().at("/Right/SIG") != left);
    probe.step("/Left/SIG");
    REQUIRE(probe.focus());
    CHECK(probe.focus()->pad == Probe::Pad{0, 0});
    probe.step("/Left/SIG");
    CHECK(probe.focus()->pad == Probe::Pad{0, 1});
    const auto colors = probe.nets();
    probe.from_board(object(Kind::Pad, 1));
    probe.from_board(object(Kind::Segment), true);
    CHECK(colors == probe.nets());
    probe.layer(0, true);
    probe.layer(1, false);
    CHECK(bytes(board) == pcb);
    probe.clear();
    CHECK(probe.status() == Status::Clear);
    CHECK_FALSE(probe.focus());
    CHECK(probe.nets().empty());
    CHECK(probe.pcb().active() == 1);
    CHECK_FALSE(probe.pcb().visible(0));
    CHECK(probe.pcb().visible(1));
    CHECK(probe.pcb().draw_order() == order);
    CHECK(probe.sheet() == 2);
    CHECK(viewer.current().camera.center.x == 7);
    CHECK(viewer.current().camera.center.y == 9);
    CHECK(viewer.current().camera.scale == 4);
    CHECK(bytes(root) == source);
    CHECK(bytes(channel) == sheet);
    CHECK(bytes(board) == pcb);
}

TEST_CASE_METHOD(Files, "Cross probe links clicks and parts in both directions", "[cross_probe]") {
    const auto& camera = probe.pcb().camera();
    probe.pick_board(camera.screen({12000, 10000}), false);
    REQUIRE(probe.focus());
    CHECK(probe.focus()->pad == Probe::Pad{0, 1});
    CHECK(probe.focus()->pin == Probe::Pin{1, 0});
    probe.from_board(object(Kind::Part, 1));
    CHECK(probe.highlight(object(Kind::Part, 1)) == Probe::part_color);
    CHECK(probe.highlight(Probe::Pin{2, 0}) == Probe::part_color);
    CHECK_FALSE(probe.highlight(Probe::Pin{1, 0}));
    CHECK_FALSE(probe.highlight(object(Kind::Zone)));
    auto& s = probe.viewer().current();
    s.camera.scale = 5;
    probe.pick_sheet(s.camera.project(s.pins[0].contact), 1, false);
    CHECK(probe.focus()->pad == Probe::Pad{1, 0});
    probe.from_pin({1, 1}, false, true);
    CHECK(probe.highlight(object(Kind::Pad, 0, 1)) == Probe::part_color);
    probe.pick_board({0, 0}, false);
    CHECK_FALSE(probe.focus());
    probe.step();
    probe.pick_board(camera.screen({11000, 10000}), false);
    REQUIRE(probe.focus());
    CHECK(probe.focus()->net == "/Left/SIG");
    probe.pick_sheet({-9999, -9999}, 1, false);
    CHECK_FALSE(probe.focus());
    probe.open(root);
    CHECK(probe.nets().empty());
}

TEST_CASE_METHOD(Files, "Cross probe rejects absent or ambiguous peers", "[cross_probe]") {
    auto data = bytes(board);
    SECTION("A missing footprint has no reference fallback") {
        data.replace(data.find("/b/chip"), 7, "/b/other");
        write(board, data);
        probe.open(root);
        probe.from_pin({1, 0});
        probe.from_pin({2, 0});
        CHECK(probe.status() == Status::Absent);
        probe.from_board(object(Kind::Pad, 1));
        CHECK(probe.status() == Status::Absent);
        probe.from_board(object(Kind::Zone));
        CHECK(probe.status() == Status::Absent);
    }
    SECTION("Two footprints claim the same symbol") {
        data.replace(data.find("/b/chip"), 7, "/A/chip");
        write(board, data);
        probe.open(root);
        probe.from_pin({1, 0});
        CHECK(probe.status() == Status::Ambiguous);
        probe.from_board(object(Kind::Pad, 1));
        CHECK(probe.status() == Status::Ambiguous);
    }
    SECTION("Two pads with one number have different nets") {
        data.replace(data.find("/Left/SIG", data.find("(pad")), 9, "/Right/SIG");
        write(board, data);
        probe.open(root);
        probe.from_pin({1, 0});
        CHECK(probe.status() == Status::Ambiguous);
    }
    SECTION("A click cannot select two pins at the same position") {
        probe.viewer().visit(1);
        probe.pick_sheet({}, 1, false);
        CHECK(probe.status() == Status::Ambiguous);
    }
    SECTION("Overlapping pads belong to different nets") {
        data.replace(data.find("30 10"), 5, "10 10");
        write(board, data);
        probe.open(root);
        probe.resize({800, 400});
        probe.pick_board(probe.pcb().camera().screen({12000, 10000}), false);
        CHECK(probe.status() == Status::Ambiguous);
    }
    CHECK_FALSE(probe.focus());
    CHECK(probe.nets().empty());
}

TEST_CASE_METHOD(Files, "Cross probe checks the netlist for a second unit", "[cross_probe]") {
    auto sch = bytes(channel);
    sch.insert(sch.size() - 1, R"((symbol (lib_id "IC") (uuid second) (at 20 10 0) (unit 2)
        (property "Reference" "U?" (at 20 10))
        (instances (project "radio" (path "/root/a" (reference "U1") (unit 2))
                                    (path "/root/b" (reference "U1") (unit 2))))))");
    write(channel, sch);
    auto data = bytes(board);
    data.replace(data.find("(pad \"2\""), 8, "(pad \"3\"");
    write(board, data);
    const std::string net = R"((export
      (components (comp (ref "U1") (sheetpath (tstamps "/a/")) (tstamps "chip" "second")))
      (nets (net (name "/Left/SIG") (node (ref "U1") (pin "1")) (node (ref "U1") (pin "3"))))))";
    write(netlist, net);
    probe.open(root);
    probe.from_board(object(Kind::Pad, 0, 2));
    REQUIRE(probe.focus());
    CHECK(probe.focus()->pin == Probe::Pin{1, 2});
    CHECK(probe.viewer().current().pins.at(2).unit == 2);
    probe.from_pin({2, 2});
    CHECK(probe.status() == Status::Absent);
    auto stale = net;
    stale.replace(stale.find("/Left/SIG"), 9, "/Right/SIG");
    write(netlist, stale);
    probe.open(root);
    probe.from_pin({1, 2});
    CHECK(probe.status() == Status::Ambiguous);
    auto missing = net;
    missing.replace(missing.find("(pin \"3\")"), 9, "(pin \"9\")");
    write(netlist, missing);
    probe.open(root);
    probe.from_pin({1, 2});
    CHECK(probe.status() == Status::Absent);
    write(netlist, "(bad)");
    CHECK_THROWS(probe.open(root));
}
TEST_CASE_METHOD(Files, "Cross probe separates unnamed pads and assigns distinct net colors", "[cross_probe]") {
    std::string sch = R"((kicad_sch (uuid root)
        (lib_symbols (symbol "R" (symbol "R_1_1"
          (pin input line (at -2 0 0) (length 1) (name "P") (number "1"))))))";
    std::string pcb = R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal)))";
    for (int i = 0; i < 10; ++i) {
        const auto n = std::to_string(i);
        const auto net = i < 8 ? "(net \"N" + n + "\")" : "";
        sch += "(symbol (lib_id \"R\") (uuid id" + n + ") (at 10 10 0) (unit 1)"
               " (property \"Reference\" \"R" + n + "\" (at 10 10)))";
        pcb += net + "(footprint \"R\" (layer \"F.Cu\") (at " + n + " 2) (path \"/id" + n + "\")"
               " (property \"Reference\" \"R" + n + "\")"
               " (pad \"1\" smd circle (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") " + net + "))";
    }
    write(root, sch + ")");
    write(board, pcb + ")");
    probe.open(root);
    for (std::size_t i = 0; i < 8; ++i) probe.from_pin({0, i}, true);
    REQUIRE(probe.nets().size() == 8);
    std::set<Probe::Color> used{0, Probe::part_color};
    for (const auto& entry : probe.nets()) CHECK(used.insert(entry.second).second);
    probe.from_pin({0, 8});
    CHECK(probe.nets().empty());
    CHECK(probe.highlight(Probe::Pin{0, 8}) == Probe::part_color);
    CHECK(probe.highlight(object(Kind::Pad, 8)) == Probe::part_color);
    CHECK_FALSE(probe.highlight(object(Kind::Pad, 9)));
    probe.step();
    REQUIRE(probe.focus());
    CHECK(probe.focus()->pad == Probe::Pad{8, 0});
}
}  // namespace
