// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/copper_connected.hpp"
#include "kr/design_block.hpp"
#include "kr/native_board_model.hpp"
#include "kr/schematic_writer.hpp"

#include <stdexcept>

namespace {
kr::NativeBoardModel channels() {
    return kr::make_native_board_for_routing(kr::read_kicad_input(R"(
      (kicad_pcb (version 20260206) (layers (0 F.Cu signal) (2 B.Cu signal))
        (gr_rect (start 0 0) (end 40 40) (layer Edge.Cuts))
        (footprint R (layer F.Cu) (at 4 8) (property Reference R1) (property Value 1k)
          (path "/ch1/a")
          (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu) (net "/ch1/sig"))
          (pad 2 smd rect (at 6 0) (size 1 1) (layers F.Cu) (net "/ch1/sig")))
        (footprint R (layer F.Cu) (at 20 20 90) (property Reference R2) (property Value 1k)
          (path "/ch2/a")
          (pad 1 smd rect (at 0 0 90) (size 1 1) (layers F.Cu) (net "/ch2/sig"))
          (pad 2 smd rect (at 6 0 90) (size 1 1) (layers F.Cu) (net "/ch2/sig")))
        (segment (start 4 8) (end 10 8) (width 0.2) (layer F.Cu) (net "/ch1/sig"))
        (arc (start 20 20) (mid 21 17) (end 20 14) (width 0.2) (layer F.Cu) (net "/ch2/sig")))
    )", "channels.kicad_pcb"));
}

TEST_CASE("Linked channel parity checks paths, variants and routed copper", "[design_block][golden]") {
    auto model = channels();
    kr::ExtractedSchematicNetlist sch;
    for (const std::string n : {"1", "2"}) {
        auto& part = sch.components.emplace_back();
        part.reference = "R" + n;
        part.value = "1k";
        part.footprint = "R";
        part.path = "/ch" + n + "/a";
        part.pins = {{"1", "", "", "sig"}, {"2", "", "", "sig"}};
        REQUIRE_NOTHROW(kr::check_design_block(sch, model, "/ch" + n));
    }
    auto& part = sch.components.front();
    auto& fp = model.pcb.footprints.front();
    CHECK_THROWS_AS(kr::check_design_block(sch, model, "/ch"), std::invalid_argument);
    SECTION("Wrong path") { part.path = "/ch1/b"; }
    SECTION("Ambiguous path") { model.pcb.footprints.push_back(fp); }
    SECTION("Wrong value") { part.value = "2k"; }
    SECTION("Missing pad") { fp.pads.pop_back(); }
    SECTION("Duplicate pad") { fp.pads.push_back(fp.pads.front()); }
    SECTION("Extra pad") { part.pins.pop_back(); }
    SECTION("Merged nets") { part.pins[0].net_name = "other"; }
    SECTION("Split net") { fp.pads[0].net_name = "/ch2/sig"; }
    SECTION("Pad beyond the outline") {
        auto& pad = model.board.pads.front();
        pad.copper.clear();
        pad.pos = {-1, 0};
    }
    SECTION("Zone beyond the outline") {
        auto& zone = model.pcb.zones.emplace_back();
        zone.net_name = "/ch1/sig";
        zone.outline_um = {{100, 100}, {-100, 100}, {50, 50}};
    }
    SECTION("Open track") { model.board.fixed_wires.erase(model.board.fixed_wires.begin()); }
    CHECK_THROWS_AS(kr::check_design_block(sch, model, "/ch1"), std::invalid_argument);
    CHECK_NOTHROW(kr::check_design_block(sch, model, "/ch2"));
}

TEST_CASE("Channel copper connects across two arcs and two layer changes", "[design_block]") {
    auto model = channels();
    auto& board = model.board;
    const int net = board.net_index("/ch1/sig");
    // A plated pad joins both faces. Its back land must not join the far arc.
    auto& first = board.pads.at(board.nets.at(net).pads.front());
    first.copper.push_back({1, kr::Shape::circle(first.pos, 500)});
    const int stack = static_cast<int>(board.vias.size());
    board.vias.push_back({"through", 600, 300});
    board.fixed_vias.push_back({net, stack, {9000, -8000}});
    kr::RouteResult result;
    result.nets.resize(board.nets.size());
    result.fixed_wire_removed = {1};
    result.fixed_wire_kept_parts.push_back({0, {net, 0, 200, {{9000, -8000}, {10000, -8000}}}});
    auto& channel = result.nets.at(net);
    channel.wires.push_back({0, 200, {{4000, -8000}, {5000, -8000}}});
    channel.vias.push_back({stack, {5000, -8000}});
    channel.arcs.push_back({1, 200, {5000, -8000}, {6000, -8500}, {7000, -8000}});
    channel.arcs.push_back({1, 200, {7000, -8000}, {8000, -7500}, {9000, -8000}});
    CHECK(kr::copper_connected(board, result, net, true));
    result.fixed_via_removed = {1};
    CHECK_FALSE(kr::copper_connected(board, result, net, true));
    channel.vias.push_back({stack, {9000, -8000}});
    CHECK(kr::copper_connected(board, result, net, true));
    channel.arcs.pop_back();
    CHECK_FALSE(kr::copper_connected(board, result, net, true));
}
}  // namespace
