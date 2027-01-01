// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/copper_legalize.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/dual_limit_drc.hpp"
#include "kr/live_process_rules.hpp"
#include "kr/parallel_runs.hpp"
#include "kr/ses_writer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

SiReport parity(LiveProcessChecker& checker, const SiDraft& draft) {
    LiveProcessBoard live;
    live.revision = draft.rules.revision;
    live.outline = Shape::rect(-100, -100, 12500, 8000);
    live.routed = std::make_shared<SiDraft>(draft);
    REQUIRE(checker.begin(live.revision));
    CHECK_FALSE(checker.current());
    auto preview = checker.preview(live);
    REQUIRE(checker.settle(live));
    REQUIRE(checker.current());
    CHECK_FALSE(checker.settle(live));
    DualLimitProject project;
    project.si = draft.rules;
    auto saved = draft.copper;
    std::ranges::reverse(saved.segments);
    std::ranges::reverse(saved.zones);
    auto batch = reconcile_dual_limit_drc(saved, project, {});
    REQUIRE(batch.si);
    CHECK(complete_process_rules(live).si == batch.si);
    CHECK(checker.current()->si == batch.si);
    REQUIRE(preview.si == batch.si);
    const auto json = format_si_json(*batch.si);
    CHECK(format_si_json(*preview.si) == json);
    CHECK(format_dual_limit_drc_json(batch, {}).find(json) != std::string::npos);
    CHECK(json.find("sign-off") == std::string::npos);
    for (const auto& f : batch.si->findings) {
        CHECK(f.classification == "screening");
        CHECK_FALSE(f.id.empty());
    }
    auto electrical = std::move(*batch.si);
    batch.si.reset();
    project.si.reset();
    const auto geometric = reconcile_dual_limit_drc(saved, project, {});
    CHECK(format_dual_limit_drc_json(batch, {}) == format_dual_limit_drc_json(geometric, {}));
    live.routed.reset();
    CHECK(preview.findings == checker.preview(live).findings);
    return electrical;
}

std::string layer(int i, int count) {
    if (!i) return "F.Cu";
    if (i == count - 1) return "B.Cu";
    return "In" + std::to_string(i) + ".Cu";
}

RegionalSidecar fixture(int count = 8, int start = 4000, int width = 0, double dk = 3) {
    StackupModel model;
    model.library.materials["core"] = {0, 0, 4, 0.01, 1e9};
    model.library.materials["film"] = {0, 0, dk, 0.01, 1e9};
    auto build = [&](std::string id, int n, std::string material) {
        auto& region = model.regions[id];
        for (int i = 0; i < n; ++i) {
            auto& f = region.foils.emplace_back();
            f.layer = layer(i, n);
            f.thickness_um = 18;
            f.reference_plane = i % 2;
            if (i + 1 < n) f.below.push_back({material, PlyKind::Core, 200});
        }
    };
    build("island", count, "core");
    build("tail", 2, "film");
    model.regions.at("tail").front = StackupPly{"film", PlyKind::Coverlay, 12};
    std::string geometry = R"({"schema_version":1,"stackup_zones":[)";
    std::string bindings = R"({"schema_version":1,"zones":[)";
    auto add = [&](std::string id, int x1, int x2, bool flex) {
        if (x1) {
            geometry += ',';
            bindings += ',';
        }
        const auto a = std::to_string(x1 * 1000), b = std::to_string(x2 * 1000);
        geometry += flex ? R"({"kind":"flex","dielectric_nm":200000,)" : R"({"kind":"rigid",)";
        geometry += R"("polygon_nm":[[)" + a + ",0],[" + b + ",0],[" + b + ",7000000],[" + a +
                    R"(,7000000]],"copper_layers":[)";
        bindings += R"({"id":")" + id + R"(","stack":)" +
                    (flex ? R"("tail","kind":"flex")" : R"("island","kind":"rigid")") + R"(,"foils":{)";
        const auto n = flex ? 2 : count;
        for (int i = 0; i < n; ++i) {
            if (i) {
                geometry += ',';
                bindings += ',';
            }
            const std::string name = "\"" + layer(i, n) + "\"";
            geometry += name;
            bindings += name + ":" + name;
        }
        geometry += "]}";
        bindings += R"(},"min_width_um":50,"impedance_width_um":)" + std::to_string(flex ? width : 0) +
                    R"(,"via_spans":[["F.Cu","B.Cu"]],"surface_plies":[)";
        if (flex) bindings += R"({"kind":"adhesive","side":"front","material":"A","thickness_um":10},
                                {"kind":"stiffener","side":"back","material":"B","thickness_um":60})";
        bindings += "]}";
    };
    add("left", 0, 4000, false);
    add("middle", start, 8000, true);
    add("right", 8000, 12000, false);
    geometry += R"(],"coverlay_openings":[],"bend_zones":[
        {"polygon_nm":[[5400000,1000000],[6600000,1000000],[6600000,4000000],[5400000,4000000]],
         "axis_nm":[[6000000,1000000],[6000000,4000000]],"min_radius_nm":500000,"angle_deg":90}],
        "stiffeners":[{"side":"back","keepout_nm":50000,
         "polygon_nm":[[5000000,5000000],[7000000,5000000],[7000000,6200000],[5000000,6200000]]}]})";
    return {geometry, model.to_json(), bindings + "]}"};
}

