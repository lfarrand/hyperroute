// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "kr/mirrored_groups.hpp"
#include "kr/place_route_loop.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;

PlacerPart part(std::string ref, double x, double y, double angle) {
    PlacerPart p;
    p.ref = ref;
    p.footprint = "D_0603";
    p.pos_um = {x, y};
    p.angle_deg = angle;
    p.local_courtyard_um = {-800, -400, 800, 400};
    p.pins = {{"K", ref + "_OUT", {-500, 0}}, {"A", "GND", {500, 0}}};
    return p;
}

PlacerBoard filter() {
    PlacerBoard b;
    b.outline_um = {{0, 0}, {30000, 0}, {30000, 30000}, {0, 30000}};
    b.parts = {part("D1", 5000, 5000, 0), part("D2", 19000, 5000, 180)};
    std::reverse(b.parts.back().pins.begin(), b.parts.back().pins.end());
    return b;
}

const MirroredGroup pair_x{{12000, {}, 0}, {"D1", "D2"}, MirrorApproval::Declared};
const MirrorMove step{{1000, 2000}, 1};

auto poses(const PlacerBoard& b) {
    std::vector<std::tuple<std::string, double, double, double, PlacerSide>> result;
    for (const auto& p : b.parts)
        result.emplace_back(p.ref, p.pos_um.x, p.pos_um.y, p.angle_deg, p.side);
    return result;
}

TEST_CASE("A two-channel filter needs approval before a move", "[item550]") {
    auto b = filter();
    b.parts.push_back(part("R1", 5000, 13000, 0));
    b.parts.push_back(part("R2", 19000, 13000, 180));
    for (auto i : {2, 3}) b.parts[i].footprint = "R_0603";
    auto found = propose_mirrored_groups(b, pair_x.axes);
    REQUIRE(found.groups.size() == 2);
    auto& group = found.groups.front();
    REQUIRE(group.members == pair_x.members);
    CHECK(found.groups.back().members == std::vector<std::string>{"R1", "R2"});
    CHECK(group.approval == MirrorApproval::Proposed);
    const auto before = poses(b);
    CHECK(legalize_mirrored_group(b, group, {step}).block == MirrorBlock::Unapproved);
    CHECK(poses(b) == before);
    group.approval = MirrorApproval::Approved;
    REQUIRE(legalize_mirrored_group(b, group, {step}).ok());
    CHECK(b.parts[0].pos_um.x == 6000);
    CHECK(b.parts[1].pos_um.x == 18000);
    for (const auto i : {0, 1}) {
        CHECK(b.parts[i].pos_um.y == 7000);
        CHECK(b.parts[i].angle_deg == 90);
        const auto& cathode = b.parts[i].pins[i];
        CHECK(cathode.name == "K");
        CHECK(cathode.net_name == b.parts[i].ref + "_OUT");
        CHECK(placer_part_pin_world(b.parts[i], cathode).y == 6500);
    }
    CHECK(poses(b)[2] == before[2]);
    CHECK(poses(b)[3] == before[3]);
    CHECK(check_mirrored_group(b, group).ok());
}

TEST_CASE("Four channels must agree across both offset axes", "[item550]") {
    auto b = filter();
    b.parts.push_back(part("D3", 5000, 15000, 0));
    b.parts.push_back(part("D4", 19000, 15000, 180));
    const MirrorAxes axes{12000, 10000, 5};
    auto found = propose_mirrored_groups(b, axes);
    REQUIRE(found.groups.size() == 1);
    auto g = found.groups.front();
    CHECK(g.members == std::vector<std::string>{"D1", "D2", "D3", "D4"});
    g.approval = MirrorApproval::Approved;
    REQUIRE(legalize_mirrored_group(b, g, {step}).ok());
    CHECK(b.parts[2].angle_deg == 270);
    CHECK(b.parts[3].angle_deg == 270);
    CHECK(b.parts[3].pos_um.x == 18000);
    CHECK(b.parts[3].pos_um.y == 13000);
    CHECK(check_mirrored_group(b, g).max_error_um == 0);
    b.parts[1].pos_um.y += 5;
    CHECK(check_mirrored_group(b, g).ok());
    b.parts[3].pos_um.y += 5;
    const auto before = poses(b);
    const auto report = legalize_mirrored_group(b, g, {step});
    CHECK(report.block == MirrorBlock::Tolerance);
    CHECK(report.max_error_um == 10);
    CHECK(report.member == "D4");
    CHECK(report.object == "D2");
    CHECK(poses(b) == before);
    CHECK(propose_mirrored_groups(b, axes).groups.empty());
}

