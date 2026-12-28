// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pad_align_snap.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>

namespace {
using Snap = kr::PadAlignSnap;
using Action = Snap::Action;
using Axis = Snap::Axis;
using Side = kr::PlacementSide;
using Catch::Approx;

kr::GuiDesign design(const std::string& extra = {}) {
    kr::GuiDesign d;
    d.board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (net "SIG") (net "BIAS")
      (gr_rect (start 0 0) (end 60 40) (layer "Edge.Cuts"))
      (footprint "IC" (layer "F.Cu") (uuid left) (at 10 10) (property "Reference" "U1")
        (pad "1" smd rect (at 1 2) (size 1 1) (layers "F.Cu") (net "SIG") (uuid a)))
      (footprint "IC" (layer "F.Cu") (uuid right) (at 32 21) (property "Reference" "U2")
        (pad "2" smd rect (at -2 -1) (size 1 1) (layers "F.Cu") (net "BIAS") (uuid b)))
    )" + extra + ")";
    return d;
}

TEST_CASE("A move and a placement use the same pad centers and keep the nets", "[pad_align_snap]") {
    const auto d = design(R"((footprint "IC" (layer "F.Cu") (at 50 30) (property "Reference" "U3")
        (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net "SIG"))))");
    const Snap move(d, 0, Action::Move, 100);
    const Snap place(d, 0, Action::Place, 100);
    const Snap::Pose cursor{29100, 11567, 0, Side::Front};
    const auto x = move.preview(cursor);
    const auto first = place.preview(cursor);
    REQUIRE(x);
    REQUIRE(first);
    REQUIRE(x->accepted_board);
    CHECK(x->accepted_board == first->accepted_board);
    CHECK_FALSE(first->original);
    REQUIRE(x->original);
    CHECK(x->original->x_um == 10000);
    CHECK(x->original->y_um == 10000);
    REQUIRE(x->guide);
    CHECK(x->guide->axis == Axis::X);
    CHECK(x->guide->active_id == "a");
    CHECK(x->guide->peer_id == "b");
    CHECK(x->guide->coordinate_um == 30000);
    CHECK(x->guide->active_um.x == x->guide->peer_um.x);
    CHECK(x->guide->active_um.y == 13567);
    CHECK(x->guide->peer_um.y == 20000);
    CHECK(x->part.x_um == 29000);
    CHECK(x->part.y_um == 11567);
    REQUIRE(x->lines.size() == 1);
    CHECK(x->lines[0].net == "SIG");
    CHECK(x->lines[0].from_um.x == 30000);
    CHECK(x->lines[0].from_um.y == 13567);
    CHECK(x->lines[0].to_um.x == 50000);
    const auto before = kr::extract_placement_board_from_text(d.board);
    const auto after = kr::extract_placement_board_from_text(*x->accepted_board);
    REQUIRE(after.parts.size() == before.parts.size());
    CHECK(after.parts[0].x_um == x->part.x_um);
    CHECK(after.parts[0].y_um == x->part.y_um);
    for (std::size_t i = 0; i < before.parts.size(); ++i) {
        const auto& a = before.parts[i].pads.at(0);
        const auto& b = after.parts[i].pads.at(0);
        CHECK(a.net_id == b.net_id);
        CHECK(a.net_name == b.net_name);
        CHECK(a.uuid == b.uuid);
    }
    const auto y = move.preview({13234, 17901, 0, Side::Front});
    REQUIRE(y);
    REQUIRE(y->guide);
    CHECK(y->guide->axis == Axis::Y);
    CHECK(y->guide->coordinate_um == 20000);
    CHECK(y->part.x_um == 13234);
    CHECK(y->part.y_um == 18000);
    CHECK(y->lines.at(0).from_um.y == 20000);
    const auto free = move.preview({13236, 17899, 0, Side::Front});
    REQUIRE(free);
    CHECK_FALSE(free->guide);
    CHECK(free->part.y_um == 17899);
    REQUIRE(free->original);
    CHECK(free->original->x_um == 10000);
    CHECK(free->lines.at(0).from_um.y == 19899);
}

TEST_CASE("The writer and the guide use the same rotation and side", "[pad_align_snap]") {
    const Snap move(design(), 0, Action::Move, 80);
    for (auto side : {Side::Front, Side::Back}) {
        const double x = side == Side::Front ? 28000 : 32000;
        const auto p = move.preview({x - 60, 11000, 90, side});
        REQUIRE(p);
        REQUIRE(p->guide);
        CHECK(p->part.x_um == x);
        CHECK(p->guide->active_um.x == 30000);
        CHECK(p->guide->active_um.y == 10000);
        REQUIRE(p->accepted_board);
        const auto saved = kr::extract_placement_board_from_text(*p->accepted_board);
        CHECK(saved.parts[0].angle_deg == 90);
        CHECK(saved.parts[0].side == side);
        CHECK(saved.parts[0].pads[0].position_um.x == 30000);
        if (side == Side::Back) {
            CHECK_FALSE(p->copper);
            auto back = design();
            back.board = *p->accepted_board;
            const auto next = Snap(back, 0, Action::Move, 80).preview({32040, 12500, 90, side});
            REQUIRE(next);
            REQUIRE(next->guide);
            CHECK(next->part.x_um == 32000);
            REQUIRE(next->original);
            CHECK(next->original->side == Side::Back);
            CHECK(next->original->angle_deg == 90);
        }
    }
}

