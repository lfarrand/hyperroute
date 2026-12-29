// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "kr/audit_report.hpp"
#include "kr/panel.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placer.hpp"

using namespace kr;

namespace {

// The connector body extends 2 mm beyond the right edge. Its courtyard does not.
KiCadPcb connector_board() {
    return read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user)
              (47 "F.CrtYd" user) (49 "F.Fab" user))
      (net 0 "") (net 1 "SIG")
      (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
      (footprint "Connector" (layer "F.Cu") (at 19 5)
        (property "Reference" "J1")
        (fp_rect (start -1 -1) (end 3 1) (layer "F.Fab"))
        (fp_rect (start -1 -1) (end 0.6 1) (layer "F.CrtYd"))
        (pad "1" smd rect (at 0.5 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "SIG")))
      (segment (start 18 8) (end 19.55 8) (width 0.2) (layer "B.Cu") (net 1))
      (via (at 15 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
    ))");
}

// Three sides of J3 extend past the edge. The circle is a small mark inside the body.
KiCadPcb open_connector(std::string_view layer, bool mark, bool rotated = false) {
    const bool back = layer.starts_with("B.");
    std::string s = R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user)
              (46 "B.CrtYd" user) (47 "F.CrtYd" user) (48 "B.Fab" user) (49 "F.Fab" user))
      (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
      (footprint "Connector" (layer )";
    s += back ? "\"B.Cu\")" : "\"F.Cu\")";
    s += rotated ? " (at 19 5 90)" : " (at 19 5)";
    s += R"((property "Reference" "J3"))";
    const std::string end = " (layer \"" + std::string(layer) + "\"))";
    s += "(fp_line (start -1 -1) (end 3 -1)" + end;
    s += "(fp_line (start 3 -1) (end 3 1)" + end;
    s += "(fp_line (start 3 1) (end -1 1)" + end;
    if (mark) s += "(fp_circle (center -0.5 0) (end -0.4 0)" + end;
    return read_kicad_pcb(s + "))");
}

PanelProfile panel() {
    PanelProfile p;
    p.separation = PanelVScore{{{20000, 0, 20000, 10000}}, 350, 800};
    p.rails_um = {{21500, 3500, 26500, 4800}};
    p.neighbours_um = {{21000, 5500, 41000, 15500}};
    p.fiducials = {{{15400, 5000}, 150}};
    return p;
}

bool hit(const PanelAuditReport& r, std::string_view feature, std::string_view kind) {
    return std::any_of(r.conflicts.begin(), r.conflicts.end(), [&](const auto& f) {
        return f.feature == feature && f.kind == kind;
    });
}

}  // namespace

TEST_CASE("A small closed mark cannot hide open connector edges", "[panel][panel_open]") {
    for (const char* layer : {"F.Fab", "B.Fab", "F.CrtYd", "B.CrtYd"}) {
        for (bool rotated : {false, true}) {
            CAPTURE(layer, rotated);
            auto p = panel();
            if (rotated) {
                p.separation = PanelVScore{{{0, 3000, 20000, 3000}}, 350, 800};
                p.rails_um = {{17500, 1000, 18500, 2500}};
                p.neighbours_um = {{19500, 1000, 21000, 2500}};
            }
            const auto plain = audit_panel(open_connector(layer, false, rotated), p);
            const auto marked = audit_panel(open_connector(layer, true, rotated), p);
            const auto kind = std::string_view(layer).ends_with("Fab") ? "body" : "courtyard";
            for (const char* feature : {"v_score[0]", "rail[0]", "neighbour[0]"}) {
                CAPTURE(feature);
                CHECK(hit(plain, feature, kind));
                CHECK(hit(marked, feature, kind));
            }
            CHECK(marked.conflicts.size() == 3);
        }
    }
}