TEST_CASE("A single Y reflection works on the back of the board", "[item550]") {
    auto b = filter();
    b.parts[1] = part("D2", 5000, 15000, 0);
    for (auto& p : b.parts) p.side = PlacerSide::Back;
    const MirrorAxes axes{{}, 10000, 0};
    REQUIRE(propose_mirrored_groups(b, axes).groups.size() == 1);
    const MirroredGroup group{axes, pair_x.members, MirrorApproval::Declared};
    REQUIRE(legalize_mirrored_group(b, group, {step}).ok());
    CHECK(b.parts[1].pos_um.y == 13000);
    CHECK(b.parts[1].angle_deg == 270);
    CHECK(b.parts[1].side == PlacerSide::Back);
}

TEST_CASE("Invalid declarations and ambiguous matches cannot select parts", "[item550]") {
    auto b = filter();
    auto g = pair_x;
    SECTION("Two candidates at the same position") {
        b.parts.push_back(part("D3", 19000, 5000, 180));
        const auto found = propose_mirrored_groups(b, g.axes);
        CHECK(found.groups.empty());
        CHECK(found.ambiguous == std::vector<std::string>{"D1"});
        std::reverse(b.parts.begin(), b.parts.end());
        CHECK(propose_mirrored_groups(b, g.axes).groups.empty());
    }
    SECTION("Invalid input") {
        CHECK_THROWS_AS(propose_mirrored_groups(b, {}), std::invalid_argument);
        CHECK_THROWS_AS(propose_mirrored_groups(b, {0, {}, -1}), std::invalid_argument);
        CHECK(legalize_mirrored_group(b, g, {}).block == MirrorBlock::Invalid);
        g.members = {"D1", "D1"};
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::Invalid);
        g.members = {"D1", "X"};
        CHECK(check_mirrored_group(b, g).object == "X");
        b.parts[1].ref = "D1";
        CHECK_THROWS_AS(propose_mirrored_groups(b, g.axes), std::invalid_argument);
    }
    SECTION("Check the footprint, the side and both roles") {
        auto& p = b.parts[1];
        p.footprint = "D_0402";
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::Footprint);
        p.footprint = b.parts.front().footprint;
        p.side = PlacerSide::Back;
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::Side);
        p.side = PlacerSide::Front;
        g.axes.tolerance_um = 2000;
        p.angle_deg = 0;
        auto report = legalize_mirrored_group(b, g, {step});
        CHECK(report.block == MirrorBlock::Orientation);
        CHECK(report.max_error_um == 1000);
        p.angle_deg = 180;
        std::swap(p.pins[0].net_name, p.pins[1].net_name);
        CHECK(propose_mirrored_groups(b, g.axes).groups.empty());
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::PadRole);
        std::swap(p.pins[0].net_name, p.pins[1].net_name);
        const auto signal = p.pins[1].net_name;
        p.pins[1].net_name = "GND";
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::PadRole);
        p.pins[1].net_name = signal;
        std::swap(p.pins[0].name, p.pins[1].name);
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::PadRole);
        p.pins[0].name = p.pins[1].name;
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::PadRole);
        p.pins.pop_back();
        CHECK(check_mirrored_group(b, g).block == MirrorBlock::PadRole);
        CHECK(propose_mirrored_groups(b, g.axes).groups.empty());
    }
}

