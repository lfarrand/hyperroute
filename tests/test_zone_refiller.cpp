// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_refiller.hpp"

#include "board_shapes.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/dual_limit_drc.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/zone_refill_preview.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>

namespace {
using namespace kr;
namespace fs = std::filesystem;
const fs::path root = KR_SOURCE_DIR;

std::string fixture(int x = 5, std::string_view cuts = {}, std::string_view extra = {}) {
    return R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 12 12) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
 (footprint "Probe" (layer "F.Cu") (at 0 0) (property "Reference" "J1")
  (pad "1" smd rect (at )pcb" + std::to_string(x) + R"pcb( 5) (size 1 1) (layers "F.Cu")
    (net "GND") (uuid "10000000-0000-4000-8000-000000000001"))
  (pad "2" smd rect (at 9 9) (size 1 1) (layers "F.Cu") (net "GND") (zone_connect 2)
    (uuid "10000000-0000-4000-8000-000000000002")))
 (zone (net "GND") (layer "F.Cu") (uuid "20000000-0000-4000-8000-000000000001")
  (hatch edge 0.5) (connect_pads (clearance 0.25)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3) (island_removal_mode 1))
  (polygon (pts (xy 0 0) (xy 12 0) (xy 12 12) (xy 0 12)))
 )pcb" + std::string(cuts) + ")" + std::string(extra) + ")";
}

constexpr auto two = R"(
  (polygon (pts (xy 4.2 4) (xy 5.8 4) (xy 5.8 4.4) (xy 4.2 4.4)))
  (polygon (pts (xy 4.2 5.6) (xy 5.8 5.6) (xy 5.8 6) (xy 4.2 6))))";
constexpr auto neck = R"(
  (polygon (pts (xy 6 0) (xy 7 0) (xy 7 6) (xy 6 6)))
  (polygon (pts (xy 6 6.1) (xy 7 6.1) (xy 7 12) (xy 6 12))))";
constexpr auto nested = R"(
 (zone (net "VCC") (layer "F.Cu") (hatch edge 0.5) (priority 3)
  (connect_pads yes (clearance 0.2)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3) (island_removal_mode 1))
  (polygon (pts (xy 7 7) (xy 11 7) (xy 11 11) (xy 7 11)))
  (polygon (pts (xy 8 8) (xy 10 8) (xy 10 10) (xy 8 10)))))";

zone::Board trial(const std::string& text) {
    return zone::trial_board(read_kicad_pcb(text), {});
}

TEST_CASE("Native thermal spokes respect cuts and the board edge", "[zone_refiller]") {
    for (const auto& [text, count] : {std::pair{fixture(), 4}, {fixture(5, two), 2}, {fixture(0), 1}}) {
        const auto b = trial(text);
        const auto f = zone::refill_zones(b);
        const auto& c = f.at(0).contacts.at(0);
        CHECK(c.resolved_spokes == count);
        CHECK(c.starved_thermal == (count == 1));
        CHECK(c.connected == (count >= 2));
        CHECK(f[0].contacts[1].connected);
        CHECK(f[0].contacts[1].lanes.empty());
    }
    auto pcb = read_kicad_pcb(fixture());
    pcb.footprints.front().pads.front().position_um = {15000, 5000};
    CHECK_FALSE(zone::refill_zones(zone::trial_board(pcb, {}))[0].contacts[0].connected);
}

TEST_CASE("Native fills preserve narrow cuts and zone priority across workers", "[zone_refiller]") {
    auto pcb = read_kicad_pcb(fixture(5, neck, nested));
    auto b = zone::trial_board(pcb, {});
    auto one = zone::refill_zones(b);
    REQUIRE(one == zone::refill_zones(b, 4));
    REQUIRE(one[0].islands.size() == 3);
    CHECK(one[0].contacts[1].connected);
    CHECK(one[1].islands.size() == 1);
    zone::apply_fills(pcb, b, one);
    CHECK_FALSE(pcb.zones[0].filled_polygons.empty());
    CHECK_THROWS_AS(zone::apply_fills(pcb, b, {}), std::invalid_argument);
    auto changed = one;
    changed[0].zone = "changed";
    CHECK_THROWS_AS(zone::apply_fills(pcb, b, changed), std::invalid_argument);
    CHECK_FALSE(pcb.zones[0].filled_polygons.empty());
    b.zones[0].cutouts[1][0].y += 100000;
    b.zones[0].cutouts[1][1].y += 100000;
    CHECK(zone::refill_zones(b)[0].islands.size() == 2);
    b.zones[0].islands = zone::IslandPolicy::RemoveAll;
    b.pads.clear();
    CHECK(zone::refill_zones(b)[0].islands.empty());
}