KiCadSegment line(std::string id, Vec2 from, Vec2 to, std::string net = "A", double width = 200) {
    KiCadSegment s;
    s.uuid = id;
    s.start_um = from;
    s.end_um = to;
    s.layer = "F.Cu";
    s.net_name = net;
    s.width_um = width;
    return s;
}

KiCadVia via(Vec2 position, int count = 8) {
    KiCadVia v;
    v.uuid = "v";
    v.net_name = "A";
    v.position_um = position;
    v.size_um = 300;
    v.drill_um = 150;
    v.start_layer = "F.Cu";
    v.end_layer = "B.Cu";
    for (int i = 0; i < count; ++i) v.span_layers.push_back(layer(i, count));
    return v;
}

void fill(KiCadPcb& pcb, std::string name, double left = 0, double right = 12000) {
    auto& z = pcb.zones.emplace_back();
    z.net_name = "GND";
    z.layers.push_back(name);
    auto& f = z.filled_polygons.emplace_back();
    f.layer = name;
    f.net_name = z.net_name;
    f.pts_um = Shape::rect(left, 0, right, 7000).pts;
}

SiDraft coupon() {
    SiDraft d;
    for (int i = 0; i < 8; ++i) {
        auto& l = d.copper.layers.emplace_back();
        l.canonical_name = layer(i, 8);
        l.copper_order = i;
        l.is_copper = true;
    }
    fill(d.copper, "In1.Cu");
    fill(d.copper, "B.Cu");
    d.copper.segments.push_back(line("signal", {500, 2000}, {3500, 2000}));
    d.rules.stack = std::make_shared<RegionalStackMap>(fixture());
    d.rules.paths["A"] = {{500, 2000}, "GND", 70, 30, 70, 0.1, 10};
    d.rules.parallel_gap_um = 150;
    d.rules.max_parallel_um = 1500;
    return d;
}

SiFinding finding(const SiReport& report, std::string code) {
    auto it = std::ranges::find(report.findings, code, &SiFinding::code);
    REQUIRE(it != report.findings.end());
    return *it;
}

bool has(const RegionalCheck& check, std::string code) {
    return std::ranges::find(check.violations, code, &RigidFlexFinding::code) != check.violations.end();
}

Board island_board(int layer_index) {
    krtest::BoardSpec s;
    s.w = 12000;
    s.h = -7000;
    s.layers = 4;
    s.width = 200;
    s.comps = {{"SMD1", "J1", 1500, -2000}, {"SMD1", "J2", 10500, -2000}};
    s.nets = {{"A", {"J1-1", "J2-1"}}};
    auto b = read_dsn(krtest::make_dsn(s));
    for (auto& p : b.pads) p.copper.at(0).layer = layer_index;
    return b;
}

RouterOptions regional_options(const RegionalStackMap& map) {
    RouterOptions opt;
    opt.regional_stacks = &map;
    opt.grid_um = 200;
    opt.threads = 1;
    opt.max_iterations = 2;
    opt.repair_rounds = 0;
    return opt;
}

