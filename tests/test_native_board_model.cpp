// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "existing.hpp"
#include "kr/bus_router.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_options.hpp"
#include "kr/native_board_model.hpp"
#include "kr/ses_writer.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;

const std::string edge = "(gr_rect (start 0 0) (end 24 16) (layer Edge.Cuts))";
const std::string terminals = R"(
    (footprint R (layer F.Cu) (at 4 8) (property Reference R1)
      (pad 1 smd roundrect (at 0 0) (size 2 1) (roundrect_rratio 0.25) (layers F.Cu) (net 1))
      (pad 2 connect rect (at 16 0) (size 1 1) (layers F.Cu) (net 1))))";

BoardInput input(const std::string& records) {
    return read_kicad_input("(kicad_pcb (version 20260206) (layers (0 F.Cu signal) (2 B.Cu signal))"
                            " (net 1 SIG) " + records + ")", "native.kicad_pcb");
}

RouteResult route(const NativeBoardModel& model) {
    const auto& b = model.board;
    const auto opt = model.options();
    const auto result = route_board(b, opt);
    REQUIRE(result.connections == 1);
    REQUIRE(result.connections_routed == 1);
    CHECK(verify_routes(b, result, opt).empty());
    CHECK(krtest::copper_connected(b, result, b.net_index("SIG"), true));
    return result;
}

TEST_CASE("Native routing writes a session and a KiCad board without DSN input", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + terminals));
    REQUIRE(model.board.pads.size() == 2);
    CHECK(model.board.pads.front().pos.y == -8000);
    CHECK(model.board.pads.front().copper.size() == 1);
    const auto result = route(model);
    std::ostringstream ses;
    write_ses(ses, model.board, result, "native", model.board.name);
    CHECK_THAT(ses.str(), ContainsSubstring("(wire (path F.Cu"));
    const auto output = read_kicad_pcb(write_routed_kicad_pcb(model.board, result, model.pcb, true));
    REQUIRE_FALSE(output.segments.empty());
    CHECK(output.segments.front().net_name == "SIG");
    CHECK(output.segments.front().start_um.y > 0);
}

TEST_CASE("A native rounded land has one outside contour on the pad axes", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
      (footprint P (at 8 8) (layer F.Cu)
        (pad 1 smd roundrect (at 0 0 90) (size 1.7 2.4) (roundrect_rratio 0.25)
          (drill 0 (offset 0.25 0)) (layers F.Cu))
        (pad 2 smd roundrect (at 2 0) (size 1 1) (roundrect_rratio 0.5) (layers F.Cu))
        (pad 3 smd roundrect (at 4 0) (size 1 2) (roundrect_rratio 0.5) (layers F.Cu))))"));
    const auto& pads = model.board.pads;
    REQUIRE(pads.size() == 3);
    REQUIRE(pads[0].copper.size() == 1);
    const auto& shape = pads[0].copper.front().shape;
    REQUIRE(shape.kind == Shape::Kind::Polygon);
    const auto box = shape.bbox();
    CHECK(box.x0 == 6800);
    CHECK(box.x1 == 9200);
    CHECK(box.y0 == -8600);
    CHECK(box.y1 == -6900);
    // Each corner disk must fit. No chord can cross its interior.
    for (double x : {7225.0, 8775.0}) {
        for (double y : {-8175.0, -7325.0}) {
            CHECK(point_in_polygon({x, y}, shape.pts));
            auto prev = shape.pts.back();
            for (auto p : shape.pts) {
                CHECK(dist_point_segment({x, y}, prev, p) >= 425 - kZeroGap);
                prev = p;
            }
        }
    }
    CHECK_FALSE(point_in_shape({6801, -8599}, shape));
    CHECK(pads[1].copper.at(0).shape.kind == Shape::Kind::Circle);
    CHECK(pads[2].copper.at(0).shape.kind == Shape::Kind::Capsule);
}

TEST_CASE("Native routing refuses a missing or incomplete outline", "[native_board]") {
    const std::string open = "(gr_line (start 2 3) (end 8 3) (layer Edge.Cuts))";
    for (const auto& outline : {std::string{}, open, edge + open})
        CHECK_THROWS_WITH(make_native_board_for_routing(input(outline + terminals)),
                          ContainsSubstring("closed Edge.Cuts"));
}

