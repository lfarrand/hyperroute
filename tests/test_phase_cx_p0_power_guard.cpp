// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/bus_router.hpp"
#include "kr/native_board_model.hpp"
#include "kr/power_layer_route_guard.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;
using Kind = PowerLayerFinding::Kind;

std::string fixture(bool six, bool via) {
    std::string text = R"((kicad_pcb (layers (0 F.Cu signal) (2 B.Cu signal)
        (4 In1.Cu power "Plane A") (6 In2.Cu power))";
    if (six) text += " (8 In3.Cu signal) (10 In4.Cu signal)";
    text += R"() (net 1 DATA) (gr_rect (start 0 0) (end 30 20) (layer Edge.Cuts)))";
    for (const std::string side : {"F", "B"}) {
        const bool front = side == "F";
        text += "(footprint Header (layer " + side + ".Cu) (at " + (front ? "5" : "25") +
                " 10) (property Reference " + (front ? "J1" : "J2") + ") (pad 1 ";
        text += via ? "smd rect (at 0 0) (size 1.5 1.5) (layers " + side + ".Cu)"
                    : "thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.8) (layers *.Cu)";
        text += " (net 1)))";
    }
    for (const std::string layer : {"F", "B", "In3", "In4"}) {
        if (!six && layer.starts_with("In")) continue;
        text += "(zone (layer " + layer + R"(.Cu) (keepout (tracks not_allowed) (vias not_allowed))
            (polygon (pts (xy 14 0) (xy 16 0) (xy 16 16) (xy 14 16)))))";
    }
    return text + ")";
}

TEST_CASE("Guarded native detours preserve connectivity and allow plated crossings", "[power_guard]") {
    for (bool six : {false, true}) {
        for (bool via : {false, true}) {
            const auto model = make_native_board_for_routing(read_kicad_input(fixture(six, via), "test.kicad_pcb"));
            const auto& b = model.board;
            const PowerLayerRouteGuard guard(b, model.pcb);
            const int n = b.net_index("DATA");
            REQUIRE(guard.allowed(n) == (six ? 57 : 9));
            for (bool wide : {false, true}) {
                CAPTURE(six, via, wide);
                auto opt = guard.filtered(model.options());
                opt.wide_batch = wide;
                opt.threads = 1;
                opt.conflict_repair = opt.parallel_endgame = opt.escape_planner = true;
                const auto r = route_board(b, opt);
                REQUIRE(r.connections_routed == 1);
                CHECK(verify_routes(b, r, opt).empty());
                CHECK(krtest::copper_connected(b, r, n, true));
                CHECK(r.nets.at(n).vias.size() == (via ? 1 : 0));
                const auto bytes = write_routed_kicad_pcb(b, r, model.pcb, true);
                opt.threads = 4;
                CHECK(write_routed_kicad_pcb(b, route_board(b, opt), model.pcb, true) == bytes);
                const auto output = read_kicad_pcb(bytes);
                CHECK(guard.audit_export(AutomaticStage::WideBatch, output).empty());
                CHECK(guard.audit(wide ? AutomaticStage::WideBatch : AutomaticStage::Negotiation, r, output).empty());
                REQUIRE_FALSE(output.segments.empty());
                for (const auto& s : output.segments)
                    CHECK(output.find_layer(s.layer)->kind != KiCadLayerKind::Power);
            }
        }
    }
}