TEST_CASE("Closed fabrication shapes keep the gap between them", "[panel][panel_open]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user) (49 "F.Fab" user))
      (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
      (footprint "Connector" (layer "F.Cu") (at 19 5)
        (property "Reference" "J3")
        (fp_rect (start -1 -1) (end -0.5 1) (layer "F.Fab"))
        (fp_rect (start 2 -1) (end 3 1) (layer "F.Fab")))
    ))");
    const auto audit = audit_panel(pcb, panel());
    CHECK_FALSE(hit(audit, "v_score[0]", "body"));
    CHECK(hit(audit, "rail[0]", "body"));
    CHECK(hit(audit, "neighbour[0]", "body"));
}

TEST_CASE("Panel reports keep all three J3 conflicts and apply only the part gap", "[panel][panel_open]") {
    const auto pcb = open_connector("F.Fab", true);
    BoardAuditOptions opts;
    opts.panel_profile = panel();
    UnifiedAuditResult result;
    result.board_audit = audit_board(pcb, nullptr, opts);
    const auto board_json = format_board_audit_json(result.board_audit);
    const auto json = format_unified_audit_json(result);
    const auto html = render_unified_audit_html(result);
    for (const std::string feature : {"v_score[0]", "rail[0]", "neighbour[0]"}) {
        const auto expected = "\"feature\":\"" + feature + "\",\"object\":\"J3\",\"kind\":\"body\"";
        CHECK(board_json.find(expected) != std::string::npos);
        CHECK(json.find(expected) != std::string::npos);
        CHECK(html.find(feature + " touches body J3") != std::string::npos);
    }
    PanelProfile p;
    p.separation = PanelTabs{{{20000, 6200, 21000, 6500}}, 50, 250};
    CHECK(hit(audit_panel(pcb, p), "tab[0]", "body"));
    p.separation = PanelTabs{{{20000, 6200, 21000, 6500}}, 250, 50};
    CHECK(audit_panel(pcb, p).conflicts.empty());
}

TEST_CASE("A fixed-pitch row respects the open fabrication outline of J3", "[panel][panel_open]") {
    const auto pcb = open_connector("F.Fab", true);
    auto b = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
    REQUIRE(b.parts.size() == 1);
    b.parts.emplace_back().ref = "R1";
    ResolvedChannelArray row;
    row.requested_origin_um = Vec2{19000, -5000};
    row.slots.emplace_back().ref = "J3";
    auto& r = row.slots.emplace_back();
    r.ref = "R1";
    r.local_slot_offset_um = {-4000, 0};
    REQUIRE(legalize_hard_channel_array(b, {}, {}, row, {}));
    CHECK(row.resolved_origin_um.x == 19000);
    PanelProfile p;
    p.separation = PanelTabs{{{20000, 0, 21000, 500}}, 50, 50};
    p.rails_um = {{21500, 0, 26500, 10000}};
    CHECK(hit(audit_panel(pcb, p), "rail[0]", "body"));
    add_panel_keepouts(b, p);
    REQUIRE(legalize_hard_channel_array(b, {}, {}, row, {}));
    CHECK(row.resolved_origin_um.x < 18500);
    CHECK(b.parts[0].pos_um.x - b.parts[1].pos_um.x == 4000);
    CHECK(verify_placement_legality(b).ok);
}

TEST_CASE("The same connector clears a remote tab but crosses a score line", "[panel]") {
    const auto pcb = connector_board();
    auto p = panel();
    const auto score = panel_keepouts(p);
    REQUIRE(score.size() == 4);
    CHECK(score[0].copper_um.x0 == 19650);
    CHECK(score[0].parts_um.x0 == 19200);
    const auto r = audit_panel(pcb, p);
    CHECK(r.unchecked.empty());
    REQUIRE(r.conflicts.size() == 6);
    CHECK(hit(r, "v_score[0]", "body"));
    CHECK(hit(r, "v_score[0]", "pad"));
    CHECK(hit(r, "v_score[0]", "track"));  // The end cap touches the keepout.
    CHECK(hit(r, "rail[0]", "body"));
    CHECK(hit(r, "neighbour[0]", "body"));
    CHECK(hit(r, "fiducial[0]", "via"));

    p.separation = PanelTabs{{{20000, 7500, 21000, 8500}}, 200, 500};
    const auto tabs = panel_keepouts(p);
    CHECK(tabs[0].copper_um.x0 == 19800);
    CHECK(tabs[0].parts_um.y0 == 7000);
    const auto t = audit_panel(pcb, p);
    CHECK(t.conflicts.size() == 3);
    CHECK_FALSE(hit(t, "tab[0]", "body"));
    CHECK_FALSE(hit(t, "tab[0]", "track"));
    std::get<PanelTabs>(p.separation).tabs_um.push_back({20000, 5000, 21000, 5500});
    const auto moved = audit_panel(pcb, p);
    CHECK(hit(moved, "tab[1]", "body"));
    CHECK_FALSE(hit(moved, "tab[1]", "pad"));
}