TEST_CASE("Native routing keeps the notch in a custom pad and its round anchor", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
      (footprint P (layer F.Cu) (at 4 8) (property Reference P1)
        (pad 1 smd custom (at 0 0) (size 0.6 0.6) (layers F.Cu) (net 1)
          (options (anchor circle)) (primitives (gr_poly (pts
            (xy -1 -2) (xy 2 -2) (xy 2 -1) (xy 0 -1)
            (xy 0 1) (xy 2 1) (xy 2 2) (xy -1 2)) (width 0) (fill yes))))
        (pad 1 smd circle (at 16 0) (size 1 1) (layers F.Cu) (net 1))))"));
    REQUIRE(model.board.pads.size() == 2);
    const auto& copper = model.board.pads.front().copper;
    REQUIRE(copper.size() == 2);
    CHECK(copper.front().shape.kind == Shape::Kind::Circle);
    CHECK(dist_point_shape({5500, -8000}, copper.back().shape) > 900);
    CHECK(dist_point_shape({5500, -9500}, copper.back().shape) == 0);
    route(model);
}

TEST_CASE("Native project classes inherit dimensions and use the board minima", "[native_board]") {
    auto rules = parse_kicad_project_rules(R"({
        "board":{"design_settings":{"rules":{"min_track_width":0.18,"min_clearance":0.12,
          "min_hole_clearance":0.13,"min_hole_to_hole":0.19,"min_copper_edge_clearance":0.67,
          "min_via_annular_width":0.15}}},
        "net_settings":{"classes":[{"name":"Default","track_width":0.25,"clearance":0.24},
          {"name":"Bus","track_width":0.16,"via_diameter":0.65,"via_drill":0.4,
           "diff_pair_width":0.22,"diff_pair_gap":0.21}],
          "netclass_patterns":[{"netclass":"Bus","pattern":"S*"}]}})");
    const auto model = make_native_board_for_routing(input(edge + terminals), rules,
        "(version 1) (rule gap (constraint hole_to_hole (min 0.4mm)))");
    const auto& b = model.board;
    REQUIRE(b.nets.size() == 1);
    const auto& net = b.nets.front();
    CHECK(net.class_name == "Bus");
    CHECK(net.width == 180);
    CHECK(net.clearance == 240);
    REQUIRE(b.vias.size() == 2);
    CHECK(b.vias.at(net.via).diameter == 700);
    CHECK(b.vias.at(net.via).drill == 400);
    CHECK(model.rules.find_net_class("Bus")->diff_pair_gap_um == 210);
    const auto opt = model.options();
    CHECK(opt.min_clearance_um == 120);
    CHECK(opt.edge_clearance_um == 670);
    CHECK(opt.hole_clearance_um == 130);
    REQUIRE(opt.dru_engine != nullptr);
    CHECK(opt.hole_to_hole_um >= 400);
    rules.net_classes.front().track_width_um = -1;
    rules.board_rules.min_track_width_um.reset();
    CHECK_THROWS_WITH(make_native_board_for_routing(input(edge), rules), ContainsSubstring("width"));
}

TEST_CASE("Native through pads, slots and mask apertures have distinct geometry", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
      (footprint X (at 8 8) (layer F.Cu) (property Reference J1)
        (pad 1 thru_hole oval (at 0 0 90) (size 3 2) (drill 0.6 (offset 0.4 0)) (layers *.Cu) (net 1))
        (pad "" np_thru_hole oval (at 4 0) (size 1 3) (drill oval 1 3) (layers *.Cu))
        (pad "" smd rect (at 2 1) (size 1 1) (layers F.Paste))))"));
    const auto& b = model.board;
    REQUIRE(b.pads.size() == 1);
    CHECK(b.pads[0].copper.size() == 2);
    CHECK(b.pads[0].pos.y == -7600);
    REQUIRE(b.pad_clearances.size() == 1);
    const auto& pc = b.pad_clearances.front();
    CHECK(pc.npth_slot);
    REQUIRE(pc.holes.size() == 1);
    CHECK(norm(pc.holes[0].a - pc.holes[0].b) == 2000);
    CHECK(detail::pad_hole_clearance(pc, model.options()) == 500);
}