TEST_CASE("A failed move identifies the blocker and changes no pose", "[item550]") {
    auto b = filter();
    MirrorRules rules;
    MirrorBlock block = MirrorBlock::Obstacle;
    std::string object = "C1";
    SECTION("Locked second member") {
        b.parts[1].locked = true;
        block = MirrorBlock::Locked;
        object = "D2";
    }
    SECTION("Rotation limit") {
        b.parts[1].allowed_rotations_deg = {0, 180};
        block = MirrorBlock::Orientation;
        object = "D2";
    }
    SECTION("A board keepout on one side") {
        b.keepouts.push_back(PlacerKeepout::from_box("slot", {17000, 6600, 18500, 8000},
                             PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Front));
        block = MirrorBlock::Keepout;
        object = "slot";
    }
    SECTION("A height zone on one side") {
        rules.sides.zones.push_back({"lid", PlacerSide::Front, {17000, 6600, 18500, 8000}, 800});
        rules.sides.heights_um["D2"] = 801;
        block = MirrorBlock::Height;
        object = "lid";
    }
    SECTION("A side group has a fixed side") {
        rules.sides.fixed.push_back({"rear", "D2", PlacerSide::Back});
        block = MirrorBlock::Side;
        object = "rear";
    }
    SECTION("A side group must stay under an IC") {
        b.parts.push_back(part("IC1", 19000, 5000, 0));
        b.parts.back().side = PlacerSide::Back;
        rules.sides.relations.push_back({"bypass", "D2", "IC1", SideRelationKind::UnderIc});
        block = MirrorBlock::Side;
        object = "bypass";
    }
    SECTION("An external pin limits the distance") {
        b.parts.push_back(part("U1", 22000, 5000, 0));
        rules.distances.push_back({"D2 to U1", "D2", "K", "U1", "K", 2000});
        block = MirrorBlock::PinDistance;
        object = "D2 to U1";
    }
    SECTION("Another part blocks the move") {
        b.parts.push_back(part("C1", 18000, 7000, 0));
    }
    SECTION("The courtyard gap is too small") {
        b.parts.push_back(part("C1", 19400, 7000, 0));
    }
    const auto before = poses(b);
    const auto result = legalize_mirrored_group(b, pair_x, {step}, rules);
    CHECK(result.block == block);
    CHECK(result.member == "D2");
    CHECK(result.object == object);
    CHECK(poses(b) == before);
}

TEST_CASE("The legalizer starts each trial from the same poses", "[item550]") {
    auto b = filter();
    MirrorRules rules;
    const Box zone{17000, 6500, 19000, 7500};
    rules.sides.zones = {{"front", PlacerSide::Front, zone, {}},
                         {"back", PlacerSide::Back, {0, 0, 30000, 30000}, {}},
                         {"lid", PlacerSide::Front, {17000, 9000, 19000, 11000}, 800}};
    rules.sides.heights_um["D2"] = 800;
    rules.sides.relations.push_back({"face", "D1", "D2", SideRelationKind::Same});
    rules.distances.push_back({"limit", "D1", "K", "D2", "K", 12000});
    auto report = legalize_mirrored_group(b, pair_x, {step}, rules);
    CHECK(report.block == MirrorBlock::Keepout);
    CHECK(report.object == "front");
    auto bad = rules;
    bad.sides.zones.front().rect_um = {};
    CHECK(legalize_mirrored_group(b, pair_x, {step}, bad).block == MirrorBlock::Invalid);
    bad = rules;
    bad.sides.relations.front().target = "unknown";
    CHECK(legalize_mirrored_group(b, pair_x, {step}, bad).block == MirrorBlock::Invalid);
    const MirrorMove collide{{7000, 0}, 0};
    CHECK(legalize_mirrored_group(b, pair_x, {collide}).block == MirrorBlock::Obstacle);
    const MirrorMove invalid{{std::numeric_limits<double>::infinity(), 0}, 0};
    CHECK(legalize_mirrored_group(b, pair_x, {invalid}).block == MirrorBlock::Invalid);
    REQUIRE(legalize_mirrored_group(b, pair_x, {step, collide, {{1000, 5000}, 1}}, rules).ok());
    CHECK(b.parts[0].pos_um.x == 6000);
    CHECK(b.parts[1].pos_um.y == 10000);
    CHECK(b.parts[1].angle_deg == 90);
}