TEST_CASE("The smallest correction comes before pad IDs and the axis", "[pad_align_snap]") {
    for (bool reverse : {false, true}) {
        auto d = design();
        const std::string active = R"((pad "3" smd circle (at 3 4) (size 1 1) (layers "F.Cu") (uuid z)))";
        const std::string peer = R"((pad "4" smd circle (at -2.1 3) (size 1 1) (layers "F.Cu") (uuid c)))";
        d.board.insert(reverse ? d.board.find("(pad") : d.board.find("(uuid a)") + 9, active);
        d.board.insert(reverse ? d.board.find("(pad \"2") : d.board.find("(uuid b)") + 9, peer);
        // The other active pad also needs 50 micrometers. Its peer ID sorts before b.
        d.board.insert(d.board.rfind(")"), R"((footprint "IC" (layer "F.Cu") (at 32 32)
            (property "Reference" "U3") (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (uuid aa))))");
        const Snap move(d, 0, Action::Move, 100);
        const auto tie = move.preview({28950, 17950, 0, Side::Front});
        REQUIRE(tie);
        REQUIRE(tie->guide);
        CHECK(tie->guide->active_id == "a");
        CHECK(tie->guide->peer_id == "b");
        CHECK(tie->guide->axis == Axis::X);
        CHECK(tie->part.x_um == 29000);
        CHECK(tie->part.y_um == 17950);
        CHECK_FALSE(tie->accepted_board);
        const auto smaller = move.preview({28950, 17980, 0, Side::Front});
        REQUIRE(smaller);
        REQUIRE(smaller->guide);
        CHECK(smaller->guide->axis == Axis::Y);
        CHECK(smaller->part.x_um == 28950);
        CHECK(smaller->part.y_um == 18000);
        const auto later = move.preview({27001, 18050, 0, Side::Front});
        REQUIRE(later);
        REQUIRE(later->guide);
        CHECK(later->guide->active_id == "z");
        CHECK(later->guide->peer_id == "b");
        CHECK(later->part.x_um == 27000);
    }
}

TEST_CASE("The copper gap uses the two pad edges and the exact rule", "[pad_align_snap]") {
    auto d = design();
    d.rules = "(version 1)\n(rule gap (constraint clearance (min 0.5mm)))";
    const Snap move(d, 0, Action::Move, 50);
    for (int step : {0, 1}) {
        const auto p = move.preview({27500.0 + step, 18030, 0, Side::Front});
        REQUIRE(p);
        REQUIRE(p->guide);
        CHECK(p->guide->axis == Axis::Y);
        REQUIRE(p->copper);
        const auto& gap = *p->copper;
        CHECK(gap.active_id == "a");
        CHECK(gap.peer_id == "b");
        CHECK(gap.layer == "F.Cu");
        CHECK(gap.actual_um == Approx(500 - step));
        CHECK(gap.limit_um == 500);
        const auto& left = std::get<kr::Shape>(gap.active_edge);
        const auto& right = std::get<kr::Shape>(gap.peer_edge);
        CHECK(left.a.x == Approx(29000 + step));
        CHECK(left.b.x == Approx(29000 + step));
        CHECK(right.a.x == 29500);
        CHECK(right.b.x == 29500);
        CHECK(kr::dist_shape_shape(std::get<kr::Shape>(gap.active_edge),
                                   std::get<kr::Shape>(gap.peer_edge)) == Approx(gap.actual_um));
        CHECK(gap.pass == (step == 0));
        CHECK(p->copper_ok == gap.pass);
        CHECK(p->placement_ok);
        CHECK(p->accepted_board.has_value() == gap.pass);
        CHECK_FALSE(p->courtyard);
    }
}