TEST_CASE("Native areas keep cutouts, zone windows and layer restrictions", "[native_board]") {
    const auto model = make_native_board_for_routing(input(R"(
      (gr_rect (start 0 0) (end 24 16) (radius 2) (layer Edge.Cuts))
      (gr_circle (center 12 8) (end 13 8) (layer Edge.Cuts))
      (zone (net 1) (layer B.Cu) (polygon (pts (xy 1 1) (xy 8 1) (xy 8 8) (xy 1 8)))
        (polygon (pts (xy 2 2) (xy 4 2) (xy 4 4))))
      (zone (layer F.Cu) (keepout (tracks not_allowed) (vias allowed))
        (polygon (pts (xy 4 4) (xy 9 4) (xy 7 9))))
      (zone (layers "*.Cu") (keepout (tracks allowed) (vias not_allowed))
        (polygon (pts (xy 5 5) (xy 8 5) (xy 7 8)))))"));
    const auto& b = model.board;
    CHECK_FALSE(b.inside_outline({50, -50}));
    REQUIRE(b.cutouts.size() == 1);
    CHECK(b.cutouts[0].r == 1000);
    REQUIRE(b.planes.size() == 1);
    CHECK(b.planes[0].layer == 1);
    REQUIRE(b.planes[0].windows.size() == 1);
    CHECK(b.planes[0].windows[0].front().y == -2000);
    REQUIRE(b.keepouts.size() == 3);
    CHECK(b.keepouts[0].kind == Keepout::Kind::Wire);
    CHECK(b.keepouts[1].kind == Keepout::Kind::Via);
    CHECK(b.keepouts[2].layer == 1);
}

TEST_CASE("A round mounting hole blocks tracks at zero hole clearance", "[native_board]") {
    KiCadDesignRules rules;
    rules.board_rules.min_hole_clearance_um = 0;
    const auto model = make_native_board_for_routing(input(edge + terminals + R"(
        (footprint H (at 12 8) (layer F.Cu)
          (pad "" np_thru_hole circle (at 0 0) (size 4 4) (drill 4) (layers *.Cu))))"), rules);
    REQUIRE(model.board.pad_clearances.size() == 1);
    CHECK(model.board.pad_clearances.front().holes.at(0).r == 2000);
    route(model);
}

TEST_CASE("A kept backdrilled via has its own electrical span", "[native_board]") {
    const std::string source = R"((kicad_pcb (version 20260206)
        (layers (0 F.Cu signal) (2 B.Cu signal) (4 In1.Cu signal) (6 In2.Cu signal))
        (gr_rect (start 0 0) (end 12 12) (layer Edge.Cuts))
        (via (at 3 5) (size 0.6) (drill 0.3) (layers F.Cu B.Cu) (net "SIG")
          (capping yes) (backdrill (size 0.4) (layers B.Cu In2.Cu)))))";
    const auto model = make_native_board_for_routing(read_kicad_input(source, "backdrill"));
    const auto& b = model.board;
    REQUIRE(b.fixed_vias.size() == 1);
    const auto& via = b.fixed_vias.front();
    CHECK(via.padstack != b.nets.front().via);
    CHECK(b.vias.at(via.padstack).plugged_or_capped);
    CHECK(via_touches_layer(b, via, 1));
    CHECK_FALSE(via_touches_layer(b, via, 2));
    CHECK(validate_via_span_rules(b).empty());
    auto invalid = source;
    invalid.replace(invalid.find("size 0.4"), 8, "size 0.1");
    CHECK_THROWS_WITH(make_native_board_for_routing(read_kicad_input(invalid, "backdrill")),
                      ContainsSubstring("Invalid backdrill"));
}

TEST_CASE("Native tracks and vias keep their locks and join the same copper group", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + terminals + R"(
      (segment (start 4 8) (end 12 8) (width 0.2) (layer F.Cu) (net 1) (locked yes))
      (via (at 12 8) (layers F.Cu B.Cu) (size 0.6) (drill 0.3) (net 1) (locked yes))
      (arc (start 12 8) (mid 13 9) (end 14 8) (width 0.2) (layer B.Cu) (net 1)))"));
    const auto& b = model.board;
    REQUIRE(b.fixed_wires.size() > 2);
    REQUIRE(b.fixed_vias.size() == 1);
    CHECK(b.fixed_wires.front().locked);
    CHECK(b.fixed_vias.front().locked);
    CHECK(b.fixed_vias.front().padstack == 0);
    const auto kept = detail::analyse_existing(b, {0}, {0});
    REQUIRE(kept.groups == 1);
    CHECK(kept.pad_group.at(0) == kept.via_group.at(0));
    CHECK(kept.seg_group.back() == kept.via_group.at(0));
}

TEST_CASE("Native routing reads a corpus board directly from disk", "[native_board]") {
    const auto model = load_native_board_for_routing(KR_SOURCE_DIR "/bench/corpus/krt/cap_chain.kicad_pcb");
    CHECK(model.board.nets.size() == 4);
    CHECK(model.board.pads.size() == 8);
}

TEST_CASE("Native file input reads both project and custom rules", "[native_board]") {
    const auto model = load_native_board_for_routing(
        KR_SOURCE_DIR "/examples/tutorial/02_two_layer_bus/two_layer_bus.kicad_pcb");
    REQUIRE(model.board.input->supplements.size() == 2);
    CHECK(model.board.default_width == 250);
    CHECK(model.options().min_clearance_um == 200);
    REQUIRE(model.engine);
    CHECK(model.engine->net_pair_clearance_bound_um(model.engine->net_index("CLK")) >= 350);
    CHECK(model.rules.custom_rules.size() == 2);
}