TEST_CASE("Detection gives the same 200 pairs in either input order", "[item550]") {
    auto b = filter();
    b.parts.clear();
    b.outline_um = {{0, 0}, {30000, 0}, {30000, 610000}, {0, 610000}};
    for (int i = 0; i < 200; ++i) {
        const double y = 5000 + 3000 * i;
        b.parts.push_back(part("A" + std::to_string(i), 5000, y, 0));
        b.parts.push_back(part("B" + std::to_string(i), 19000, y, 180));
    }
    auto found = propose_mirrored_groups(b, pair_x.axes);
    REQUIRE(found.groups.size() == 200);
    std::reverse(b.parts.begin(), b.parts.end());
    const auto other = propose_mirrored_groups(b, pair_x.axes);
    REQUIRE(other.groups.size() == found.groups.size());
    for (std::size_t i = 0; i < found.groups.size(); ++i)
        CHECK(found.groups[i].members == other.groups[i].members);
    auto& g = found.groups.front();
    g.approval = MirrorApproval::Approved;
    REQUIRE(legalize_mirrored_group(b, g, {{{1000, 0}, 1}}).ok());
    for (const auto& group : other.groups) CHECK(check_mirrored_group(b, group).ok());
}

TEST_CASE("Save and reload the two channels after a reflected turn", "[item550]") {
    std::ostringstream text;
    text << R"((kicad_pcb (version 20241229) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (31 "F.CrtYd" user) (25 "Edge.Cuts" user))
      (gr_rect (start 0 0) (end 30 30) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
      (net 1 "IN") (net 2 "GND")
    )";
    for (int i : {1, 2}) {
        text << " (footprint \"D_0603\" (layer \"F.Cu\") (at " << (i == 1 ? "5 10 0" : "19 10 180") << ")"
             << " (property \"Reference\" \"D" << i << "\" (at 0 0) (layer \"F.SilkS\"))"
             << R"(
             (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (stroke (width 0.05) (type solid))
                 (fill no) (layer "F.CrtYd"))
             (pad "K" smd rect (at -0.5 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "IN"))
             (pad "A" smd rect (at 0.5 0) (size 0.4 0.4) (layers "F.Cu") (net 2 "GND")))
             )";
    }
    text << ")";
    const auto load = [](const std::string& data) {
        const auto pcb = read_kicad_pcb(data);
        return build_placer_board_from_placement(extract_placement_board(pcb), pcb);
    };
    auto b = load(text.str());
    REQUIRE(legalize_mirrored_group(b, pair_x, {step}).ok());
    std::vector<PlacementMove> moves;
    for (const auto& p : b.parts)
        moves.push_back({p.ref, p.uuid, p.pos_um.x, -p.pos_um.y, p.angle_deg, PlacementSide::Front});
    const auto saved = apply_placement_moves_to_pcb_text(text.str(), moves);
    REQUIRE(saved.ok);
    REQUIRE(saved.applied_moves == 2);
    const auto restored = load(saved.pcb_text);
    REQUIRE(poses(restored) == poses(b));
    CHECK(check_mirrored_group(restored, pair_x).ok());
    CHECK(verify_placement_legality(restored).ok);

    const auto route = [&](const std::string& data) {
        const auto pcb = read_kicad_pcb(data);
        const auto board = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb));
        const RouterOptions options;
        const auto result = route_board(board, options);
        REQUIRE(verify_routes(board, result, options).empty());
        REQUIRE(result.connections == 2);
        REQUIRE(result.connections_routed == 2);
        double length = 0;
        std::size_t vias = 0;
        for (std::size_t i = 0; i < result.nets.size(); ++i) {
            const auto& net = result.nets[i];
            if (!net.connections) continue;
            REQUIRE(krtest::copper_connected(board, result, static_cast<int>(i)));
            REQUIRE(net.arcs.empty());
            vias += net.vias.size();
            for (const auto& wire : net.wires)
                for (std::size_t j = 1; j < wire.pts.size(); ++j)
                    length += norm(wire.pts[j] - wire.pts[j - 1]);
        }
        const auto routed = write_placed_routed_kicad_pcb(pcb, {}, board, result);
        REQUIRE_FALSE(routed.empty());
        const auto again = load(routed);
        CHECK(poses(again) == poses(load(data)));
        CHECK(check_mirrored_group(again, pair_x).ok());
        return std::pair{length, vias};
    };
    const auto [old_length, old_vias] = route(text.str());
    const auto [new_length, new_vias] = route(saved.pcb_text);
    CHECK(new_length < old_length);
    CHECK(new_vias <= old_vias);
}

}  // namespace