TEST_CASE("A courtyard can stop a move when copper has sufficient clearance", "[pad_align_snap]") {
    auto d = design();
    const std::string cy = R"((fp_rect (start -2 -2) (end 2 2) (layer "F.CrtYd")))";
    d.board.insert(d.board.find("(pad"), cy);
    d.board.insert(d.board.rfind("(pad"), cy);
    d.board.replace(d.board.find("(at -2 -1)"), 10, "(at -1 -1)");
    d.rules = "(version 1)\n(rule gap (constraint courtyard_clearance (min 0.51mm)))";
    const Snap move(d, 0, Action::Move, 50);
    for (int step : {0, 1}) {
        const auto p = move.preview({27500.0 + step, 18030, 0, Side::Front});
        REQUIRE(p);
        REQUIRE(p->courtyard);
        REQUIRE(p->copper);
        CHECK(p->copper->actual_um == Approx(1500 - step));
        CHECK(p->courtyard->actual_um == Approx(500 - step));
        CHECK(p->courtyard->limit_um == Approx(500));
        CHECK(p->courtyard->layer == "F.CrtYd");
        CHECK(p->courtyard->pass == (step == 0));
        CHECK(p->placement_ok == (step == 0));
        CHECK(p->copper_ok);
        CHECK(p->accepted_board.has_value() == (step == 0));
    }
}

TEST_CASE("The nearest copper can be a track, a via, an arc or a zone", "[pad_align_snap]") {
    const auto d = design(R"(
        (segment (start 15 15) (end 16 15) (width 0.2) (layer "F.Cu") (net "BIAS") (uuid t))
        (via (at 21 15) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu") (net "BIAS") (uuid v))
        (arc (start 31 15) (mid 33 13) (end 35 15) (width 0.4) (layer "F.Cu") (net "BIAS") (uuid r))
        (zone (layer "F.Cu") (net "BIAS") (uuid f)
          (polygon (pts (xy 41 15) (xy 46 15) (xy 46 18) (xy 41 18)))
          (filled_polygon (layer "F.Cu") (pts (xy 41 15) (xy 46 15) (xy 46 18) (xy 41 18))))
    )");
    const Snap move(d, 0, Action::Move, 0);
    const auto check = [&](double x, double y, const std::string& id, double expected) {
        const auto p = move.preview({x - 1000, y - 2000, 0, Side::Front});
        REQUIRE(p);
        REQUIRE(p->copper);
        CHECK(p->copper->peer_id == id);
        CHECK(p->copper->actual_um == Approx(expected));
        CHECK(std::holds_alternative<kr::KiCadArc>(p->copper->peer_edge) == (id == "r"));
    };
    check(15000, 14000, "t", 400);
    check(21000, 13500, "v", 500);
    check(33000, 12000, "r", 300);
    check(43000, 14000, "f", 500);
}

TEST_CASE("The snap cannot override a contact, a keepout or the board edge", "[pad_align_snap]") {
    auto d = design();
    Snap::Pose cursor{29010, 10000, 0, Side::Front};
    SECTION("The move breaks a track contact") {
        d = design(R"((segment (start 11 12) (end 11 14) (width 0.2) (layer "F.Cu") (net "SIG")))");
    }
    SECTION("The area does not permit pads") {
        d = design(R"((zone (layer "F.Cu") (keepout (pads not_allowed))
            (polygon (pts (xy 29 11) (xy 31 11) (xy 31 13) (xy 29 13)))))");
    }
    SECTION("The pad crosses the edge") { cursor.y_um = 37900; }
    const auto p = Snap(d, 0, Action::Move, 50).preview(cursor);
    REQUIRE(p);
    REQUIRE(p->guide);
    CHECK_FALSE(p->accepted_board);
    CHECK_FALSE(p->copper_ok);
}

TEST_CASE("Pad IDs must identify one pad on the board", "[pad_align_snap]") {
    auto d = design();
    const Snap::Pose cursor{29030, 11500, 0, Side::Front};
    d.board.replace(d.board.find("(uuid b)"), 8, "(uuid a)");
    CHECK_FALSE(Snap(d, 0, Action::Move, 50).preview(cursor));
    d.board.erase(d.board.find("(uuid a)"), 8);
    d.board.erase(d.board.find("(uuid a)"), 8);
    const auto p = Snap(d, 0, Action::Move, 50).preview(cursor);
    REQUIRE(p);
    REQUIRE(p->guide);
    CHECK(p->guide->active_id == "left/1@1000000,2000000");
    CHECK(p->guide->peer_id == "right/2@-2000000,-1000000");
    CHECK(p->part.x_um == 29000);
}

TEST_CASE("Invalid inputs cannot give a drop", "[pad_align_snap]") {
    const auto d = design();
    CHECK_THROWS_AS(Snap(d, 0, Action::Move, -1), std::invalid_argument);
    const Snap move(d, 0, Action::Move, 0);
    CHECK_FALSE(move.preview({std::numeric_limits<double>::infinity(), 0, 0, Side::Front}));
    const auto locked = design(R"((group "fixed" (uuid group) (locked yes) (members "left")))");
    CHECK_FALSE(Snap(locked, 0, Action::Move, 10).preview({11000, 12000, 0, Side::Front}));
}

}  // namespace