TEST_CASE("Native vias preserve wider lands on their own layers", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
        (via (at 3 5) (size 0.6) (drill 0.2505) (layers F.Cu B.Cu) (net 1)
          (padstack (mode custom) (layer B.Cu (size 1.1)))))"));
    const auto& b = model.board;
    REQUIRE(b.fixed_vias.size() == 1);
    CHECK(b.vias.at(b.fixed_vias[0].padstack).name == "Via[0-1]_600:250.5_um");
    REQUIRE(b.keepouts.size() == 1);
    CHECK(b.keepouts[0].allowed_net == 0);
    CHECK(b.keepouts[0].layer == 1);
    CHECK(b.keepouts[0].shape.r == 550);
}

TEST_CASE("Native curves and arcs close a board and its footprint rule area", "[native_board]") {
    const auto model = make_native_board_for_routing(input(R"(
      (gr_curve (pts (xy 0 0) (xy 2 1) (xy 8 1) (xy 10 0)) (layer Edge.Cuts))
      (gr_arc (start 10 0) (mid 15 5) (end 10 10) (layer Edge.Cuts))
      (gr_line (start 10 10) (end 0 10) (layer Edge.Cuts))
      (gr_line (start 0 10) (end 0 0) (layer Edge.Cuts))
      (footprint X (at 0 0) (layer F.Cu)
        (zone (name Restricted) (layer F.Cu) (keepout (tracks not_allowed))
          (polygon (pts (xy 2 2) (xy 4 2) (xy 4 4))))))"));
    CHECK(model.board.inside_outline({14000, -5000}));
    CHECK_FALSE(model.board.inside_outline({5000, -100}));
    REQUIRE(model.engine);
    CHECK(model.engine->has_rule_area("Restricted"));
}

TEST_CASE("Native sessions use layer aliases after the pad and track lookup", "[native_board]") {
    auto source = read_kicad_input("(kicad_pcb (version 20260206) (layers (0 F.Cu signal top_cu)"
        " (2 B.Cu signal bottom_cu)) (net 1 SIG)" + edge + terminals + ")", "aliases.kicad_pcb");
    const auto model = make_native_board_for_routing(std::move(source));
    const auto result = route(model);
    std::ostringstream ses;
    write_ses(ses, model.board, result, "aliases", model.board.name);
    CHECK_THAT(ses.str(), ContainsSubstring("(wire (path top_cu"));
    auto pcb = read_kicad_pcb(write_routed_kicad_pcb(model.board, result, model.pcb, true));
    REQUIRE_FALSE(pcb.segments.empty());
    CHECK(pcb.segments.front().layer == "F.Cu");
}

TEST_CASE("Copper graphics require net clearance even inside a temporary zone", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
      (zone (uuid abc) (name "kr_tmp_keepout:abc") (layer F.Cu)
        (keepout (tracks not_allowed) (vias not_allowed))
        (polygon (pts (xy 5 5) (xy 7 5) (xy 6 7))))
      (zone (uuid real) (name "kr_tmp_keepout:other") (layer B.Cu)
        (keepout (tracks not_allowed)) (polygon (pts (xy 5 5) (xy 7 5) (xy 6 7)))))"));
    REQUIRE(model.board.keepouts.size() == 2);
    CHECK(model.board.keepouts[0].source == Keepout::Source::Other);
    CHECK(model.board.keepouts[1].source == Keepout::Source::RuleArea);
}

TEST_CASE("Native outlines close at ten microns and locate a larger break", "[native_board]") {
    const auto outline = [](const std::string& gap) {
        return input(terminals + R"(
            (gr_line (start 0 0) (end 24 0) (layer Edge.Cuts))
            (gr_line (start 24 0) (end 24 16) (layer Edge.Cuts))
            (gr_line (start 24 16) (end 0 16) (layer Edge.Cuts))
            (gr_line (start 0 16) (end 0 )" + gap + ") (layer Edge.Cuts))");
    };
    route(make_native_board_for_routing(outline("0.01")));
    CHECK_THROWS_WITH(make_native_board_for_routing(outline("0.010001")),
                      ContainsSubstring("Open Edge.Cuts near (0, 0) mm"));
}

TEST_CASE("Native class members override old patterns and retain assignments", "[native_board]") {
    const auto rules = parse_kicad_project_rules(R"({"net_settings":{
        "meta":{"version":2},
        "classes":[{"name":"Default"},{"name":"Wide","nets":["SIG"],"track_width":0.4,"clearance":0.35},
                   {"name":"Other","track_width":0.3}],
        "netclass_assignments":{"SIG":["Other"]},
        "netclass_patterns":[{"pattern":"S*","netclass":"Default"}]}})");
    const auto model = make_native_board_for_routing(input(edge + terminals), rules);
    const auto& net = model.board.nets.at(0);
    CHECK(net.class_name == "Wide,Other");
    CHECK(net.width == 400);
    CHECK(net.clearance == 350);
}