TEST_CASE("Four zone workers process the same copper as one worker", "[zone_refiller]") {
    auto b = trial(fixture());
    b.other_edges.push_back({{15000000, 0}, {18000000, 0}, {18000000, 3000000}, {15000000, 3000000}});
    for (const auto* layer : {"In1.Cu", "In2.Cu", "B.Cu"}) {
        auto z = b.zones[0];
        z.id = z.layer = layer;
        b.zones.push_back(z);
    }
    for (auto& p : b.pads) p.layer = "*";
    CHECK(zone::refill_zones(b, 1) == zone::refill_zones(b, 4));
}

TEST_CASE("Pad overrides control thermal and solid contacts", "[zone_refiller]") {
    auto pcb = read_kicad_pcb(fixture());
    auto& pad = pcb.footprints[0].pads[0];
    pad.pad_shape = "roundrect";
    pad.roundrect_rratio = 0.25;
    for (int mode : {-1, 0, 1, 2, 3}) {
        pad.zone_connect = mode;
        const auto b = zone::trial_board(pcb, {});
        const auto c = zone::refill_zones(b)[0].contacts[0];
        CHECK(c.connected == (mode != 0));
        CHECK(c.resolved_spokes == (mode == 1 || mode == -1 ? 4 : 0));
    }
    pad.position_um.x = 2000000;
    CHECK_THROWS_AS(zone::trial_board(pcb, {}), std::invalid_argument);
}

TEST_CASE("Rule areas can block copper and permit tracks", "[zone_refiller]") {
    auto text = fixture(5, {}, R"(
 (zone (net "") (layer "F.Cu") (hatch edge 0.5)
  (keepout (tracks allowed) (vias allowed) (copperpour not_allowed))
  (polygon (pts (xy 6 0) (xy 7 0) (xy 7 12) (xy 6 12))))
 (gr_circle (center 3 3) (end 3 3.5) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
 (gr_rect (start 8 2) (end 10 4) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts")))");
    text.replace(text.find("removal_mode 1"), 14, "removal_mode 2) (island_area_min 2.5");
    auto b = trial(text);
    REQUIRE(b.keepouts.size() == 3);
    CHECK(b.zones[0].min_area_nm2 == 2500000000000ULL);
    CHECK(zone::refill_zones(b)[0].islands.size() == 2);
    text.replace(text.find("not_allowed"), 11, "allowed");
    CHECK(zone::refill_zones(trial(text))[0].islands.size() == 1);
    CHECK_THROWS_AS(trial("(kicad_pcb (version 20260206))"), std::invalid_argument);
}

Board routing_board() {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {12000, 0}, {12000, -12000}, {0, -12000}}};
    b.vias.push_back({"Via", 600, 300, 0, 1});
    b.nets = {{"GND", {0, 1}, 200, 200, 0, "Default"}, {"SIG", {2, 3}, 200, 200, 0, "Default"}};
    auto pad = [&](const char* name, int net, Vec2 p) {
        b.pads.push_back({name, "1", net, p, {{0, Shape::rect(p.x-500, p.y-500, p.x+500, p.y+500)}}});
    };
    pad("J1", 0, {5000, -5000});
    pad("J2", 0, {9000, -9000});
    pad("J3", 1, {5900, -2000});
    pad("J4", 1, {5900, -8000});
    return b;
}