TEST_CASE("A* leaves an inner foil before the tail and returns on the other island", "[regional]") {
    auto data = fixture(4);
    auto b = island_board(1);
    bool blind = false;
    SECTION("Use a through via on each island") { blind = false; }
    SECTION("Only the blind drill pair is legal on the islands") {
        blind = true;
        auto& json = data.bindings_json;
        constexpr std::string_view span = R"(["F.Cu","B.Cu"])";
        for (auto pos : {json.rfind(span), json.find(span)})
            json.replace(pos, span.size(), R"(["F.Cu","In1.Cu"])");
        b.vias.push_back({"blind", 400, 200, 0, 1, ViaKind::Blind, 0, 1});
    }
    const RegionalStackMap map(data);
    auto opt = regional_options(map);
    opt.allow_partial_vias = blind;
    const auto route = route_board(b, opt);
    CHECK(verify_routes(b, route, opt).empty());
    REQUIRE(route.connections_routed == 1);
    CHECK(krtest::copper_connected(b, route, 0));
    REQUIRE(route.nets[0].vias.size() == 2);
    for (const auto& v : route.nets[0].vias) {
        CHECK(b.vias.at(v.padstack).kind == (blind ? ViaKind::Blind : ViaKind::Through));
        const double radius = b.vias.at(v.padstack).diameter / 2;
        CHECK((v.pos.x + radius < 4000 || v.pos.x - radius > 8000));
    }
    CHECK(std::ranges::find(route.notes, RegionalSidecar::native_loss) != route.notes.end());
    const auto report = audit_regional_stack(b, route, map, 1e9);
    CHECK(report.legal());
    CHECK(std::ranges::any_of(report.pieces, [](const auto& p) {
        return p.zone == "middle" && (p.layer == "F.Cu" || p.layer == "B.Cu");
    }));
}

TEST_CASE("A* cannot cross a missing or discontinuous foil", "[regional]") {
    auto data = fixture(4);
    auto b = island_board(0);
    SECTION("The inner foil ends at each island") { b = island_board(1); }
    SECTION("The foil names match but the physical IDs differ") {
        auto& json = data.bindings_json;
        json.replace(json.find(R"("F.Cu":"F.Cu")"), 13, R"("F.Cu":"local")");
    }
    SECTION("A gap is narrower than one grid step") { data = fixture(4, 4010); }
    SECTION("The local width excludes this track") { data = fixture(4, 4000, 160); }
    b.nets[0].via = -1;
    b.vias.clear();
    const RegionalStackMap map(data);
    const auto opt = regional_options(map);
    const auto route = route_board(b, opt);
    CHECK(verify_routes(b, route, opt).empty());
    CHECK_FALSE(krtest::copper_connected(b, route, 0));
    CHECK(route.connections_routed == 0);
    CHECK(route.nets[0].wires.empty());
}

TEST_CASE("Rescue and legalization respect a missing inner foil", "[regional][copper_legalize][rescue_foil]") {
    auto b = island_board(1);
    b.nets[0].via = -1;
    b.vias.clear();
    const RegionalStackMap map(fixture(4));
    const auto opt = regional_options(map);
    auto route = route_board(b, opt);
    REQUIRE(route.connections_routed == 0);
    REQUIRE(audit_regional_stack(b, route, map).legal());
    auto session = [&](const RouteResult& result) {
        std::ostringstream out;
        write_ses(out, b, result, "regional", "regional.dsn");
        return out.str();
    };

    // The same pads can connect if the inner foil continues across the gap.
    auto continuous = opt;
    continuous.regional_stacks = nullptr;
    auto crossing = route;
    relax_rescue(b, crossing, continuous);
    REQUIRE(crossing.connections_routed == 1);
    REQUIRE(krtest::copper_connected(b, crossing, 0));
    REQUIRE(verify_routes(b, crossing, opt).empty());
    REQUIRE_FALSE(audit_regional_stack(b, crossing, map).legal());

    SECTION("All rescue attempts leave the original session intact") {
        const auto before = session(route);
        relax_rescue(b, route, opt);
        CHECK(route.connections_routed == 0);
        CHECK(route.nets[0].wires.empty());
        CHECK(route.nets[0].vias.empty());
        CHECK(session(route) == before);
        CHECK(audit_regional_stack(b, route, map).legal());
    }
    SECTION("A continuous outer foil still permits both operations") {
        auto outer = b;
        for (auto& pad : outer.pads) pad.copper.at(0).layer = 0;
        relax_rescue(outer, route, opt);
        REQUIRE(route.connections_routed == 1);
        RelaxRescueTelemetry stats;
        REQUIRE(legalize_copper(outer, route, opt, stats));
        CHECK(audit_regional_stack(outer, route, map).legal());
        CHECK(krtest::copper_connected(outer, route, 0));
    }
    SECTION("Board legalization rejects a crossing even when clearance passes") {
        RelaxRescueTelemetry stats;
        REQUIRE(legalize_copper(b, crossing, continuous, stats));
        const auto before = session(crossing);
        CHECK_FALSE(legalize_copper(b, crossing, opt, stats));
        CHECK(session(crossing) == before);
    }
}