TEST_CASE("Native pad openings follow pad, footprint and board margins on each face", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
        (setup (pad_to_mask_clearance 0.2) (solder_mask_to_copper_clearance 0.05)
               (solder_mask_min_width 0.1) (tenting front))
        (footprint X (at 8 8) (layer F.Cu) (solder_mask_margin 0.4)
          (pad 1 thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers *.Cu *.Mask) (net 1))
          (pad 2 smd rect (at 4 0) (size 1 1) (layers F.Cu F.Mask) (solder_mask_margin 0.1) (net 1))
          (pad "" np_thru_hole circle (at 8 0) (size 1 1) (drill 1) (layers *.Cu *.Mask))))"));
    const auto& b = model.board;
    REQUIRE(b.keepouts.size() == 3);
    for (const auto& k : b.keepouts) {
        CHECK(k.kind == Keepout::Kind::Mask);
        if (k.allowed_net < 0) {
            CHECK(k.layer == b.layer_index("B.Cu"));
            CHECK(k.clearance == 0);
            CHECK(k.via_clearance == 600);
        } else {
            CHECK(k.allowed_net == b.net_index("SIG"));
            CHECK(k.clearance == 450);
            CHECK(k.via_clearance == (k.layer == b.layer_index("F.Cu") ? 450 : 700));
        }
    }
}

TEST_CASE("Native mask lines use board expansion on the rotated face", "[native_board]") {
    const std::string setup = edge + terminals +
        "(setup (pad_to_mask_clearance 0.05) (solder_mask_to_copper_clearance 0.015))";
    const std::string fp = "(footprint X (layer B.Cu) (at 10 8 -90) (property Reference X1)";
    const std::string line = R"(
        (fp_line (start 0 0) (end 2 0) (stroke (width 0.2) (type solid)) (layer B.Mask)))";
    const auto model = make_native_board_for_routing(input(setup + fp + line + ")"));
    REQUIRE(model.board.keepouts.size() == 1);
    const auto& mask = model.board.keepouts.front();
    CHECK(mask.layer == model.board.layer_index("B.Cu"));
    CHECK(mask.kind == Keepout::Kind::Mask);
    CHECK(mask.clearance == 65);
    CHECK(mask.via_clearance == 65);
    CHECK(dist_point_shape({10000, -9900}, mask.shape) == 0);
    CHECK(dist_point_shape({11900, -8000}, mask.shape) > 1700);
    const auto* saved = model.pcb.root.find_all("footprint").at(1)->find("fp_line");
    REQUIRE(saved);
    CHECK_FALSE(saved->find("solder_mask_margin"));
    const auto override_model = make_native_board_for_routing(input(
        setup + fp + line.substr(0, line.size() - 1) + "(solder_mask_margin 0.02)))"));
    REQUIRE(override_model.board.keepouts.size() == 1);
    CHECK(override_model.board.keepouts.front().clearance == 35);
    const auto allowed = make_native_board_for_routing(input(
        setup + fp + "(attr allow_soldermask_bridges)" + line + ")"));
    CHECK(allowed.board.keepouts.empty());
}

TEST_CASE("Native unnamed and repeated footprints keep every terminal", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
        (footprint P (layer F.Cu) (at 4 8)
          (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu) (net 1)))
        (footprint P (layer F.Cu) (at 8 8)
          (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu) (net 1)))
        (footprint P (layer F.Cu) (at 12 8) (property Reference P1)
          (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu) (net 1)))
        (footprint P (layer F.Cu) (at 16 8) (property Reference P1)
          (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu) (net 1))))"));
    const auto& b = model.board;
    REQUIRE(b.pads.size() == 4);
    CHECK(b.nets.at(b.net_index("SIG")).pads.size() == 4);
    const auto result = route_board(b, model.options());
    CHECK(result.connections_routed == 3);
    CHECK(verify_routes(b, result, model.options()).empty());
    CHECK(krtest::copper_connected(b, result, b.net_index("SIG"), true));
}