TEST_CASE("Reserve thermal lanes on the trial board only", "[zone_refiller]") {
    auto b = routing_board();
    RouterOptions options;
    options.threads = 1;
    options.grid_um = 100;
    options.max_iterations = 8;
    const auto pcb = read_kicad_pcb(fixture(5, two));
    auto base = zone::trial_board(pcb, {});
    const auto before = route_board(b, options);
    REQUIRE(verify_routes(b, before, options).empty());
    CHECK(copper_connected(b, before, 0));
    CHECK(copper_connected(b, before, 1));
    auto unprotected = base;
    zone::add_route(unprotected, b, before);
    CHECK(zone::refill_zones(unprotected)[0].contacts[0].starved_thermal);
    const auto placed = zone::placement_trial(b, options, 100000, pcb, {});
    CHECK(placed.failed_connections == 0);
    CHECK(b.keepouts.empty());
    REQUIRE(zone::protect_spokes(b, base) == 2);
    for (const auto& lane : b.keepouts) {
        CHECK(lane.allowed_net == 0);
        CHECK(lane.layer == 0);
        CHECK(lane.shape.bbox().contains({lane.shape.bbox().x0, -5000}));
    }
    const auto after = route_board(b, options);
    REQUIRE(after.connections_routed == before.connections_routed);
    CHECK(after.connections_routed == 2);
    CHECK(verify_routes(b, after, options).empty());
    CHECK(copper_connected(b, after, 0));
    CHECK(copper_connected(b, after, 1));
    zone::add_route(base, b, after);
    CHECK_FALSE(zone::refill_zones(base)[0].contacts[0].starved_thermal);
    RouteResult arc;
    arc.nets.resize(2);
    arc.nets[1].arcs.push_back({0, 200, {1000, -1000}, {2000, -2000}, {3000, -1000}});
    const auto size = base.strokes.size();
    zone::add_route(base, b, arc);
    CHECK(base.strokes.size() > size + 1);
    arc.fixed_wire_removed.push_back(true);
    CHECK_THROWS_AS(zone::add_route(base, b, arc), std::invalid_argument);
    b.nets.clear();
    CHECK_THROWS_AS(zone::protect_spokes(b, trial(fixture())), std::invalid_argument);
}

TEST_CASE("Refill each repair candidate before the caller checks it", "[zone_refiller]") {
    auto b = trial(fixture(5, two));
    refill::Copper wire{"signal", "SIG", "F.Cu", "F.Cu", {5300000, 4500000}, {6500000, 4500000},
                         200000, 0, true, true, 0, 3};
    refill::Copper via{"via", "SIG", "B.Cu", "F.Cu", {1000000, 1000000}, {1000000, 1000000}, 600000, 300000};
    refill::Tracks tracks{wire, via};
    int calls = 0;
    auto result = zone::repair_tracks(b, tracks, {{{wire.id, wire.net, wire.layer, wire.a}}}, {},
        [&](const auto&, int) { ++calls; return refill::Check{}; });
    CHECK(result.accepted);
    CHECK(calls == 1);
    CHECK_FALSE(result.reasons.empty());
    tracks[0].layer = "Invalid";
    CHECK_THROWS_AS(zone::repair_tracks(b, tracks, {}, {}, {}), std::invalid_argument);
}

TEST_CASE("The CLI protects thermal lanes only on request", "[zone_refiller]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--protect-thermal-spokes", "--estimate"}, out, err) == kExitUsage);
    CHECK(err.str().find("requires --pcb-in") != std::string::npos);
    const auto path = (root / "tests/fixtures/pdn_cavity/rail.kicad_pcb").string();
    const auto rc = run_cli({"--pcb-in", path, "--protect-thermal-spokes", "--estimate"}, out, err);
    INFO(err.str());
    CHECK(rc == kExitOk);
    CHECK(err.str().find("Reserved 8 thermal spokes") != std::string::npos);
}
} // namespace

namespace {
struct Parity {
    double native = 0, cli = 0;
    int boards = 0, contacts = 0, connected = 0, faults = 0;