TEST_CASE("The regional audit checks final edits and the retained copper independently", "[regional]") {
    auto b = island_board(0);
    RegionalStackMap map(fixture(4));
    const auto opt = regional_options(map);
    auto route = route_board(b, opt);
    REQUIRE(route.connections_routed == 1);
    CHECK(krtest::copper_connected(b, route, 0));
    CHECK(verify_routes(b, route, opt).empty());
    auto& net = route.nets.at(0);
    b.keepouts.push_back({Keepout::Kind::Wire, 0, Shape::rect(5500, -6000, 6500, -1000)});
    CHECK_THROWS_AS(detail::finish_regional_route(b, route, opt), std::invalid_argument);
    b.keepouts.clear();
    net.wires.clear();
    CHECK_THROWS_AS(detail::finish_regional_route(b, route, opt), std::invalid_argument);
    net.arcs.push_back({0, 200, {1500, -2000}, {6000, -4500}, {10500, -2000}});
    auto check = audit_regional_stack(b, route, map, 1e9);
    REQUIRE(check.legal());
    REQUIRE(check.pieces.size() == 3);
    ImpedanceSynthesizer solver(map.materials());
    for (const auto& piece : check.pieces) {
        const bool flex = piece.zone == "middle";
        const auto ref = solver.solve({flex ? "tail" : "island", "F.Cu", LineGeometry::Microstrip, 1e9, 200});
        REQUIRE(piece.delay_ps);
        CHECK(*piece.delay_ps == Approx(piece.length_um / 1000 * ref.delay.ps_per_mm));
        CHECK(piece.impedance_ohm == ref.impedance_ohm);
        CHECK(piece.reference_foils == std::vector<std::string>{flex ? "B.Cu" : "In1.Cu"});
    }
    net.arcs.front().layer = 2;
    CHECK(has(audit_regional_stack(b, route, map, 1e9), "stackup.layer"));
    CHECK_THROWS_AS(detail::finish_regional_route(b, route, opt), std::invalid_argument);
    net.arcs.front().layer = 0;
    const RegionalStackMap reload(map.sidecar());
    CHECK(audit_regional_stack(b, route, reload, 1e9).legal());

    b.fixed_vias.push_back({0, 0, {3950, -2000}});
    b.fixed_wires.push_back({0, 1, 200, {{1000, -1200}, {10000, -1200}}});
    check = audit_regional_stack(b, route, map, 1e9);
    CHECK(has(check, "stackup.straddle"));
    CHECK(has(check, "stackup.layer"));
    route.fixed_wire_removed = {1};
    route.fixed_via_removed = {1};
    route.fixed_wire_kept_parts.push_back({0, {0, 1, 200, {{1000, -1200}, {3000, -1200}}}});
    CHECK(audit_regional_stack(b, route, map, 1e9).legal());

    auto& pad = b.pads.at(0);
    pad.pos.x = 4000;
    CHECK(has(audit_regional_stack(b, route, map, 1e9), "stackup.unowned"));
    pad.pos.x = 4100;
    pad.copper = {{0, Shape::circle(pad.pos, 200)}};
    CHECK(has(audit_regional_stack(b, route, map, 1e9), "stackup.straddle"));
    pad.copper = {{-1, Shape::circle(pad.pos, 50)}};
    CHECK(has(audit_regional_stack(b, route, map, 1e9), "stackup.layer"));
    pad.pos = {6000, -1800};
    pad.copper = {{0, Shape::rect(5850, -1900, 6150, -1700)}};
    CHECK(has(map.check(b, pad), "bend.pad"));
}

