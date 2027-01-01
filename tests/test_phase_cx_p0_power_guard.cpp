// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/bus_router.hpp"
#include "kr/native_board_model.hpp"
#include "kr/power_layer_route_guard.hpp"
#include "kr/routing_plan.hpp"
#include "native_checkpoint.hpp"
#include "native_plan.hpp"
#include "route_checks.hpp"

#include <algorithm>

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
                auto opt = model.options();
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
                const auto parallel = route_board(b, opt);
                CHECK(write_routed_kicad_pcb(b, parallel, model.pcb, true) == bytes);
                CHECK(parallel.notes == r.notes);
                CHECK(parallel.expansions == r.expansions);
                for (const auto* layer : {"Plane A", "In2.Cu"}) {
                    const std::string note = std::string("policy warning: power layer: skip ") + layer + " for 1 net(s)";
                    CAPTURE(layer, r.notes);
                    CHECK(std::count(r.notes.begin(), r.notes.end(), note) == 1);
                }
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
        auto opt = model.options();
        opt.max_iterations = 1;
        opt.escape_planner = opt.parallel_endgame = opt.conflict_repair = opt.wide_batch = true;
        std::string reference;
        for (int threads : {1, 4}) {
            CAPTURE(six, threads);
            opt.threads = threads;
            const auto result = route_board(model.board, opt);
            REQUIRE(result.connections_routed == 4);
            CHECK(result.workers == threads);
            CHECK(std::any_of(result.notes.begin(), result.notes.end(), [](const std::string& note) {
                return note.starts_with("escape planner: 4 of 4");
            }));
            for (int k = 4; k < 8; ++k)
                CHECK(krtest::copper_connected(model.board, result, model.board.net_index("D" + std::to_string(k))));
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

TEST_CASE("Only the plane owner or an exact plan grant can use the short path", "[power_guard]") {
    for (bool six : {false, true}) {
        auto model = make_native_board_for_routing(read_kicad_input(fixture(six, false), "power.kicad_pcb"));
        auto& b = model.board;
        const int n = b.net_index("DATA");
        const auto check = [&](const RouteResult& r, const RouterOptions& opt, int layer) {
            REQUIRE(r.connections_routed == 1);
            CHECK(verify_routes(b, r, opt).empty());
            CHECK(krtest::copper_connected(b, r, n, true));
            REQUIRE_FALSE(r.nets.at(n).wires.empty());
            for (const auto& w : r.nets.at(n).wires) {
                if (layer < 0) CHECK_FALSE(b.layers.at(w.layer).power);
                else CHECK(w.layer == layer);
            }
        };
        auto opt = model.options();
        opt.threads = 1;
        b.fixed_wires.push_back({n, 1, 250, {{5000, -10000}, {25000, -10000}}});
        opt.incremental = 1;
        opt.reroute_nets = {"DATA"};
        check(route_board(b, opt), opt, -1);
        b.fixed_wires.clear();
        opt.reroute_nets.clear();

        const auto parsed = parse_routing_plan_json(R"({"schema_version":1,
            "power_layer_allowlist":["DATA:In2.Cu"],"stages":[{"stage":"route"},{"stage":"verify"}]})");
        REQUIRE(parsed.ok);
        CHECK(parse_routing_plan_json(serialize_routing_plan_json(parsed.plan)).plan == parsed.plan);
        RoutingPlanRunnerOptions runner;
        runner.base_options = opt;
        std::string reference;
        for (int threads : {1, 4}) {
            runner.threads_override = threads;
            const auto report = RoutingPlanRunner(runner).run(b, parsed.plan);
            REQUIRE(report.ok);
            auto permit = opt;
            permit.power_layer_allowlist = {"DATA:In2.Cu"};
            check(report.result, permit, 2);
            CHECK_FALSE(verify_routes(b, report.result, opt).empty());
            const auto bytes = write_routed_kicad_pcb(b, report.result, model.pcb, true);
            if (threads == 1) reference = bytes;
            else CHECK(reference == bytes);
        }
        b.nets.at(n).name = "GND_SENSE";
        opt.power_layer_allowlist = {"gnd_sense:In1.Cu", "GND*:In2.Cu"};
        check(route_board(b, opt), opt, -1);
        b.nets.at(n).name = "GND";
        b.planes.push_back({n, 1, {{1000,-1000}, {29000,-1000}, {29000,-19000}, {1000,-19000}}, {}});
        opt.power_layer_allowlist.clear();
        check(route_board(b, opt), opt, 1);
        opt.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, "GND", {"B.Cu"}});
        check(route_board(b, opt), opt, 3 + 2 * static_cast<int>(six));
    }
}