TEST_CASE("Four concurrent fine-pitch escapes export the same bytes as one worker", "[power_guard]") {
    for (bool six : {false, true}) {
        std::string text = R"((kicad_pcb (layers (0 F.Cu signal) (4 In1.Cu power) (6 In2.Cu power))";
        if (six) text += " (8 In3.Cu signal) (10 In4.Cu signal)";
        text += R"( (2 B.Cu signal)) (gr_rect (start 0 0) (end 30 20) (layer Edge.Cuts))
            (footprint QFP (layer F.Cu) (at 7 10) (property Reference U1))";
        for (int side = 0; side < 4; ++side) {
            for (int k = 0; k < 12; ++k) {
                const auto along = std::to_string((k - 5.5) * 0.5);
                const std::string edge = side % 2 ? "-4" : "4";
                text += "(pad " + std::to_string(side * 12 + k + 1) + " smd rect (at ";
                text += side < 2 ? edge + " " + along + ") (size 1.2 0.3)" : along + " " + edge + ") (size 0.3 1.2)";
                text += " (layers F.Cu)";
                if (side == 0 && k >= 4 && k < 8) text += " (net D" + std::to_string(k) + ")";
                text += ")";
            }
        }
        text += ")";
        for (int k = 4; k < 8; ++k) {
            text += "(footprint H (layer B.Cu) (at 25 " + std::to_string(4 * (k - 3)) + ") (property Reference J" +
                    std::to_string(k) + ") (pad 1 smd rect (at 0 0) (size 1.5 1.5) (layers B.Cu) (net D" +
                    std::to_string(k) + ")))";
        }
        const auto model = make_native_board_for_routing(read_kicad_input(text + ")", "escape.kicad_pcb"));
        const PowerLayerRouteGuard guard(model.board, model.pcb);
        auto opt = guard.filtered(model.options());
        opt.max_iterations = 1;
        opt.escape_planner = opt.parallel_endgame = opt.conflict_repair = opt.wide_batch = true;
        std::string reference;
        for (int threads : {1, 4}) {
            CAPTURE(six, threads);
            opt.threads = threads;
            const auto result = route_board(model.board, opt);
            REQUIRE(result.connections_routed == 4);
            CHECK(result.workers == threads);
            CHECK(verify_routes(model.board, result, opt).empty());
            const auto bytes = write_routed_kicad_pcb(model.board, result, model.pcb, true);
            const auto output = read_kicad_pcb(bytes);
            CHECK(guard.audit(AutomaticStage::Escape, result, output).empty());
            CHECK(guard.audit_export(AutomaticStage::WideBatch, output).empty());
            if (threads == 1) reference = bytes;
            else CHECK(bytes == reference);
        }
    }
}

TEST_CASE("Exact grants never widen a rule or classify a similarly named signal as a rail", "[power_guard]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (layers (0 F.Cu mixed) (4 In1.Cu power)
        (6 In2.Cu power) (2 B.Cu jumper))))");
    Board b;
    for (const auto& name : pcb.copper_layer_names()) b.layers.push_back({name});
    for (const auto* name : {"GND", "VDD", "GND_SENSE", "DATA", "DATA0"}) b.nets.emplace_back().name = name;
    PowerLayerPermissions p;
    p.power_and_ground = {"GND", "VDD"};
    p.per_net["DATA"] = {"In1.Cu"};
    p.plan["DATA0"] = {"In2.Cu"};
    const PowerLayerRouteGuard g(b, pcb, p);
    std::vector<std::uint64_t> masks{15, 1, 6, 15, 15};
    g.restrict_layers(masks);
    CHECK(masks == std::vector<std::uint64_t>{15, 1, 0, 11, 13});
    CHECK(g.allowed(2) == 9);
    CHECK(g.filtered({}).net_layer_restrictions.size() == 3);
    masks.pop_back();
    CHECK_THROWS(g.restrict_layers(masks));
    RouteResult r;
    CHECK_THROWS(g.audit(AutomaticStage::Escape, r, pcb));
    r.nets.resize(5);
    r.nets[0].wires.emplace_back().layer = 1;
    r.nets[3].wires.emplace_back().layer = 1;
    r.nets[3].arcs.emplace_back().layer = 2;
    r.nets[4].wires.emplace_back().layer = 1;
    r.nets[4].wires.emplace_back().layer = -1;
    r.nets[4].wires.emplace_back().layer = 64;
    for (auto stage : {AutomaticStage::Negotiation, AutomaticStage::Endgame, AutomaticStage::Repair,
                       AutomaticStage::Escape, AutomaticStage::WideBatch}) {
        const auto issues = g.audit(stage, r, pcb);
        REQUIRE(issues.size() == 4);
        CHECK(issues[0].kind == Kind::Arc);
        CHECK(issues[0].stage == stage);
        CHECK(issues[1].kind == Kind::Wire);
        CHECK(issues[1].net == 4);
        CHECK(issues[1].layer == 1);
    }
    auto exported = pcb;
    auto& line = exported.segments.emplace_back();
    line.layer = "In1.Cu";
    line.net_name = "DATA";
    auto& arc = exported.arcs.emplace_back();
    arc.layer = "In2.Cu";
    arc.net_name = "GND";
    const auto inspect = [&] { return g.audit_export(AutomaticStage::Endgame, exported); };
    CHECK(inspect().empty());
    line.net_name = "DATA0";
    arc.net_name = "UNKNOWN";
    const auto found = inspect();
    REQUIRE(found.size() == 2);
    CHECK(found[0].net == 4);
    CHECK(found[1].net == std::string::npos);
    CHECK(found[1].kind == Kind::Arc);
    line.layer = "Missing.Cu";
    CHECK_THROWS(inspect());
    exported.layers[1].kind = KiCadLayerKind::Signal;
    CHECK_THROWS(inspect());
    auto folded = b;
    folded.nets.emplace_back().name = "data";
    const PowerLayerRouteGuard exact(folded, pcb, p);
    CHECK(exact.allowed(5) == 9);
    CHECK_THROWS(exact.filtered({}));
    p.plan["DATA"] = {"B.Cu"};
    CHECK_THROWS(PowerLayerRouteGuard(b, pcb, p));
    auto alias = b;
    alias.layers[0].name = "Other";
    CHECK_THROWS(PowerLayerRouteGuard(alias, pcb));
    auto aliased = pcb;
    aliased.layers[0].user_name = "inner";
    alias.layers[0].name = "inner";
    CHECK_THROWS(PowerLayerRouteGuard(alias, aliased).filtered({}));
    b.nets[2].name = "S*";
    CHECK_THROWS(PowerLayerRouteGuard(b, pcb).filtered({}));
    b.nets[2].name = "DATA";
    CHECK_THROWS(PowerLayerRouteGuard(b, pcb));
    b.layers.pop_back();
    CHECK_THROWS(PowerLayerRouteGuard(b, pcb));
    Board unknown;
    unknown.layers.push_back({"F.Cu"});
    CHECK_THROWS(PowerLayerRouteGuard(unknown, read_kicad_pcb("(kicad_pcb (layers (0 F.Cu mystery)))")));
}