TEST_CASE("The part gap and the copper gap are independent on the same tab", "[panel]") {
    const auto pcb = connector_board();
    PanelProfile p;
    p.separation = PanelTabs{{{20000, 6200, 21000, 6500}}, 50, 250};
    const auto body_only = audit_panel(pcb, p);
    REQUIRE(body_only.conflicts.size() == 1);
    CHECK(hit(body_only, "tab[0]", "body"));
    p.separation = PanelTabs{{{20000, 6200, 21000, 6500}}, 1600, 50};
    const auto copper_only = audit_panel(pcb, p);
    REQUIRE(copper_only.conflicts.size() == 2);
    CHECK(hit(copper_only, "tab[0]", "pad"));
    CHECK(hit(copper_only, "tab[0]", "track"));
    p.separation = PanelTabs{{{20000, 6200, 21000, 6500}}, 50, 50};
    CHECK(audit_panel(pcb, p).conflicts.empty());
}

TEST_CASE("Panel reservations use engine coordinates and retain other obstacles", "[panel]") {
    auto p = panel();
    PlacerBoard placement;
    placement.outline_um = {{0, 0}, {20000, 0}, {20000, -10000}, {0, -10000}};
    PlacerPart j;
    j.ref = "J1";
    j.pos_um = {19000, -5000};
    j.local_body_um = {-1000, -1000, 3000, 1000};
    j.local_copper_um = {300, -200, 700, 200};
    placement.parts.push_back(j);
    CHECK(verify_placement_legality(placement).keepout_collision_count == 0);
    add_panel_keepouts(placement, p);
    CHECK(placement.keepouts.size() == 8);
    const auto report = verify_placement_legality(placement);
    CHECK(report.keepout_collision_count == 4);
    CHECK(std::any_of(report.violations.begin(), report.violations.end(), [](const auto& v) {
        return v.part_b == "rail[0] body";
    }));
    const auto original = placement;
    REQUIRE(legalize_placement(placement, {}, {}, original));
    CHECK(verify_placement_legality(placement).ok);
    placement.parts[0].pos_um = {8000, -5000};
    CHECK(verify_placement_legality(placement).keepout_collision_count == 0);

    Board board;
    board.keepouts.emplace_back().name = "original";
    add_panel_keepouts(board, p);
    REQUIRE(board.keepouts.size() == 5);
    CHECK(board.keepouts.front().name == "original");
    const auto& score = board.keepouts[1];
    CHECK(score.kind == Keepout::Kind::All);
    CHECK(score.layer == -1);
    CHECK(score.allowed_net == -1);
    CHECK(point_in_shape({19700, -5000}, score.shape));
    CHECK_FALSE(point_in_shape({19400, -5000}, score.shape));
    CHECK(point_in_shape({15400, -5000}, board.keepouts.back().shape));
}