TEST_CASE("Only the exposed net can enter a matched temporary mask stroke", "[native_board]") {
    const std::string stroke = R"(
      (gr_line (start 4 8) (end 5 8) (stroke (width 0.02) (type default)) (layer F.Mask))
      (zone (uuid abc) (name "kr_tmp_keepout:abc") (layer F.Cu)
        (keepout (tracks not_allowed) (vias not_allowed))
        (polygon (pts (xy 3.99 7.995858) (xy 3.995858 7.99) (xy 5.004142 7.99) (xy 5.01 7.995858)
                      (xy 5.01 8.004142) (xy 5.004142 8.01) (xy 3.995858 8.01) (xy 3.99 8.004142)))))";
    const auto model = make_native_board_for_routing(input(
        edge + "(setup (solder_mask_to_copper_clearance 0.035))" + terminals + stroke));
    REQUIRE(model.board.keepouts.size() == 1);
    const auto& k = model.board.keepouts.front();
    CHECK(k.kind == Keepout::Kind::Mask);
    CHECK(k.allowed_net == model.board.net_index("SIG"));
    CHECK(k.clearance == 35);
    CHECK(k.via_clearance == 35);
    CHECK_FALSE(model.engine);
    route(model);

    auto closed = [&](const std::string& records) {
        const auto m = make_native_board_for_routing(input(edge + terminals + records));
        REQUIRE(m.board.keepouts.size() == 1);
        CHECK(m.board.keepouts.front().kind == Keepout::Kind::All);
        CHECK(m.board.keepouts.front().allowed_net == -1);
    };
    closed("(setup (tenting back))" + stroke);
    closed("(net 2 OTHER) (segment (start 5 8) (end 6 8) (width 0.2) (layer F.Cu) (net 2))" + stroke);
    auto other = stroke;
    other.replace(other.find("F.Mask"), 6, "B.Mask");
    closed(other);
    other = stroke;
    other.replace(other.find("3.99 "), 4, "3.89");
    closed(other);
}

TEST_CASE("A mask polygon can change its start and winding but cannot grant access twice", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + terminals + R"(
      (gr_poly (pts (xy 4 7) (xy 6 7) (xy 6 9) (xy 4 9)) (width 0) (fill yes) (layer F.Mask))
      (zone (uuid x) (name "kr_tmp_keepout:x") (layer F.Cu)
        (keepout (tracks not_allowed) (vias not_allowed))
        (polygon (pts (xy 6 9) (xy 6 7) (xy 4 7) (xy 4 9))))
      (zone (uuid y) (name "kr_tmp_keepout:y") (layer F.Cu)
        (keepout (tracks not_allowed) (vias not_allowed))
        (polygon (pts (xy 4 7) (xy 6 7) (xy 6 9) (xy 4 9)))))"));
    REQUIRE(model.board.keepouts.size() == 2);
    CHECK(model.board.keepouts[0].kind == Keepout::Kind::Mask);
    CHECK(model.board.keepouts[1].kind == Keepout::Kind::All);
}

TEST_CASE("A ring on the mask has a bridge across the temporary polygon", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + terminals + R"(
      (gr_circle (center 4 8) (end 4.008 8) (stroke (width 0.004) (type default)) (fill no) (layer F.Mask))
      (zone (uuid ring) (name "kr_tmp_keepout:ring") (layer F.Cu)
        (keepout (tracks not_allowed) (vias not_allowed))
        (polygon (pts (xy 3.99 7.995858) (xy 3.995858 7.99) (xy 4.004142 7.99) (xy 4.01 7.995858)
                      (xy 4.01 8.004142) (xy 4.004142 8.01) (xy 3.995858 8.01) (xy 3.99 8.004142)
                      (xy 3.99 8.002) (xy 3.994 8) (xy 4 8.006) (xy 4.006 8) (xy 4 7.994)
                      (xy 3.994 8) (xy 3.99 8.002)))))"));
    REQUIRE(model.board.keepouts.size() == 1);
    const auto& k = model.board.keepouts.front();
    CHECK(k.kind == Keepout::Kind::Mask);
    CHECK(k.allowed_net == model.board.net_index("SIG"));
    CHECK_FALSE(point_in_shape({4000, -8000}, k.shape));
}

TEST_CASE("Native copper drawings and a zone with no net are obstacles", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
      (gr_line (start 1 5) (end 8 5) (width 0.4) (layer B.Cu))
      (footprint X (at 10 10) (property Reference U2)
        (fp_poly (pts (xy 0 0) (xy 1 0) (xy 0 1)) (layer F.Cu) (fill yes)))
      (zone (layer B.Cu) (polygon (pts (xy 5 5) (xy 7 5) (xy 6 7)))))"));
    const auto& b = model.board;
    REQUIRE(b.keepouts.size() == 3);
    CHECK(b.keepouts.front().shape.r == 200);
    CHECK(b.keepouts[1].shape.pts.front().y == -10000);
    CHECK(b.keepouts.back().layer == 1);
    CHECK(b.planes.empty());
}