TEST_CASE("Regional copper follows every island and tail interval including curved crossings") {
    for (int count : {4, 8}) {
        RegionalStackMap map(fixture(count));
        auto s = line("run", {1000, 2000}, {11000, 2000});
        auto result = map.check(s, 1e9);
        REQUIRE(result.legal());
        REQUIRE(result.pieces.size() == 3);
        CHECK(result.pieces[1].length_um == Approx(4000));
        CHECK(result.pieces[0].impedance_ohm == result.pieces[2].impedance_ohm);
        CHECK(result.pieces[1].impedance_ohm != result.pieces[0].impedance_ohm);
        ImpedanceSynthesizer solver(map.materials());
        auto ref = solver.solve({"tail", "F.Cu", LineGeometry::Microstrip, 1e9, 200});
        CHECK(result.pieces[1].impedance_ohm == ref.impedance_ohm);
        CHECK(*result.pieces[1].delay_ps == Approx(4 * ref.delay.ps_per_mm));
        RegionalStackMap reload(map.sidecar());
        CHECK(reload.check(s, 1e9).pieces[1].delay_ps == result.pieces[1].delay_ps);
        CHECK_FALSE(map.sidecar().native_loss.empty());
        RegionalStackMap changed(fixture(count, 4000, 0, 4));
        auto edited = changed.check(s, 1e9);
        CHECK(edited.pieces[1].delay_ps != result.pieces[1].delay_ps);
        CHECK(edited.pieces[0].delay_ps == result.pieces[0].delay_ps);
        REQUIRE(map.at({6000, 2000}));
        CHECK(map.at({6000, 2000})->surface_plies.size() == 2);
        CHECK_FALSE(map.at({4000, 2000}));
        s.layer = "In2.Cu";
        CHECK(has(map.check(s), "stackup.layer"));
        s.end_um.x = 3900;
        CHECK(map.check(s).legal());
        s.end_um.x += 1;
        CHECK_FALSE(map.check(s).legal());
    }
    RegionalStackMap map(fixture());
    KiCadArc arc;
    static_cast<KiCadSegment&>(arc) = line("curve", {3000, 3500}, {9000, 3500});
    arc.mid_um = {6000, 500};
    auto check = map.check(arc, 1e9);
    REQUIRE(check.legal());
    REQUIRE(check.pieces.size() == 3);
    double sum = 0;
    for (const auto& piece : check.pieces) sum += piece.length_um;
    CHECK(sum == Approx(arc.length_um()));
    static_cast<KiCadSegment&>(arc) = line("tangent", {3000, 1000}, {3000, 3000});
    arc.mid_um = {4000, 2000};
    const auto tangent = map.check(arc, 1e9);
    REQUIRE(tangent.legal());
    REQUIRE(tangent.pieces.size() == 1);
    CHECK(tangent.pieces.front().length_um == Approx(arc.length_um()));
    CHECK(has(map.check(line("seam", {4000, 500}, {4000, 3000})), "stackup.unowned"));
    CHECK(has(map.check(line("empty", {}, {})), "invalid.track"));
}

TEST_CASE("Regional map rejects ambiguous geometry, missing mappings and discontinuous foils") {
    CHECK_THROWS_AS(RegionalStackMap(fixture(8, 3999)), std::invalid_argument);
    auto s = line("crossing", {2000, 2200}, {7000, 2200});
    RegionalStackMap gap(fixture(8, 4100));
    CHECK(has(gap.check(s), "stackup.unowned"));
    CHECK(has(gap.check(line("lip", {1000, 2000}, {3950, 2000})), "stackup.unowned"));
    auto input = fixture();
    auto& json = input.bindings_json;
    json.replace(json.find("\"F.Cu\":\"F.Cu\""), 13, "\"F.Cu\":\"local\"");
    CHECK(has(RegionalStackMap(input).check(s), "stackup.foil"));
    json.replace(json.find("\"F.Cu\""), 6, "\"x.Cu\"");
    CHECK_THROWS_AS(RegionalStackMap{input}, std::invalid_argument);
    input = fixture();
    json.replace(json.find("\"tail\""), 6, "\"missing\"");
    CHECK_THROWS_AS(RegionalStackMap{input}, std::invalid_argument);
    input = fixture();
    json.replace(json.find("\"flex\""), 6, "\"transition\"");
    CHECK(RegionalStackMap(input).at({7000, 2000})->kind == "transition");
}