TEST_CASE("Outer power layer notes follow the stack order", "[power_guard]") {
    auto text = fixture(false, false);
    for (const auto* name : {"F.Cu", "B.Cu"})
        text.replace(text.find(std::string(name) + " signal") + 5, 6, "power");
    auto model = make_native_board_for_routing(read_kicad_input(text, "outer.kicad_pcb"));
    auto& b = model.board;
    const int n = b.net_index("DATA");
    auto opt = model.options();
    opt.threads = 1;
    const auto one = route_board(b, opt);
    REQUIRE(one.connections_routed == 1);
    std::vector<std::string> notes;
    for (const auto& note : one.notes)
        if (note.find("--protect-outer-power-layers") != std::string::npos) notes.push_back(note);
    REQUIRE(notes.size() == 2);
    CHECK(notes[0].find("F.Cu") != std::string::npos);
    CHECK(notes[1].find("B.Cu") != std::string::npos);
    opt.threads = 4;
    const auto four = route_board(b, opt);
    CHECK(four.notes == one.notes);
    CHECK(four.expansions == one.expansions);
    CHECK(write_routed_kicad_pcb(b, four, model.pcb, true) == write_routed_kicad_pcb(b, one, model.pcb, true));
    const PowerLayerRouteGuard guard(b, model.pcb);
    CHECK(guard.allowed(n) == 9);
    CHECK(guard.audit(AutomaticStage::Negotiation, one, model.pcb).empty());
    const auto key = build_native_checkpoint_options_json(opt, {});
    opt.protect_outer_power_layers = true;
    CHECK(build_native_checkpoint_options_json(opt, {}) != key);
    CHECK_THROWS_AS(PowerLayerRouteGuard::check_output(b, opt, one), std::logic_error);
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(make_default_autoroute_plan(), opt), std::invalid_argument);
    const auto parsed = parse_routing_plan_json(R"({"schema_version":1,"protect_outer_power_layers":true,
        "power_layer_allowlist":["DATA:B.Cu"],"stages":[{"stage":"route"},{"stage":"verify"}]})");
    REQUIRE(parsed.ok);
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(parsed.plan), std::invalid_argument);
    CHECK_FALSE(parse_routing_plan_json(R"({"schema_version":1,"protect_outer_power_layers":1,
        "stages":[{"stage":"route"}]})").ok);
    b.fixed_wires.push_back({n, 0, 250, {{5000, -10000}, {25000, -10000}}});
    RoutingPlanRunnerOptions runner;
    runner.base_options = model.options();
    runner.base_options.incremental = 1;
    runner.base_options.reroute_nets = {"DATA"};
    const auto report = RoutingPlanRunner(runner).run(b, parsed.plan);
    REQUIRE(report.ok);
    REQUIRE(report.result.connections_routed == 1);
    REQUIRE_FALSE(report.result.nets.at(n).wires.empty());
    for (const auto& wire : report.result.nets.at(n).wires) CHECK(wire.layer == 3);
    PowerLayerPermissions permissions;
    permissions.protect_outer_power_layers = true;
    permissions.plan["DATA"] = {"B.Cu"};
    const PowerLayerRouteGuard strict(b, model.pcb, permissions);
    CHECK(strict.allowed(n) == 8);
    CHECK(strict.filtered({}).protect_outer_power_layers);
    CHECK(strict.audit(AutomaticStage::Repair, report.result, model.pcb).empty());
    b.planes.push_back({n, 0, {}, {}});
    CHECK((PowerLayerRouteGuard::automatic_masks(b, opt).at(n) & 15) == 1);
}