TEST_CASE("Bare boards enclose rotated copper text and refuse unknown fonts", "[native_board]") {
    const auto model = make_native_board_for_routing(input(edge + R"(
      (gr_text "ABC" (at 6 8 90) (layer F.Cu) (effects (font (size 1 1) (thickness 0.1))))
      (footprint X (at 12 6 90) (layer F.Cu)
        (fp_text user "1\n2" (at 2 0 unlocked) (layer B.Cu)
          (effects (font (size 1 1) (thickness 0.1)) (justify left top mirror)))))"));
    const auto& b = model.board;
    REQUIRE(b.keepouts.size() == 2);
    CHECK(b.warnings.size() == 2);
    CHECK(dist_point_shape({6000, -10500}, b.keepouts[0].shape) == 0);
    CHECK(dist_point_shape({8500, -8000}, b.keepouts[0].shape) > 1000);
    CHECK(dist_point_shape({12000, -4000}, b.keepouts[1].shape) == 0);
    CHECK_THROWS_WITH(make_native_board_for_routing(input(edge + R"(
        (gr_text "A" (at 6 8) (layer F.Cu) (effects (font (face Unknown) (size 1 1)))))")),
        ContainsSubstring("Unsupported copper text"));
}

TEST_CASE("Native pads need a layer and a connected pad needs copper", "[native_board]") {
    for (const auto* layers : {"(layers)", "(layers F.Paste)"}) {
        const std::string pad = "(footprint P (at 1 1) (pad 1 smd rect (at 0 0) (size 1 1) (net 1) ";
        CHECK_THROWS_WITH(make_native_board_for_routing(input(edge + pad + layers + "))")),
                          ContainsSubstring("preflight.stack"));
    }
}

TEST_CASE("Native padstack uses different shapes on inner and outer layers", "[native_board]") {
    auto source = read_kicad_input(R"((kicad_pcb (version 20260206)
      (layers (0 F.Cu signal) (2 B.Cu signal) (4 In1.Cu power) (6 In2.Cu signal))
      (gr_rect (start 0 0) (end 10 10) (layer Edge.Cuts))
      (footprint P (at 5 5) (layer F.Cu)
        (pad 1 thru_hole circle (at 0 0) (size 1 1) (drill 0.4) (layers *.Cu) (net "SIG")
          (padstack (mode front_inner_back)
            (layer Inner (shape oval) (size 2 1) (offset 0.2 0))
            (layer B.Cu (shape roundrect) (size 2 2) (roundrect_rratio 0.2)))))
      (via micro (at 2 2) (layers In1.Cu F.Cu) (size 0.3) (drill 0.15) (net "SIG"))))", "stack");
    const auto model = make_native_board_for_routing(std::move(source));
    const auto& b = model.board;
    REQUIRE(b.layers.size() == 4);
    CHECK(b.layers[1].power);
    REQUIRE(b.pads.size() == 1);
    const auto& copper = b.pads[0].copper;
    REQUIRE(copper.size() == 4);
    CHECK(copper[0].shape.r == 500);
    CHECK(copper[1].shape.bbox().x1 == 6200);
    CHECK(copper[2].shape.kind == Shape::Kind::Capsule);
    CHECK(copper[3].shape.kind == Shape::Kind::Polygon);
    CHECK(copper[3].shape.bbox().x1 == 6000);
    CHECK_FALSE(point_in_shape({5999, -5999}, copper[3].shape));
    REQUIRE(b.fixed_vias.size() == 1);
    CHECK(b.fixed_vias[0].kind == ViaKind::Micro);
    CHECK(b.fixed_vias[0].layer_from == 0);
    CHECK(b.fixed_vias[0].layer_to == 1);
}

TEST_CASE("Native routing refuses an unknown land and an invalid via", "[native_board]") {
    auto pad = [](const std::string& stack) {
        return input(edge + "(footprint X (at 5 5) (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu)"
                     " (padstack " + stack + ")))");
    };
    CHECK_THROWS_WITH(make_native_board_for_routing(pad("(mode bad)")), ContainsSubstring("mode"));
    CHECK_THROWS_WITH(make_native_board_for_routing(pad("(mode custom) (layer Fiction (size 1 1))")),
                      ContainsSubstring("layer"));
    CHECK_THROWS_WITH(make_native_board_for_routing(pad("(mode custom) (layer F.Cu)")),
                      ContainsSubstring("land"));
    CHECK_THROWS_WITH(make_native_board_for_routing(pad("(mode custom) (layer F.Cu (size -1 1))")),
                      ContainsSubstring("Unsupported pad"));
    KiCadDesignRules rules;
    rules.board_rules.min_via_drill_um = 800;
    CHECK_THROWS_WITH(make_native_board_for_routing(input(edge), rules), ContainsSubstring("via"));
}

TEST_CASE("CLI routes native .kicad_pcb directly without DSN input", "[native_board]") {
    namespace fs = std::filesystem;
    static std::atomic<std::uint64_t> seq{0};
#ifdef _WIN32
    const int pid = _getpid();
#else
    const int pid = static_cast<int>(getpid());
#endif
    const fs::path dir = fs::temp_directory_path() /
        ("kr-native-cli-" + std::to_string(pid) + "-" + std::to_string(++seq) + "-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};
    const fs::path pcb_in = dir / "board.kicad_pcb";
    const fs::path pcb_out = dir / "board.routed.kicad_pcb";
    const fs::path ses_out = dir / "board.ses";
    const fs::path rep_out = dir / "report.json";
    const std::string pcb_text =
        "(kicad_pcb (version 20260206) (layers (0 F.Cu signal) (2 B.Cu signal)) (net 1 SIG) " +
        edge + terminals + ")";
    {
        std::ofstream out(pcb_in, std::ios::binary);
        out << pcb_text;
        REQUIRE(out.good());
    }

    SECTION("Project severity controls both pads and graphics without editing the board") {
        const auto text = edge + terminals + R"(
            (footprint M (layer F.Cu) (at 4 8)
              (fp_line (start 0 0) (end 2 0) (stroke (width 0.1) (type default)) (layer F.Mask)))
            (footprint P (layer F.Cu) (at 12 4)
              (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 1))))";
        std::ofstream(pcb_in) << "(kicad_pcb (version 20260206) (layers (0 F.Cu signal) (2 B.Cu signal))"
                              << " (net 1 SIG)" << text << ")";
        for (const std::string severity : {"ignore", "warning", "error"}) {
            std::ofstream(dir / "board.kicad_pro")
                << R"({"board":{"design_settings":{"rules":{"solder_mask_to_copper_clearance":0.3},)"
                << R"("rule_severities":{"solder_mask_bridge":")" << severity << R"("}}}})";
            const auto m = load_native_board_for_routing(pcb_in.string());
            CHECK(m.pcb.root.find("footprint") != nullptr);
            CHECK(m.pcb.root.find_all("footprint").at(1)->find("fp_line") != nullptr);
            if (severity == "ignore") {
                CHECK(m.board.keepouts.empty());
            } else {
                REQUIRE(m.board.keepouts.size() == 2);
                for (const auto& k : m.board.keepouts) {
                    CHECK(k.clearance == 300);
                    CHECK(k.allowed_net == m.board.net_index("SIG"));
                }
            }
        }
        return;
    }

    // Quick Route exact argument shape: --pcb-in --pcb-out --autoroute --progress (no --input/--output).
    std::ostringstream out, err;
    const int rc = run_cli({"--pcb-in", pcb_in.string(), "--pcb-out", pcb_out.string(),
                            "--autoroute", "--progress", "--report", rep_out.string(), "--threads", "1"},
                           out, err);
    INFO(err.str());
    REQUIRE(rc == kExitOk);
    REQUIRE(fs::exists(pcb_out));
    REQUIRE(fs::exists(rep_out));
    CHECK(err.str().find("\"progress\"") != std::string::npos);
    const auto routed = read_kicad_pcb(read_file(pcb_out.string()));
    REQUIRE_FALSE(routed.segments.empty());
    CHECK(routed.segments.front().net_name == "SIG");
    CHECK(read_file(pcb_in.string()) == pcb_text);

    // Direct non-autoroute native route with --require-complete (without --output and with optional --output).
    out.str("");
    err.str("");
    const fs::path pcb_out_only = dir / "board_only.routed.kicad_pcb";
    const int rc_only = run_cli({"--pcb-in", pcb_in.string(), "--pcb-out", pcb_out_only.string(),
                                 "--require-complete", "--threads", "1"},
                                out, err);
    INFO(err.str());
    REQUIRE(rc_only == kExitOk);
    CHECK(fs::exists(pcb_out_only));

    out.str("");
    err.str("");
    const fs::path pcb_out2 = dir / "board2.routed.kicad_pcb";
    const int rc2 = run_cli({"--pcb-in", pcb_in.string(), "--pcb-out", pcb_out2.string(),
                             "--output", ses_out.string(), "--require-complete", "--threads", "1"},
                            out, err);
    INFO(err.str());
    REQUIRE(rc2 == kExitOk);
    CHECK(fs::exists(pcb_out2));
    CHECK(fs::exists(ses_out));

    // GUI option validation accepts native --pcb-in + --pcb-out without DSN warnings.
    GuiOptionState gui_state;
    gui_state.set_string("pcb_in", pcb_in.string());
    gui_state.set_string("pcb_out", pcb_out.string());
    CHECK(gui_validate_state(gui_state).empty());

    // Rejects overwriting --pcb-in and rejects invalid native board input.
    out.str("");
    err.str("");
    CHECK(run_cli({"--pcb-in", pcb_in.string(), "--pcb-out", pcb_in.string()}, out, err) == kExitUsage);
    const fs::path bad_pcb = dir / "bad.kicad_pcb";
    {
        std::ofstream f(bad_pcb, std::ios::binary);
        f << "(kicad_pcb (version 20260206) (layers (0 F.Cu signal)) (net 1 SIG))";
    }
    out.str("");
    err.str("");
    CHECK(run_cli({"--pcb-in", bad_pcb.string(), "--pcb-out", (dir / "bad.routed.kicad_pcb").string()},
                  out, err) != kExitOk);
}
}  // namespace