TEST_CASE("Search and saved copper enforce local overrides, bend lands, via spans and stiffener edges") {
    RegionalStackMap map(fixture(8, 4000, 160));
    KiCadPcb pcb;
    auto& s = pcb.segments.emplace_back(line("track", {500, 2000}, {7500, 2000}));
    CHECK(has(map.check(s), "stackup.width"));
    s.end_um.x = 4000;
    CHECK(map.check(s).legal());
    pcb.segments.push_back(line("tail", {4000, 2000}, {7500, 2000}, "A", 160));
    CHECK(audit_regional_stack(pcb, map, 1e9).legal());
    CHECK(map.check(via({4500, 2000}, 2)).legal());
    CHECK(has(map.check(via({4050, 2000}, 2)), "stackup.straddle"));
    CHECK(has(map.check(via({4000, 2000}, 2)), "stackup.unowned"));
    CHECK(has(map.check(via({4500, 2000})), "stackup.span"));
    auto v = via({1500, 2000});
    v.span_layers.erase(v.span_layers.begin() + 1);
    CHECK(has(map.check(v), "stackup.span"));
    pcb.vias.push_back(via({6000, 2000}, 2));
    auto& pad = pcb.footprints.emplace_back().pads.emplace_back();
    pad.pad_shape = "rect";
    pad.uuid = "pad";
    pad.size_um = {300, 300};
    pad.copper_layers = {"F.Cu"};
    pad.position_um = {5300, 2000};
    CHECK(has(map.check(pad), "bend.pad"));
    pcb.segments.push_back(line("edge", {4600, 4950}, {7500, 4950}, "A", 160));
    auto& arc = pcb.arcs.emplace_back();
    static_cast<KiCadSegment&>(arc) = line("arc", {1000, 1500}, {3000, 1500});
    arc.mid_um = {2000, 800};
    auto report = audit_regional_stack(pcb, map, 1e9);
    CHECK(has(report, "bend.via"));
    CHECK(has(report, "bend.pad"));
    CHECK(has(report, "stiffener.edge"));
}

TEST_CASE("A neck-down and a mismatched load produce independent signed screening evidence") {
    LiveProcessChecker checker;
    auto d = coupon();
    CHECK(parity(checker, d).status == "screening_clear");
    ++d.rules.revision;
    d.rules.paths.at("A").load_ohm = 25;
    auto load = parity(checker, d);
    REQUIRE(load.findings.size() == 1);
    const auto mismatch = finding(load, "termination");
    double z = mismatch.values.at("from_ohm");
    CHECK(mismatch.measured == Approx((25 - z) / (25 + z)));
    CHECK(mismatch.measured < 0);
    d.rules.paths.at("A").load_ohm = 70;
    d.copper.segments.front().end_um.x = 1500;
    d.copper.segments.push_back(line("neck", {2500, 2000}, {1500, 2000}, "A", 80));
    d.copper.segments.push_back(line("end", {2500, 2000}, {3500, 2000}));
    ++d.rules.revision;
    auto neck = parity(checker, d);
    CHECK(finding(neck, "impedance").measured > z);
    std::map<std::int64_t, double> steps;
    for (const auto& f : neck.findings)
        if (f.code == "impedance_step") steps[f.position_nm.x] = f.measured;
    REQUIRE(steps.size() == 2);
    CHECK(steps.at(1500000) > 0);
    CHECK(steps.at(1500000) == Approx(-steps.at(2500000)));
    std::ranges::reverse(d.copper.segments);
    CHECK(screen_routed_si(d.copper, d.rules) == neck);
}

TEST_CASE("Move delete undo layer change and refill refresh all live SI victims") {
    LiveProcessChecker checker;
    auto d = coupon();
    auto n = line("neighbour", {500, 2300}, {3500, 2300}, "B");
    d.copper.segments.push_back(n);
    auto first = parity(checker, d);
    const auto run = finding(first, "parallel_run");
    CHECK(run.measured == Approx(3000));
    CHECK(run.values.at("gap_um") == Approx(100));
    CHECK(run.limit == 1500);
    CHECK(run.subject == "B");
    ++d.rules.revision;
    d.copper.segments.back().start_um.y = d.copper.segments.back().end_um.y = 2400;
    CHECK(parity(checker, d).findings.empty());
    ++d.rules.revision;
    d.copper.segments.pop_back();
    CHECK(parity(checker, d).findings.empty());
    ++d.rules.revision;
    d.copper.segments.push_back(n);
    CHECK(parity(checker, d).findings == first.findings);
    ++d.rules.revision;
    d.copper.segments.back().layer = "In2.Cu";
    CHECK(parity(checker, d).findings.empty());
    ++d.rules.revision;
    d.copper.zones.clear();
    fill(d.copper, "In1.Cu", 0, 1900);
    fill(d.copper, "In1.Cu", 2100, 4000);
    auto split = finding(parity(checker, d), "return_split");
    CHECK(split.measured == Approx(200));
    CHECK(split.position_nm.x == 2000000);
    ++d.rules.revision;
    fill(d.copper, "In1.Cu");
    CHECK(parity(checker, d).findings.empty());
    ++d.rules.revision;
    d.copper.segments.front().end_um.x = 7000;
    fill(d.copper, "B.Cu");
    CHECK(finding(parity(checker, d), "impedance_step").evidence == "reference transition");
    ++d.rules.revision;
    d.rules.stack = std::make_shared<RegionalStackMap>(fixture(8, 4000, 0, 4));
    CHECK(finding(parity(checker, d), "impedance_step").position_nm.x == 4000000);
}