    void compare(const std::string& name, const ZoneRefillInput& input) {
        INFO(name);
        const auto pcb = read_kicad_pcb(input.board);
        const auto json = input.project.empty() ? "{}" : input.project;
        const auto rules = parse_kicad_project_rules(json);
        const auto project = parse_dual_limit_project(json);
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        const auto b = zone::trial_board(pcb, rules, project.min_resolved_spokes);
        const auto fills = zone::refill_zones(b, 4);
        const auto middle = Clock::now();
        const auto actual = kicad_zone_runner()(input, ZoneCheck::Refill, {});
        const auto stop = Clock::now();
        const double seconds = std::chrono::duration<double>(middle - start).count();
        const double external = std::chrono::duration<double>(stop - middle).count();
        native += seconds;
        cli += external;
        const auto fresh = read_kicad_pcb(actual.board);
        detail::JsonValue report;
        std::string error;
        REQUIRE(detail::StrictJsonParser(actual.drc_json).parse(report, error));
        REQUIRE(report.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
        for (const auto& ignored : report.obj_val.at("ignored_checks").arr_val)
            REQUIRE(ignored.obj_val.at("key").str_val != "starved_thermal");
        std::multiset<std::string> expected_faults, predicted_faults;
        for (const auto& v : report.obj_val.at("violations").arr_val) {
            if (v.obj_val.at("type").str_val != "starved_thermal") continue;
            const auto& items = v.obj_val.at("items").arr_val;
            REQUIRE(items.size() == 2);
            expected_faults.insert(items[0].obj_val.at("uuid").str_val + "/" + items[1].obj_val.at("uuid").str_val);
        }
        // KiCad can reorder unnamed teardrops. Match their geometry and priority.
        const auto pads = detail::exact_pad_geometry(fresh);
        const auto initial = contacts;
        REQUIRE_FALSE(fills.empty());
        for (std::size_t i = 0; i < fills.size(); ++i) {
            const auto& z = b.zones[i];
            const auto& source = pcb.zones.at(z.source);
            CAPTURE(z.id, z.layer, z.net);
            const auto match = [&](const KiCadZone& zone) {
                if (zone.is_keepout || zone.net_name != z.net || !zone.on_layer(z.layer)) return false;
                if (!source.uuid.empty()) return source.uuid == zone.uuid;
                return source.priority == zone.priority && !zone.outline_um.empty() &&
                       norm(source.outline_um.front() - zone.outline_um.front()) < 0.01;
            };
            REQUIRE(std::count_if(fresh.zones.begin(), fresh.zones.end(), match) == 1);
            const auto& zone = *std::find_if(fresh.zones.begin(), fresh.zones.end(), match);
            std::size_t count = 0;
            for (const auto& fp : pcb.footprints) {
                for (const auto& pad : fp.pads) {
                    if (z.net.empty() || pad.net_name != z.net || pad.pad_type == "np_thru_hole" ||
                        !pad.on_layer(z.layer)) continue;
                    const auto* saved = pad.uuid.empty() ? fresh.find_pad(fp.reference, pad.pad_number)
                                                         : fresh.find_pad_by_uuid(pad.uuid);
                    REQUIRE(saved);
                    const auto& geom = pads.at(saved);
                    REQUIRE_FALSE(geom.unverified);
                    const auto& c = fills[i].contacts.at(count++);
                    CAPTURE(fp.reference, pad.pad_number, c.pad);
                    bool attached = false;
                    for (const auto& polygon : zone.filled_polygons) {
                        if (polygon.layer != z.layer || polygon.bbox_um.x1 < geom.bbox.x0 ||
                            polygon.bbox_um.x0 > geom.bbox.x1 || polygon.bbox_um.y1 < geom.bbox.y0 ||
                            polygon.bbox_um.y0 > geom.bbox.y1) continue;
                        const auto shape = Shape::polygon(polygon.pts_um);
                        for (const auto& land : geom.shapes)
                            if (shapes_connect(land, shape)) attached = true;
                        if (attached) break;
                    }
                    CHECK(c.connected == attached);
                    if (c.starved_thermal) predicted_faults.insert(zone.uuid + "/" + saved->uuid);
                    ++contacts;
                    if (attached) ++connected;
                }
            }
            CHECK(fills[i].contacts.size() == count);
        }
        CHECK(predicted_faults == expected_faults);
        ++boards;
        faults += static_cast<int>(expected_faults.size());
        std::cout << name << " contacts=" << contacts - initial << " starved=" << expected_faults.size()
                  << " internal_s=" << seconds << " cli_s=" << external << " speedup=" << external / seconds << std::endl;
    }

    void file(const fs::path& path) {
        compare(path.stem().string(), {read_file(path.string()), load_companion_project(path.string()).value_or(""),
                                      load_companion_dru_text(path.string())});
    }
};

TEST_CASE("KiCad 10.0.9 confirms the trial contacts and thermal faults", "[zone_refiller_live]") {
    const auto* demos = std::getenv("KR_ZONE_KICAD_DEMOS");
    if (!demos) SKIP("Set KR_ZONE_KICAD_DEMOS to the KiCad 10.0.9 demo folder.");
    Parity result;
    result.compare("four", {fixture(), {}, {}});
    result.compare("two", {fixture(5, two), {}, {}});
    result.compare("edge", {fixture(0), {}, {}});
    result.compare("neck", {fixture(5, neck), {}, {}});
    result.compare("nested", {fixture(5, {}, nested), {}, {}});
    result.file(root / "tests/fixtures/pdn_cavity/rail.kicad_pcb");
    auto routing = routing_board();
    RouterOptions options;
    options.threads = 1;
    options.grid_um = 100;
    options.max_iterations = 8;
    options.only_nets = {"SIG"};
    const auto source = read_kicad_pcb(fixture(5, two, R"(
 (footprint "Signal" (layer "F.Cu") (at 5.9 2) (property "Reference" "J3")
   (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "SIG")))
 (footprint "Signal" (layer "F.Cu") (at 5.9 8) (property "Reference" "J4")
   (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "SIG"))))"));
    for (bool protect : {false, true}) {
        if (protect) REQUIRE(zone::protect_spokes(routing, zone::trial_board(source, {})) == 2);
        const auto routed = route_board(routing, options);
        REQUIRE(routed.connections_routed == 1);
        REQUIRE(verify_routes(routing, routed, options).empty());
        REQUIRE(copper_connected(routing, routed, 1));
        KiCadEditSet edits;
        for (const auto& w : routed.nets[1].wires) {
            for (std::size_t i = 1; i < w.pts.size(); ++i) {
                KiCadSegment s;
                s.net_name = "SIG";
                s.layer = routing.layers.at(w.layer).name;
                s.start_um = {w.pts[i - 1].x, -w.pts[i - 1].y};
                s.end_um = {w.pts[i].x, -w.pts[i].y};
                s.width_um = w.width;
                edits.add_segments.push_back(s);
            }
        }
        for (const auto& v : routed.nets[1].vias)
            edits.add_vias.push_back(make_kicad_via(routing, 1, v.padstack, v.pos, true, &source));
        const auto previous = result.faults;
        result.compare(protect ? "protected" : "unprotected", {source.write_with_edits(edits), {}, {}});
        CHECK(result.faults - previous == (protect ? 0 : 1));
    }
    const double trials = result.native, external = result.cli;
    for (const auto* path : {"ecc83/ecc83-pp", "interf_u/interf_u", "pic_programmer/pic_programmer",
                             "stickhub/StickHub", "multichannel/multichannel_mixer-unrouted",
                             "complex_hierarchy/complex_hierarchy", "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213",
                             "video/video"})
        result.file(fs::path(demos) / (std::string(path) + ".kicad_pcb"));
    for (const auto* name : {"flat_hierarchy", "lvds_converter_dualclk", "sonde_u"})
        result.file(root / "bench/corpus/krt" / (std::string(name) + ".kicad_pcb"));
    std::cout << "Boards=" << result.boards << " contacts=" << result.contacts << " connected=" << result.connected
              << " starved=" << result.faults << " internal_s=" << result.native << " cli_s=" << result.cli
              << " speedup=" << result.cli / result.native << std::endl;
    std::cout << "Demo and KRT speedup=" << (result.cli - external) / (result.native - trials) << std::endl;
    REQUIRE(result.faults > 0);
    REQUIRE(result.connected < result.contacts);
    CHECK(result.cli >= 10 * result.native);
    CHECK(result.cli - external >= 10 * (result.native - trials));
}
} // namespace
