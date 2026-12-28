// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_guided_place.hpp"
#include "cross_probe_files.hpp"

#include <catch2/catch_approx.hpp>

#include <limits>

namespace {
using Place = kr::SchematicGuidedPlace;
using Result = Place::Result;
using Problem = Place::Problem;
using Side = kr::PlacementSide;
using Catch::Approx;
constexpr Place::Pin left{1, 0}, right{2, 0};
constexpr Place::Pose cursor{20000, 20000, 0, Side::Front};

struct Layout : probe_test::Files {
    kr::GuiDocument doc;
    std::string pcb = R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (net "SIG") (net "BIAS")
      (gr_rect (start 0 0) (end 60 40) (layer "Edge.Cuts"))
      (footprint "IC" (layer "F.Cu") (uuid left) (at 10 10) (path "/a/chip") (property "Reference" "U1")
        (fp_rect (start -2 -2) (end 2 2) (layer "F.CrtYd"))
        (pad "1" smd rect (at 1 0) (size 1 1) (layers "F.Cu") (net "SIG"))
        (pad "3" smd circle (at 0 1) (size 1 1) (layers "F.Cu") (net "BIAS")))
      (footprint "IC" (layer "F.Cu") (uuid right) (at 30 10) (path "/b/chip") (property "Reference" "U1")
        (fp_rect (start -2 -2) (end 2 2) (layer "F.CrtYd"))
        (pad "1" smd rect (at 1 0) (size 1 1) (layers "F.Cu") (net "SIG"))
        (pad "3" smd circle (at 0 1) (size 1 1) (layers "F.Cu") (net "BIAS")))))";

    void load(const std::string& extra = {}) {
        pcb.insert(pcb.size() - 1, extra);
        write(board, pcb);
        probe.open(root);
        doc.open(board);
    }

    Place start(std::initializer_list<Place::Pin> pins) {
        return Place(doc, probe, std::span(pins.begin(), pins.size()));
    }

    void unchanged(const Place& place) {
        REQUIRE(place.remaining().size() == 2);
        CHECK(place.remaining()[0].symbol == left);
        REQUIRE(probe.focus());
        CHECK(probe.focus()->pin == left);
        CHECK(doc.snapshot().design->board == pcb);
        CHECK_FALSE(doc.preview());
        CHECK_FALSE(doc.can_undo());
    }
};

TEST_CASE_METHOD(Layout, "Guided placement uses the selection order across sheet instances", "[guided_place]") {
    load();
    auto place = start({right, left, right});
    REQUIRE(place.remaining().size() == 2);
    CHECK(place.remaining()[0].footprint == 1);
    CHECK(place.remaining()[1].footprint == 0);
    CHECK(place.issues().empty());
    CHECK(probe.sheet() == 2);
    CHECK(probe.highlight(right) == kr::GuiCrossProbe::part_color);
    CHECK(probe.highlight(left) == 0);
    const auto first = place.preview(cursor);
    REQUIRE(first);
    CHECK(first->part.reference == "U1");
    CHECK(first->part.uuid == "right");
    CHECK_FALSE(first->part.active_courtyard().empty());
    REQUIRE(first->lines.size() == 2);
    CHECK(first->lines[0].net == "SIG");
    CHECK(first->lines[0].from_um.x == 21000);
    CHECK(first->lines[0].to_um.x == 11000);
    CHECK(first->lines[1].from_um.y == 21000);
    const Place::Pose turn{25000, 22000, 90, Side::Back};
    const auto rotated = place.preview(turn);
    REQUIRE(rotated);
    REQUIRE(rotated->lines.size() == 2);
    CHECK(rotated->part.side == Side::Back);
    CHECK(rotated->lines[0].from_um.x == Approx(25000));
    CHECK(rotated->lines[0].from_um.y == Approx(21000));
    CHECK(rotated->lines[1].from_um.x == Approx(24000));
    CHECK(rotated->lines[0].to_um.y == 10000);
    CHECK_FALSE(doc.dirty());
    REQUIRE(place.drop(turn) == Result::Placed);
    REQUIRE(place.remaining().size() == 1);
    CHECK(probe.sheet() == 1);
    CHECK(probe.highlight(left) == kr::GuiCrossProbe::part_color);
    const auto next = place.preview(turn);
    REQUIRE(next);
    CHECK(next->active.symbol == left);
    CHECK(next->part.uuid == "left");
    REQUIRE(next->lines.size() == 2);
    CHECK(next->lines[0].to_um.y == Approx(21000));
    const auto saved = doc.snapshot().design->board;
    const auto after = kr::read_kicad_pcb(saved);
    const auto& before = probe.pcb().board();
    REQUIRE(after.footprints.size() == 2);
    CHECK(after.footprints[0].position_um.x == 10000);
    CHECK(after.footprints[1].position_um.x == 25000);
    for (std::size_t i = 0; i < 2; ++i) {
        REQUIRE(after.footprints[i].pads.size() == 2);
        for (std::size_t j = 0; j < 2; ++j)
            CHECK(after.footprints[i].pads[j].net_name == before.footprints[i].pads[j].net_name);
    }
    REQUIRE(place.drop(cursor) == Result::Placed);
    CHECK_FALSE(probe.focus());
    CHECK_FALSE(place.preview(cursor));
    CHECK(place.drop(cursor) == Result::Empty);
    REQUIRE(place.undo());
    CHECK(doc.snapshot().design->board == saved);
    REQUIRE(place.remaining().size() == 1);
    CHECK(place.remaining().front().symbol == left);
    REQUIRE(place.undo());
    CHECK(doc.snapshot().design->board == pcb);
    CHECK_FALSE(doc.dirty());
    CHECK_FALSE(place.undo());
    REQUIRE(place.remaining().size() == 2);
    CHECK(place.remaining().front().symbol == right);
}