TEST_CASE("Coupled coupon bounds both victims and differential skew uses local flight time") {
    auto d = coupon();
    d.rules.paths["B"] = {{500, 2300}, "GND", 70, 30, 70, 0.1, 10};
    d.copper.segments.push_back(line("mate", {500, 2300}, {2500, 2300}, "B"));
    LiveProcessChecker checker;
    auto report = parity(checker, d);
    REQUIRE(report.findings.size() == 2);
    const auto kb = estimate_backward_coupling("microstrip", 200, 200, 100, 18, 200, 4);
    REQUIRE(kb.available);
    for (const auto& f : report.findings) CHECK(kb.kb <= f.values.at("matched_next_bound"));
    d.rules.pairs.push_back({"A", "B", 120, 500, 1});
    ++d.rules.revision;
    report = parity(checker, d);
    CHECK(finding(report, "uncoupled").measured == Approx(1000));
    auto section = d.rules.stack->check(d.copper.segments.front(), 1e9);
    CHECK(finding(report, "skew").measured == Approx(*section.pieces.front().delay_ps / 3));
    d.rules.pairs.front().gap_um = 50;
    CHECK(finding(screen_routed_si(d.copper, d.rules), "uncoupled").measured == Approx(3000));
}

TEST_CASE("Matched NEXT upper bound encloses the reference coupled microstrip network") {
    // Independent finite-volume network from the PEX coupon, C in pF/m and L in nH/m.
    constexpr double cg = 80.799, cm = 10.723, l11 = 375.113, mutual = 82.137;
    constexpr double reference = 0.25 * (cm / (cg + cm) + mutual / l11);
    auto d = coupon();
    auto sidecar = fixture();
    auto model = StackupModel::from_json(sidecar.materials_json);
    model.library.materials.at("core").dk = 4.5;
    model.regions.at("island").foils.front().thickness_um = 35;
    sidecar.materials_json = model.to_json();
    d.rules.stack = std::make_shared<RegionalStackMap>(sidecar);
    d.rules.parallel_gap_um = 200;
    d.rules.paths["B"] = {{500, 2400}, "GND", 70, 30, 70, 0.2, 10};
    d.copper.segments.push_back(line("other", {500, 2400}, {3500, 2400}, "B"));
    const auto f = finding(screen_routed_si(d.copper, d.rules), "parallel_run");
    CHECK(f.values.at("gap_um") == 200);
    CHECK(f.values.at("matched_next_bound") >= reference);
    const auto kb = estimate_backward_coupling("microstrip", 200, 200, 200, 35, 200, 4.5);
    CHECK(kb.kb == Approx(reference).epsilon(0.1));
    d.rules.paths.at("A").edge_ps = 100;
    d.rules.paths.at("B").edge_ps = 100;
    const auto slow = finding(screen_routed_si(d.copper, d.rules), "parallel_run");
    CHECK(slow.values.at("matched_next_bound") < f.values.at("matched_next_bound"));
}

TEST_CASE("Through barrel screening compares the open-end quarter wave with the edge knee") {
    LiveProcessChecker checker;
    auto d = coupon();
    d.copper.vias.push_back(via({3500, 2000}));
    auto stub = finding(parity(checker, d), "via_stub");
    CHECK(stub.measured == Approx(0.25e12 * 299.792458 / (7 * 200 * 2)));
    CHECK(stub.limit == Approx(50e9));
    d.rules.paths.at("A").edge_ps = 100;
    ++d.rules.revision;
    CHECK(parity(checker, d).findings.empty());
    d.copper.vias.front().backdrill_size_um = 100;
    CHECK(screen_routed_si(d.copper, d.rules).status == "unassessed");
}