TEST_CASE("The highest layer bit is defined and oversized stacks fail closed", "[power_guard]") {
    Board b;
    b.nets.emplace_back().name = "DATA";
    KiCadPcb pcb;
    CHECK_THROWS(PowerLayerRouteGuard(b, pcb));
    for (int i = 0; i < 65; ++i) {
        auto& layer = pcb.layers.emplace_back();
        layer.is_copper = true;
        layer.canonical_name = "L" + std::to_string(i) + ".Cu";
        layer.copper_order = i;
        layer.kind = i == 63 ? KiCadLayerKind::Power : KiCadLayerKind::Signal;
        b.layers.push_back({layer.canonical_name});
        if (i == 63) CHECK(PowerLayerRouteGuard(b, pcb).allowed(0) == (std::uint64_t{1} << 63) - 1);
    }
    CHECK_THROWS(PowerLayerRouteGuard(b, pcb));
}

TEST_CASE("Foreign refilled copper must clear the full via land and zone clearance", "[power_guard]") {
    auto m = make_native_board_for_routing(read_kicad_input(fixture(false, true), "test.kicad_pcb"));
    auto& rail = m.board.nets.emplace_back();
    rail.name = "GND";
    rail.clearance = 500;
    const auto& b = m.board;
    const PowerLayerRouteGuard g(b, m.pcb);
    RouteResult r;
    r.nets.resize(b.nets.size());
    auto& via = r.nets.at(b.net_index("DATA")).vias.emplace_back();
    via.padstack = 0;
    via.pos = {5000, -5000};
    auto& z = m.pcb.zones.emplace_back();
    z.net_name = "GND";
    z.layers = {"In1.Cu"};
    z.outline_um = {{0,0}, {10000,0}, {10000,10000}, {0,10000}};
    z.clearance_um = 400;
    const auto audit = [&] { return g.audit(AutomaticStage::Repair, r, m.pcb); };
    CHECK(audit().at(0).kind == Kind::MissingFill);
    auto& fill = z.filled_polygons.emplace_back();
    fill.layer = "In1.Cu";
    fill.pts_um = z.outline_um;
    CHECK(audit().at(0).kind == Kind::Antipad);
    const double x = via.pos.x + b.vias[0].diameter / 2 + z.clearance_um;
    fill.pts_um[0].x = fill.pts_um[3].x = x;
    CHECK(audit().at(0).kind == Kind::Antipad);
    z.net_name = "other";
    CHECK(audit().empty());
    fill.pts_um[0].x = fill.pts_um[3].x = x - 1;
    CHECK(audit().at(0).kind == Kind::Antipad);
    z.net_name = "DATA";
    CHECK(audit().empty());
    via.pos.x = std::numeric_limits<double>::infinity();
    CHECK_THROWS(audit());
}
}  // namespace