TEST_CASE_METHOD(Layout, "Guided placement can start with two parts outside the board", "[guided_place]") {
    pcb.replace(pcb.find("(at 10 10)"), 10, "(at 70 10)");
    pcb.replace(pcb.find("(at 30 10)"), 10, "(at 90 10)");
    load();
    auto place = start({right, left});
    REQUIRE(place.drop(cursor) == Result::Placed);
    const auto moved = kr::extract_placement_board_from_text(doc.snapshot().design->board);
    REQUIRE(moved.parts.size() == 2);
    CHECK(moved.parts[0].x_um == 70000);
    CHECK(moved.parts[1].x_um == 20000);
    REQUIRE(place.undo());
    CHECK(doc.snapshot().design->board == pcb);
}

TEST_CASE_METHOD(Layout, "Guided placement joins both units of one amplifier", "[guided_place]") {
    auto sch = bytes(channel);
    sch.insert(sch.size() - 1, R"((symbol (lib_id "IC") (uuid second) (at 20 10 0) (unit 2)
      (property "Reference" "U?" (at 20 10))
      (instances (project "radio" (path "/root/a" (reference "U1") (unit 2))
                                  (path "/root/b" (reference "U1") (unit 2))))))");
    write(channel, sch);
    write(netlist, R"((export
      (components (comp (ref "U1") (sheetpath (tstamps "/a/")) (tstamps "chip" "second")))
      (nets (net (name "SIG") (node (ref "U1") (pin "1")))
            (net (name "BIAS") (node (ref "U1") (pin "3"))))))");
    load();
    auto place = start({{1, 2}, left});
    CHECK(place.issues().empty());
    REQUIRE(place.remaining().size() == 1);
    CHECK(place.remaining().front().symbol == Place::Pin{1, 2});
    CHECK(place.drop(cursor) == Result::Placed);
    CHECK(place.remaining().empty());
}

TEST_CASE_METHOD(Layout, "Guided placement reports each excluded selection", "[guided_place]") {
    SECTION("No selection") {
        load();
        auto place = start({});
        CHECK(place.issues().empty());
        CHECK_FALSE(place.preview(cursor));
        CHECK_FALSE(place.undo());
    }
    SECTION("Two footprints have the same path and the other path has no footprint") {
        pcb.replace(pcb.find("/b/chip"), 7, "/a/chip");
        load();
        auto place = start({right, left});
        CHECK(place.remaining().empty());
        REQUIRE(place.issues().size() == 2);
        CHECK(place.issues()[0].problem == Problem::Absent);
        CHECK(place.issues()[1].problem == Problem::Ambiguous);
        CHECK_FALSE(probe.focus());
    }
    SECTION("The part and the group are locked") {
        pcb.insert(pcb.find("(uuid left)"), "(locked yes) ");
        load(R"((group "fixed" (uuid group) (locked yes) (members "right")))");
        auto place = start({left, right});
        REQUIRE(place.issues().size() == 2);
        CHECK(place.issues()[0].problem == Problem::Locked);
        CHECK(place.issues()[1].problem == Problem::Locked);
        CHECK(place.remaining().empty());
    }
    CHECK_FALSE(doc.dirty());
}

TEST_CASE_METHOD(Layout, "Guided placement keeps the active part after a refusal", "[guided_place]") {
    write(dir / "radio.kicad_dru", "(version 1)\n(rule gap (constraint courtyard_clearance (min 1mm)))\n");
    load(R"((zone (layer "F.Cu") (keepout (footprints not_allowed))
              (polygon (pts (xy 19 19) (xy 22 19) (xy 22 22) (xy 19 22))))
            (zone (layer "F.Cu") (keepout (pads not_allowed))
              (polygon (pts (xy 39 19) (xy 42 19) (xy 42 22) (xy 39 22)))))");
    auto place = start({left, right});
    CHECK(place.drop({10000, 10000, 0, Side::Front}) == Result::Unchanged);
    CHECK(place.drop({std::numeric_limits<double>::infinity(), 0, 0, Side::Back}) == Result::Illegal);
    CHECK(place.drop({61000, 5000, 0, Side::Front}) == Result::Illegal);
    CHECK(place.drop({1000, 5000, 0, Side::Front}) == Result::Illegal);
    CHECK(place.drop({30000, 10000, 0, Side::Front}) == Result::Illegal);
    CHECK(place.drop({34500, 10000, 0, Side::Front}) == Result::Illegal);
    CHECK(place.drop(cursor) == Result::Illegal);
    CHECK(place.drop({40000, 20000, 0, Side::Front}) == Result::Illegal);
    unchanged(place);
    CHECK(place.drop({45000, 20000, 0, Side::Front}) == Result::Placed);
}