TEST_CASE("Stale revision cannot settle and missing electrical inputs never report clear") {
    auto d = coupon();
    LiveProcessChecker checker;
    LiveProcessBoard live;
    live.outline = Shape::rect(0, 0, 12000, 7000);
    live.routed = std::make_shared<SiDraft>(d);
    REQUIRE(checker.begin(1));
    CHECK_FALSE(checker.settle(live));
    CHECK_THROWS_AS(checker.preview(live), std::invalid_argument);
    live.revision = 1;
    CHECK_THROWS_AS(checker.settle(live), std::invalid_argument);
    CHECK_FALSE(checker.current());
    CHECK_FALSE(checker.begin(0));
    live.routed.reset();
    REQUIRE(checker.settle(live));
    CHECK_FALSE(checker.current()->si);

    SECTION("missing stackup") { d.rules.stack.reset(); }
    SECTION("no dielectric sample") {
        auto sidecar = fixture();
        auto model = StackupModel::from_json(sidecar.materials_json);
        model.library.materials.at("core").reference_hz = 0;
        sidecar.materials_json = model.to_json();
        d.rules.stack = std::make_shared<RegionalStackMap>(sidecar);
    }
    SECTION("no fill") { d.copper.zones.clear(); }
    SECTION("missing edge") { d.rules.paths.at("A").edge_ps = 0; }
    SECTION("missing layer") { d.copper.layers.clear(); }
    SECTION("missing path") { d.copper.segments.clear(); }
    SECTION("missing constraints") { d.rules.paths.clear(); }
    SECTION("no mate") { d.rules.pairs.push_back({"A", "B", 150, 500, 1}); }
    SECTION("disconnected") { d.copper.segments.push_back(line("other", {200, 1000}, {500, 1000})); }
    SECTION("branch") {
        d.copper.segments.push_back(line("second", {3500, 2000}, {3500, 3000}));
        d.copper.segments.push_back(line("third", {3500, 2000}, {3500, 1500}));
    }
    SECTION("unconnected layer") {
        auto& s = d.copper.segments.emplace_back(line("next", {3500, 2000}, {3500, 3500}));
        s.layer = "In2.Cu";
    }
    SECTION("reversed branch") {
        d.copper.segments.push_back(line("second", {3500, 3000}, {3500, 2000}));
        d.copper.segments.push_back(line("third", {3500, 1500}, {3500, 2000}));
    }
    SECTION("missing foil") { d.copper.segments.front().layer = "unknown"; }
    SECTION("missing stable ID") { d.copper.segments.front().uuid.clear(); }
    SECTION("invalid gap") { d.rules.parallel_gap_um = -1; }
    d.rules.revision = 2;
    auto report = parity(checker, d);
    CHECK(report.status == "unassessed");
    CHECK_FALSE(finding(report, "unassessed").evidence.empty());
}

TEST_CASE("A layer change needs a spanning via and independently assessed barrel dielectrics") {
    LiveProcessChecker checker;
    auto d = coupon();
    auto& next = d.copper.segments.emplace_back(line("lower", {3500, 2000}, {3500, 3500}));
    next.layer = "In2.Cu";
    fill(d.copper, "In3.Cu");
    d.copper.vias.push_back(via({3500, 2000}));
    auto report = parity(checker, d);
    CHECK(report.status == "findings");
    CHECK(finding(report, "impedance_step").evidence == "reference transition");
    CHECK(finding(report, "via_stub").measured == Approx(0.25e12 * 299.792458 / (5 * 200 * 2)));
    auto sidecar = fixture();
    auto model = StackupModel::from_json(sidecar.materials_json);
    model.library.materials.at("film").reference_hz = 0;
    model.regions.at("island").foils[5].below.front().material = "film";
    sidecar.materials_json = model.to_json();
    d.rules.stack = std::make_shared<RegionalStackMap>(sidecar);
    ++d.rules.revision;
    CHECK(parity(checker, d).status == "unassessed");
}

TEST_CASE("An unassessed impedance still exposes measured neighbouring copper") {
    auto d = coupon();
    d.copper.segments.push_back(line("aggressor", {500, 2300}, {3500, 2300}, "B"));
    d.rules.stack.reset();
    LiveProcessChecker checker;
    auto report = parity(checker, d);
    CHECK(report.status == "unassessed");
    CHECK(finding(report, "parallel_run").measured == Approx(3000));
}

}  // namespace