TEST_CASE("A fixed-pitch array moves when only the connector body touches a rail", "[panel]") {
    PlacerBoard b;
    b.outline_um = {{0, 0}, {20000, 0}, {20000, -10000}, {0, -10000}};
    auto& j = b.parts.emplace_back();
    j.ref = "J1";
    j.local_body_um = {-500, -500, 3000, 500};
    b.parts.emplace_back().ref = "R1";
    ResolvedChannelArray row;
    row.requested_origin_um = Vec2{19000, -5000};
    row.slots.emplace_back().ref = "J1";
    auto& r = row.slots.emplace_back();
    r.ref = "R1";
    r.local_slot_offset_um = {-4000, 0};
    REQUIRE(legalize_hard_channel_array(b, {}, {}, row, {}));
    REQUIRE(row.resolved_origin_um.x == 19000);

    PanelProfile p;
    p.separation = PanelTabs{{{20000, 0, 21000, 500}}, 50, 50};
    p.rails_um = {{21500, 0, 26500, 10000}};
    add_panel_keepouts(b, p);
    REQUIRE(legalize_hard_channel_array(b, {}, {}, row, {}));
    CHECK(row.resolved_origin_um.x < 18500);
    CHECK(b.parts[0].pos_um.x - b.parts[1].pos_um.x == 4000);
    CHECK(verify_placement_legality(b).ok);
}

TEST_CASE("The route verifier rejects a wire through the panel fiducial on either layer", "[panel]") {
    Board board;
    board.layers = {{"F.Cu"}, {"B.Cu"}};
    board.boundaries = {{{0, 0}, {20000, 0}, {20000, -10000}, {0, -10000}}};
    board.nets.emplace_back().name = "SIG";
    RouteResult r;
    r.nets.emplace_back().wires.push_back({0, 100, {{14000, -5000}, {17000, -5000}}});
    REQUIRE(verify_routes(board, r, {}).empty());
    add_panel_keepouts(board, panel());
    CHECK_FALSE(verify_routes(board, r, {}).empty());
    r.nets.front().wires.front().layer = 1;
    CHECK_FALSE(verify_routes(board, r, {}).empty());
    r.nets.front().wires.front().pts = {{14000, -6000}, {17000, -6000}};
    CHECK(verify_routes(board, r, {}).empty());
}

TEST_CASE("A panel audit is optional and reports unsupported geometry", "[panel]") {
    auto pcb = connector_board();
    const auto baseline = format_board_audit_json(audit_board(pcb));
    CHECK(baseline.find("\"panel\"") == std::string::npos);
    BoardAuditOptions options;
    options.panel_profile = panel();
    UnifiedAuditResult result;
    result.board_audit = audit_board(pcb, nullptr, options);
    REQUIRE(result.board_audit.panel);
    CHECK(result.board_audit.panel->conflicts.size() == 6);
    const auto json = format_panel_audit_json(*result.board_audit.panel);
    CHECK(format_board_audit_json(result.board_audit).find(json) != std::string::npos);
    CHECK(format_unified_audit_json(result).find(json) != std::string::npos);
    CHECK(render_unified_audit_html(result).find("rail[0] touches body J1") != std::string::npos);
    result.board_audit.panel.reset();
    CHECK(format_board_audit_json(result.board_audit) == baseline);
    pcb.zones.emplace_back();
    pcb.zones.emplace_back().is_keepout = true;
    auto& zone = pcb.zones.emplace_back();
    zone.filled_polygons.emplace_back().pts_um = {{19000, 1000}, {19900, 1000}, {19900, 2000}};
    auto& arc = pcb.arcs.emplace_back();
    arc.start_um = {19000, 2000};
    arc.mid_um = {19700, 2700};
    arc.end_um = {19000, 3400};
    arc.width_um = 100;
    const auto audit = audit_panel(pcb, panel());
    CHECK(hit(audit, "v_score[0]", "zone"));
    CHECK(hit(audit, "v_score[0]", "arc"));
    REQUIRE(audit.unchecked.size() == 1);
    CHECK(audit.unchecked[0] == "zone[0]");
    result.board_audit.panel = audit;
    CHECK(format_unified_audit_json(result).find("\"unchecked\":[\"zone[0]\"]") != std::string::npos);
    CHECK(render_unified_audit_html(result).find("Not checked zone[0]") != std::string::npos);
}