TEST_CASE_METHOD(Layout, "Guided placement protects the copper on each layer", "[guided_place]") {
    SECTION("The pad has a gap that is less than the rule limit") {
        write(dir / "radio.kicad_dru", "(version 1)\n(rule gap (constraint clearance (min 0.5mm)))\n");
        load(R"((segment (start 21.9 20) (end 25 20) (width 0.2) (layer "F.Cu") (net "BIAS")))");
        auto place = start({left, right});
        CHECK(place.drop(cursor) == Result::InvalidCopper);
        unchanged(place);
    }
    SECTION("The other pad has no courtyard") {
        load(R"((footprint "R" (layer "F.Cu") (at 21 20) (property "Reference" "R1")
                  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "BIAS"))))");
        auto place = start({left, right});
        CHECK(place.drop(cursor) == Result::InvalidCopper);
        unchanged(place);
    }
    SECTION("A track joins the pads") {
        load(R"((segment (start 11 10) (end 31 10) (width 0.3) (layer "F.Cu") (net "SIG")))");
        auto place = start({left, right});
        CHECK(place.drop(cursor) == Result::Disconnected);
        CHECK(place.drop({10000, 10000, 0, Side::Back}) == Result::Disconnected);
        unchanged(place);
    }
    SECTION("A pad touches a different net") {
        load(R"((segment (start 21 20) (end 25 20) (width 0.3) (layer "F.Cu") (net "BIAS"))
                (via (at 26 20) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu") (net "BIAS"))
                (arc (start 31 20) (mid 33 18) (end 35 20) (width 0.4) (layer "F.Cu") (net "BIAS"))
                (zone (layer "F.Cu") (net "BIAS")
                  (polygon (pts (xy 40 19) (xy 43 19) (xy 43 22) (xy 40 22)))
                  (filled_polygon (layer "F.Cu") (pts (xy 40 19) (xy 43 19) (xy 43 22) (xy 40 22)))))");
        auto place = start({left, right});
        for (const double x : {20000, 25000, 30000, 40000}) {
            CAPTURE(x);
            CHECK(place.drop({x, 20000, 0, Side::Front}) == Result::InvalidCopper);
        }
        unchanged(place);
        REQUIRE(place.drop({20000, 20000, 0, Side::Back}) == Result::Placed);
        REQUIRE(place.undo());
        unchanged(place);
    }
}

TEST_CASE_METHOD(Layout, "Guided placement protects other edits and checks the revision", "[guided_place]") {
    load();
    auto place = start({left, right});
    kr::GuiCommand edit;
    edit.base_revision = doc.revision();
    edit.edits.upsert_properties.push_back({"owner", "test"});
    doc.stage(edit);
    CHECK(place.drop(cursor) == Result::Busy);
    REQUIRE(doc.preview());
    doc.accept();
    CHECK(place.drop(cursor) == Result::Stale);
    CHECK_FALSE(place.preview(cursor));
    CHECK_FALSE(place.undo());
    REQUIRE(place.remaining().size() == 2);
    CHECK(place.remaining().front().symbol == left);
    CHECK_THROWS_AS(start({left}), std::invalid_argument);
}

TEST_CASE_METHOD(Layout, "Guided placement refuses a board that changed on disk", "[guided_place]") {
    load();
    auto place = start({left, right});
    write(board, pcb + "\n");
    CHECK(place.drop(cursor) == Result::Error);
    CHECK_FALSE(place.error().empty());
    unchanged(place);
    probe.open(root);
    CHECK(place.drop(cursor) == Result::Stale);
    REQUIRE(place.remaining().size() == 2);
    CHECK(place.remaining().front().symbol == left);
}

TEST_CASE_METHOD(Layout, "Guided placement keeps the first drop on cancel and reload", "[guided_place]") {
    load();
    auto place = start({left, right});
    REQUIRE(place.drop(cursor) == Result::Placed);
    const auto saved = doc.snapshot().design->board;
    place.cancel();
    CHECK_FALSE(probe.focus());
    CHECK(place.remaining().empty());
    CHECK_FALSE(place.preview(cursor));
    CHECK(doc.snapshot().design->board == saved);
    doc.save();
    kr::GuiDocument copy;
    copy.open(board);
    CHECK(copy.snapshot().design->board == saved);
    doc.undo();
    CHECK(doc.snapshot().design->board == pcb);
    doc.save();
    copy.open(board);
    CHECK(copy.snapshot().design->board == pcb);
}
}  // namespace