TEST_CASE("A teardrop does not give the net permission to use a power layer", "[power_guard]") {
    auto text = fixture(false, false);
    text.pop_back();
    text += R"((zone (net 1) (layer In2.Cu) (attr (teardrop (type padvia)))
        (polygon (pts (xy 5 10) (xy 6 9.8) (xy 6 10.2))))))";
    const auto model = make_native_board_for_routing(read_kicad_input(text, "teardrop.kicad_pcb"));
    const auto& b = model.board;
    const auto opt = model.options();
    const auto r = route_board(b, opt);
    REQUIRE(r.connections_routed == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, b.net_index("DATA"), true));
    CHECK(PowerLayerRouteGuard(b, model.pcb).audit(AutomaticStage::Negotiation, r, model.pcb).empty());
}

TEST_CASE("The input stack and the final copper use the same power layer rules", "[power_guard]") {
    auto model = make_native_board_for_routing(read_kicad_input(fixture(false, false), "power.kicad_pcb"));
    auto& b = model.board;
    const int n = b.net_index("DATA");
    b.layers[1] = {"Plane A", false};
    b.layers[2].power = false;
    match_rule_areas(b, model.pcb);
    REQUIRE(b.layers[1].power);
    REQUIRE(b.layers[2].power);
    RouterOptions opt;
    opt.verify = false;
    opt.power_width_fallback = true;
    const auto result = route_board(b, opt);
    CHECK(verify_routes(b, result, opt).empty());
    CHECK(krtest::copper_connected(b, result, n, true));
    auto bad = result;
    auto span = b;
    span.vias.emplace_back().kind = ViaKind::Blind;
    bad.nets.at(n).wires.push_back({2, 250, {{5000, -10000}, {25000, -10000}}});
    CHECK_FALSE(verify_routes(span, bad, opt).empty());
    bad = result;
    bad.nets.at(n).arcs.emplace_back().layer = 2;
    CHECK_THROWS_AS(PowerLayerRouteGuard::check_output(b, opt, bad), std::logic_error);
    b.planes.push_back({n, 2, {}, {}, true});
    CHECK_THROWS_AS(PowerLayerRouteGuard::check_output(b, opt, bad), std::logic_error);
    opt.plane_specs = {"DATA:In2.Cu"};
    CHECK_NOTHROW(PowerLayerRouteGuard::check_output(b, opt, bad));
    bad.nets.at(n).wires.emplace_back().layer = 1;
    CHECK_THROWS_AS(PowerLayerRouteGuard::check_output(b, opt, bad), std::logic_error);
    const auto key = build_native_checkpoint_options_json(opt, {});
    opt.power_layer_allowlist = {"DATA:Plane A"};
    CHECK(build_native_checkpoint_options_json(opt, {}) != key);
    CHECK_NOTHROW(PowerLayerRouteGuard::check_output(b, opt, bad));
    b.layers[1].name = "wrong";
    CHECK_THROWS_AS(match_rule_areas(b, model.pcb), std::invalid_argument);
    b.layers.resize(65);
    CHECK_THROWS_AS(PowerLayerRouteGuard::automatic_masks(b, opt), std::invalid_argument);

    CHECK_FALSE(parse_routing_plan_json(R"({"power_layer_allow":["DATA:In2.Cu"]})").ok);
    auto plan = make_default_autoroute_plan();
    plan.power_layer_allowlist = {"DATA"};
    CHECK_FALSE(validate_routing_plan(plan).empty());
    plan.power_layer_allowlist = {"DATA:In2.Cu"};
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);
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
        if (i == 63) {
            CHECK(PowerLayerRouteGuard(b, pcb).allowed(0) == ~std::uint64_t{0});
            PowerLayerPermissions permissions;
            permissions.protect_outer_power_layers = true;
            CHECK(PowerLayerRouteGuard(b, pcb, permissions).allowed(0) == (std::uint64_t{1} << 63) - 1);
        }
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