TEST_CASE("The audit transforms copper drawings and checks the courtyard if the body is absent", "[panel]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user) (46 "B.CrtYd" user))
      (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
      (gr_line (start 15.4 4) (end 15.4 6) (width 0.1) (layer "F.Cu"))
      (footprint "Test" (layer "B.Cu") (at 19 5 90)
        (property "Reference" "J2")
        (fp_rect (start -1 -1) (end 1 4) (layer "B.CrtYd"))
        (fp_line (start 0 1) (end 0 3) (width 0.1) (layer "B.Cu")))
    ))");
    const auto r = audit_panel(pcb, panel());
    CHECK(hit(r, "fiducial[0]", "graphic"));
    CHECK(hit(r, "v_score[0]", "graphic"));
    CHECK(hit(r, "v_score[0]", "courtyard"));
    CHECK_FALSE(hit(r, "v_score[0]", "body"));
}

TEST_CASE("Reject invalid panel geometry before changing either board", "[panel]") {
    CHECK_THROWS_AS(panel_keepouts(PanelProfile{}), std::invalid_argument);
    PanelProfile horizontal;
    horizontal.separation = PanelVScore{{{-2000, -500, 3000, -500}}, 100, 300};
    CHECK(panel_keepouts(horizontal).front().copper_um.y0 == -600);
    std::get<PanelVScore>(horizontal.separation).part_gap_um = 0;
    CHECK_THROWS_AS(panel_keepouts(horizontal), std::invalid_argument);
    auto p = panel();
    std::get<PanelVScore>(p.separation).lines_um[0].x0 = 100;
    CHECK_THROWS_AS(panel_keepouts(p), std::invalid_argument);
    p.separation = PanelTabs{{{20000, 5000, 21000, 5500}}, -1, 100};
    CHECK_THROWS_AS(panel_keepouts(p), std::invalid_argument);
    p.separation = PanelCuttingDisc{{{20000, 0, 20000, 10000}}, 350, 800};
    const auto disc_keepouts = panel_keepouts(p);
    REQUIRE(!disc_keepouts.empty());
    CHECK(disc_keepouts.front().feature == "cutting_disc[0]");
    const auto disc_audit = audit_panel(connector_board(), p);
    CHECK(hit(disc_audit, "cutting_disc[0]", "body"));
    std::get<PanelCuttingDisc>(p.separation).lines_um[0].x0 = 100;
    CHECK_THROWS_AS(panel_keepouts(p), std::invalid_argument);
    p = panel();
    p.fiducials.front().half_width_um = std::numeric_limits<double>::quiet_NaN();
    Board board;
    PlacerBoard placement;
    CHECK_THROWS_AS(add_panel_keepouts(board, p), std::invalid_argument);
    CHECK_THROWS_AS(add_panel_keepouts(placement, p), std::invalid_argument);
    CHECK(board.keepouts.empty());
    CHECK(placement.keepouts.empty());
}

TEST_CASE("Rotated panel bodies must clear adjoining boards and the separation tool", "[panel]") {
    const auto pcb = open_connector("F.Fab", true, true);
    PanelProfile profile;
    profile.rails_um = {{17500, 1000, 18500, 2500}};
    profile.neighbours_um = {{19500, 1000, 21000, 2500}};
    profile.separation = PanelVScore{{{0, 3000, 20000, 3000}}, 350, 800};
    const auto score = audit_panel(pcb, profile);
    CHECK(hit(score, "rail[0]", "body"));
    CHECK(hit(score, "neighbour[0]", "body"));
    CHECK(hit(score, "v_score[0]", "body"));
    profile.separation = PanelTabs{{{17500, 1000, 18500, 2500}}, 350, 800};
    const auto bites = audit_panel(pcb, profile);
    CHECK(hit(bites, "tab[0]", "body"));
    CHECK(format_panel_audit_json(bites) == format_panel_audit_json(audit_panel(pcb, profile)));
}
