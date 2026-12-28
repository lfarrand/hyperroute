// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 305: curved and recessed connector edge placement and blocked mating-face audit.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/connector_edges.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

constexpr double kPi = 3.14159265358979323846;

PlacerPart make_edge_connector(const std::string& ref, double body_w_um, double body_back_um,
                               double body_front_um, Vec2 pos_um, bool locked = false) {
    PlacerPart p;
    p.ref = ref;
    p.footprint = "Connector_USB:USB_C_Receptacle";
    p.value = "USB_C";
    const double hw = 0.5 * body_w_um;
    p.local_courtyard_um = {-body_back_um, -hw, body_front_um, hw};
    p.local_body_um = {-body_back_um, -hw, body_front_um, hw};
    p.local_copper_um = {-850.0, -850.0, 850.0, 850.0};
    p.pos_um = pos_um;
    p.locked = locked;
    p.pins.push_back({"1", "SIG", {-700.0, -500.0}, 150.0, false});
    p.pins.push_back({"2", "GND", {700.0, 500.0}, 150.0, false});
    return p;
}

PlacerPart make_locked_ic(const std::string& ref, double w_um, double h_um, Vec2 pos_um) {
    PlacerPart p;
    p.ref = ref;
    p.footprint = "Package_SO:SOIC-8";
    p.value = "IC";
    p.local_courtyard_um = {-0.5 * w_um, -0.5 * h_um, 0.5 * w_um, 0.5 * h_um};
    p.local_body_um = p.local_courtyard_um;
    p.local_copper_um = {-0.4 * w_um, -0.4 * h_um, 0.4 * w_um, 0.4 * h_um};
    p.pos_um = pos_um;
    p.locked = true;
    p.pins.push_back({"1", "SIG", {-300.0, 0.0}, 150.0, false});
    p.pins.push_back({"2", "GND", {300.0, 0.0}, 150.0, false});
    return p;
}

std::vector<Vec2> make_circle_poly(Vec2 center, double radius, int n = 72) {
    std::vector<Vec2> out;
    out.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double a = (2.0 * kPi * i) / n;
        out.push_back({center.x + radius * std::cos(a), center.y + radius * std::sin(a)});
    }
    return out;
}

// Build a minimal KiCad 10 PCB with custom Edge.Cuts graphics and footprints.
std::string make_kicad_board(const std::string& edge_cuts_sexpr, const std::string& footprints_sexpr) {
    return "(kicad_pcb\n"
           "  (version 20241229)\n"
           "  (generator \"pcbnew\")\n"
           "  (generator_version \"10.0\")\n"
           "  (general (thickness 1.6))\n"
           "  (paper \"A4\")\n"
           "  (layers\n"
           "    (0 \"F.Cu\" signal)\n"
           "    (31 \"B.Cu\" signal)\n"
           "    (44 \"Edge.Cuts\" user)\n"
           "    (46 \"B.CrtYd\" user)\n"
           "    (47 \"F.CrtYd\" user)\n"
           "    (48 \"B.Fab\" user)\n"
           "    (49 \"F.Fab\" user)\n"
           "  )\n"
           "  (net 0 \"\")\n"
           "  (net 1 \"SIG\")\n"
           "  (net 2 \"GND\")\n" +
           edge_cuts_sexpr + footprints_sexpr + ")\n";
}

std::string make_kicad_connector_fp(const std::string& ref, const std::string& fp_name,
                                    double x_mm, double y_mm, double angle_deg,
                                    double body_w_mm, double body_back_mm, double body_front_mm,
                                    bool locked = false, bool dnp = false) {
    const double hw = 0.5 * body_w_mm;
    std::string s = "  (footprint \"" + fp_name + "\" (layer \"F.Cu\") (at " +
                    std::to_string(x_mm) + " " + std::to_string(y_mm) + " " +
                    std::to_string(angle_deg) + ")\n";
    if (locked) s += "    (locked yes)\n";
    if (dnp) s += "    (attr smd dnp)\n";
    s += "    (property \"Reference\" \"" + ref + "\" (at 0 0 0) (layer \"F.SilkS\"))\n"
         "    (property \"Value\" \"USB_C\" (at 0 0 0) (layer \"F.Fab\"))\n"
         "    (fp_rect (start " + std::to_string(-body_back_mm) + " " + std::to_string(-hw) +
         ") (end " + std::to_string(body_front_mm) + " " + std::to_string(hw) +
         ") (stroke (width 0.1) (type solid)) (fill none) (layer \"F.Fab\"))\n"
         "    (fp_rect (start " + std::to_string(-body_back_mm) + " " + std::to_string(-hw) +
         ") (end " + std::to_string(body_front_mm) + " " + std::to_string(hw) +
         ") (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\"))\n"
         "    (pad \"1\" smd rect (at -0.7 -0.5 " + std::to_string(angle_deg) +
         ") (size 0.3 0.3) (layers \"F.Cu\" \"F.Mask\") (net 1 \"SIG\"))\n"
         "    (pad \"2\" smd rect (at 0.7 0.5 " + std::to_string(angle_deg) +
         ") (size 0.3 0.3) (layers \"F.Cu\" \"F.Mask\") (net 2 \"GND\"))\n"
         "  )\n";
    return s;
}

std::string make_kicad_poly_edges(const std::vector<Vec2>& pts_mm) {
    std::string out;
    for (std::size_t i = 0; i < pts_mm.size(); ++i) {
        const Vec2 a = pts_mm[i];
        const Vec2 b = pts_mm[(i + 1) % pts_mm.size()];
        out += "  (gr_line (start " + std::to_string(a.x) + " " + std::to_string(a.y) +
               ") (end " + std::to_string(b.x) + " " + std::to_string(b.y) +
               ") (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    }
    return out;
}

}  // namespace

TEST_CASE("Exact outward normals on circular, convex arc, concave arc, and curved polygon edges",
          "[connector_edges][placer]") {
    const Vec2 center{20000.0, 20000.0};
    const double r = 20000.0;
    const auto circle_poly = make_circle_poly(center, r, 72);

    OutlineArcEdge full_circle;
    full_circle.is_full_circle = true;
    full_circle.center = center;
    full_circle.radius_um = r;

    for (double deg : {0.0, 30.0, 45.0, 120.0, 215.0, 315.0}) {
        const double rad = deg * (kPi / 180.0);
        const Vec2 query{center.x + 12000.0 * std::cos(rad), center.y + 12000.0 * std::sin(rad)};
        const OutlineEdgeContact c =
            nearest_outline_point_and_normal(query, circle_poly, {full_circle});
        REQUIRE(c.valid);
        CHECK(c.on_arc);
        CHECK(c.outward_normal.x == Approx(std::cos(rad)).margin(1e-6));
        CHECK(c.outward_normal.y == Approx(std::sin(rad)).margin(1e-6));
        CHECK(c.outward_angle_deg == Approx(deg).margin(1e-4));
        CHECK(c.distance_um == Approx(8000.0).margin(1e-3));
    }

    SECTION("3-point convex arc gives exact radial outward normal") {
        // Quarter-circle arc on top-right corner of a 40x40 mm board.
        std::vector<Vec2> poly = {{0, 0}, {40000, 0}, {40000, 20000}};
        for (int k = 1; k < 24; ++k) {
            const double a = (0.5 * kPi * k) / 24.0;
            poly.push_back({20000.0 + 20000.0 * std::cos(a), 20000.0 + 20000.0 * std::sin(a)});
        }
        poly.push_back({20000, 40000});
        poly.push_back({0, 40000});

        OutlineArcEdge arc;
        arc.a = {40000.0, 20000.0};
        arc.mid = {20000.0 + 20000.0 * std::cos(0.25 * kPi),
                   20000.0 + 20000.0 * std::sin(0.25 * kPi)};
        arc.b = {20000.0, 40000.0};
        arc.center = {20000.0, 20000.0};
        arc.radius_um = 20000.0;

        const OutlineEdgeContact c = nearest_outline_point_and_normal({32000.0, 32000.0}, poly, {arc});
        REQUIRE(c.valid);
        CHECK(c.on_arc);
        CHECK(c.outward_angle_deg == Approx(45.0).margin(1e-4));
    }

    SECTION("Concave semicircular recess arc points outward into the recess") {
        // 40x40 mm board with a semicircular cutout on the right edge centered at (40000, 20000), R=10000.
        std::vector<Vec2> poly = {{0, 0}, {40000, 0}, {40000, 10000}};
        for (int k = 1; k < 24; ++k) {
            const double a = -0.5 * kPi - (kPi * k) / 24.0;  // -90 deg to -270 deg (left side of circle)
            poly.push_back({40000.0 + 10000.0 * std::cos(a), 20000.0 + 10000.0 * std::sin(a)});
        }
        poly.push_back({40000, 30000});
        poly.push_back({40000, 40000});
        poly.push_back({0, 40000});

        OutlineArcEdge concave;
        concave.a = {40000.0, 10000.0};
        concave.mid = {30000.0, 20000.0};
        concave.b = {40000.0, 30000.0};
        concave.center = {40000.0, 20000.0};
        concave.radius_um = 10000.0;

        const OutlineEdgeContact c =
            nearest_outline_point_and_normal({28000.0, 20000.0}, poly, {concave});
        REQUIRE(c.valid);
        CHECK(c.on_arc);
        // Outward from board interior at (30000, 20000) is +X (into the semicircular recess).
        CHECK(c.outward_normal.x == Approx(1.0).margin(1e-6));
        CHECK(c.outward_normal.y == Approx(0.0).margin(1e-6));
    }

    SECTION("Tessellated circular polygon without explicit arcs still detects curved normal") {
        const OutlineEdgeContact c = nearest_outline_point_and_normal({32000.0, 32000.0}, circle_poly);
        REQUIRE(c.valid);
        CHECK(c.on_arc);
        CHECK(c.outward_angle_deg == Approx(45.0).margin(1.0));
    }
}

TEST_CASE("Fixture 1: Round board places connector on curved edge with outward normal and clean audit",
          "[connector_edges][placer][board_audit]") {
    // Native KiCad round board: gr_circle center (25, 25) mm, radius 20 mm.
    // Locked IC U1 sits in the NE quadrant (KiCad (35, 15) mm -> Y-up (35, -15), relative (+10, +10) = 45 deg).
    const std::string edge_cuts =
        "  (gr_circle (center 25 25) (end 45 25) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    const std::string fps =
        "  (footprint \"Package_SO:SOIC-8\" (layer \"F.Cu\") (at 35 15 0)\n"
        "    (locked yes)\n"
        "    (property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
        "    (property \"Value\" \"IC\" (at 0 0 0) (layer \"F.Fab\"))\n"
        "    (fp_rect (start -1.5 -1.5) (end 1.5 1.5) (stroke (width 0.1) (type solid)) (fill none) (layer \"F.Fab\"))\n"
        "    (fp_rect (start -1.5 -1.5) (end 1.5 1.5) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\"))\n"
        "    (pad \"1\" smd rect (at -0.6 0 0) (size 0.3 0.3) (layers \"F.Cu\" \"F.Mask\") (net 1 \"SIG\"))\n"
        "    (pad \"2\" smd rect (at 0.6 0 0) (size 0.3 0.3) (layers \"F.Cu\" \"F.Mask\") (net 2 \"GND\"))\n"
        "  )\n" +
        make_kicad_connector_fp("J1", "Connector_USB:USB_C_Receptacle", 60.0, 25.0, 0.0,
                                4.0, 1.5, 3.5);
    const std::string pcb_text = make_kicad_board(edge_cuts, fps);
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const PlacementBoard pboard = extract_placement_board(pcb);
    REQUIRE(pboard.has_outline());

    PlacerBoard board = build_placer_board_from_placement(pboard, pcb, nullptr);
    REQUIRE_FALSE(board.outline_arcs_um.empty());

    // Put a target box in the NE quadrant (Y-up: center (25000, -25000), NE = (+10000, +10000) -> (35000, -15000)).
    FloorplanSpec fp;
    FloorplanBlock blk;
    blk.name = "usb_ne";
    blk.refs = {"J1"};
    blk.target_box_um = FloorplanBox{31000.0, -19000.0, 39000.0, -11000.0};
    fp.blocks.push_back(blk);

    PlacerOptions opt;
    opt.mode = PlacerMode::Missing;
    const PlacerResult placed = place_board(board, fp, opt);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    REQUIRE(placed.report.legality.ok);
    REQUIRE(placed.report.connectors.size() == 1);
    CHECK(placed.report.connectors.front().edge == "curved");
    CHECK(placed.report.connectors.front().rotation_reason == "outward");

    const PlacerPart* j1 = nullptr;
    for (const auto& p : placed.board.parts) {
        if (p.ref == "J1") j1 = &p;
    }
    REQUIRE(j1 != nullptr);

    // Verify J1 is aligned with the exact radial outward normal at its placed position on the circle.
    const Vec2 circle_center_yup{25000.0, -25000.0};
    const Vec2 radial = j1->pos_um - circle_center_yup;
    const double radial_deg = std::fmod(std::atan2(radial.y, radial.x) * (180.0 / kPi) + 360.0, 360.0);
    double ang_err = std::abs(j1->angle_deg - radial_deg);
    ang_err = std::min(ang_err, 360.0 - ang_err);
    CHECK(ang_err < 1.5);
    // Verify it is at a non-cardinal NE angle (~45 deg) near U1.
    CHECK(radial_deg > 15.0);
    CHECK(radial_deg < 75.0);

    // Rotating J1 off the outward normal must fail placement legality verification.
    PlacerBoard rotated = placed.board;
    for (auto& p : rotated.parts) {
        if (p.ref == "J1") p.angle_deg = std::fmod(p.angle_deg + 90.0, 360.0);
    }
    CHECK_FALSE(verify_placement_legality(rotated, fp, opt, &board).ok);

    // Write the placed pose back into the KiCad PCB and verify clean mating-access audit.
    PlacementMove mv;
    mv.ref = "J1";
    mv.new_x_um = j1->pos_um.x;
    mv.new_y_um = -j1->pos_um.y;
    mv.new_angle_deg = j1->angle_deg;
    mv.new_side = PlacementSide::Front;
    const auto wb = apply_placement_moves_to_pcb_text(pcb_text, {mv});
    REQUIRE(wb.ok);

    const KiCadPcb placed_pcb = read_kicad_pcb(wb.pcb_text);
    const ConnectorMatingReport cm = audit_connector_mating_access(placed_pcb);
    CHECK(cm.connectors_checked == 1);
    CHECK(cm.passed());
    CHECK(cm.findings.empty());

    // Restricted quarter-turn rotations on a round board choose the closest permitted angle.
    PlacerBoard restricted = board;
    for (auto& p : restricted.parts) {
        if (p.ref == "J1") p.allowed_rotations_deg = {0, 90, 180, 270};
    }
    const PlacerResult restricted_placed = place_board(restricted, fp, opt);
    REQUIRE(restricted_placed.ok);
    const PlacerPart* j1r = nullptr;
    for (const auto& p : restricted_placed.board.parts) {
        if (p.ref == "J1") j1r = &p;
    }
    REQUIRE(j1r != nullptr);
    CHECK((j1r->angle_deg == 0.0 || j1r->angle_deg == 90.0));
}

TEST_CASE("Fixture 2: Wide notch accepts connector facing out with zero blocked mating findings",
          "[connector_edges][placer][board_audit]") {
    // 40x30 mm board with a wide notch on the right edge:
    // Back wall at x = 30 mm for y in [4, 26] mm (opening = 22 mm).
    // Narrow 4 mm ears at y in [0, 4] and [26, 30] mm cannot hold the 5 mm connector.
    PlacerBoard board;
    board.outline_um = {
        {0, 0}, {40000, 0}, {40000, 4000}, {30000, 4000},
        {30000, 26000}, {40000, 26000}, {40000, 30000}, {0, 30000},
    };
    // Connector body width = 5 mm, plug clearance = 2 mm -> required opening = 7 mm < 22 mm.
    board.parts = {
        make_edge_connector("J1", 5000.0, 1500.0, 3500.0, {45000.0, 15000.0}),
        make_locked_ic("U1", 3000.0, 3000.0, {22000.0, 15000.0}),
    };

    FloorplanSpec fp;
    fp.connectors.push_back({"J1", "right", std::nullopt, {}});

    PlacerOptions opt;
    opt.connector_plug_clearance_um = 2000.0;

    const PlacerResult placed = place_board(board, fp, opt);
    INFO(placed.report.to_json());
    REQUIRE(placed.ok);
    REQUIRE(placed.report.legality.ok);
    const auto& j1 = placed.board.parts.front();
    CHECK(j1.angle_deg == Approx(0.0));
    // Seated cleanly at the recessed back wall x = 30000 - 750 - 850 = 28400 um.
    CHECK(j1.pos_um.x == Approx(28400.0).margin(2.0));
    CHECK(j1.pos_um.y > 7500.0);
    CHECK(j1.pos_um.y < 22500.0);

    // Native KiCad board audit of the same wide-notch placement must report zero blocked findings.
    const std::vector<Vec2> notch_mm = {
        {0, 0}, {40, 0}, {40, 4}, {30, 4}, {30, 26}, {40, 26}, {40, 30}, {0, 30},
    };
    const std::string pcb_text = make_kicad_board(
        make_kicad_poly_edges(notch_mm),
        make_kicad_connector_fp("J1", "Connector_USB:USB_C_Receptacle", 28.4, 15.0, 0.0,
                                5.0, 1.5, 3.5, true));
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const ConnectorMatingReport cm = audit_connector_mating_access(pcb);
    CHECK(cm.connectors_checked == 1);
    CHECK(cm.passed());
    CHECK(cm.findings.empty());

    const UnifiedAuditResult ures = run_unified_board_audit(pcb);
    CHECK(ures.board_audit.connector_mating.passed());
    const std::string json = format_unified_audit_json(ures);
    CHECK(json.find("connector.mating_face_blocked") == std::string::npos);
}

TEST_CASE("Fixture 3: Narrow slot is refused by placer and reported by board audit",
          "[connector_edges][placer][board_audit]") {
    // 40x30 mm board with a narrow slot on the right edge:
    // Back wall at x = 30 mm for y in [12.5, 17.5] mm (opening = 5.0 mm).
    // Connector body width = 4.0 mm, plug clearance = 2.0 mm -> required opening = 6.0 mm > 5.0 mm.
    PlacerBoard board;
    board.outline_um = {
        {0, 0}, {40000, 0}, {40000, 12500}, {30000, 12500},
        {30000, 17500}, {40000, 17500}, {40000, 30000}, {0, 30000},
    };
    // Block the protruding outer right ears so only the narrow slot is available on the right side.
    board.keepouts.push_back(PlacerKeepout::from_box("ear_lo", {34000, 0, 40000, 12500}));
    board.keepouts.push_back(PlacerKeepout::from_box("ear_hi", {34000, 17500, 40000, 30000}));
    board.parts = {
        make_edge_connector("J1", 4000.0, 1500.0, 3500.0, {45000.0, 15000.0}),
        make_locked_ic("U1", 3000.0, 3000.0, {22000.0, 15000.0}),
    };

    PlacerOptions opt;
    opt.connector_plug_clearance_um = 2000.0;

    SECTION("Forced right edge refuses to place the connector inside the narrow slot") {
        FloorplanSpec fp;
        fp.connectors.push_back({"J1", "right", std::nullopt, {}});
        const PlacerResult placed = place_board(board, fp, opt);
        CHECK_FALSE(placed.ok);
        CHECK(placed.report.unplaced_parts == std::vector<std::string>{"J1"});
    }

    SECTION("Automatic edge skips the narrow slot and places on an accessible outer edge") {
        FloorplanSpec fp;
        FloorplanBlock blk;
        blk.name = "io";
        blk.refs = {"J1"};
        blk.target_box_um = FloorplanBox{24000.0, 11000.0, 38000.0, 19000.0};
        fp.blocks.push_back(blk);

        const PlacerResult placed = place_board(board, fp, opt);
        INFO(placed.report.to_json());
        REQUIRE(placed.ok);
        REQUIRE(placed.report.legality.ok);
        REQUIRE(placed.report.connectors.size() == 1);
        CHECK(placed.report.connectors.front().edge != "right");
        CHECK(placed.report.connectors.front().reason == "alternate_edge");
    }

    SECTION("Exact boundary tie (opening == body + plug clearance) is refused as not strictly wider") {
        PlacerBoard exact_tie = board;
        exact_tie.outline_um = {
            {0, 0}, {40000, 0}, {40000, 12000}, {30000, 12000},
            {30000, 18000}, {40000, 18000}, {40000, 30000}, {0, 30000},
        };
        exact_tie.keepouts.clear();
        exact_tie.keepouts.push_back(PlacerKeepout::from_box("ear_lo", {34000, 0, 40000, 12000}));
        exact_tie.keepouts.push_back(PlacerKeepout::from_box("ear_hi", {34000, 18000, 40000, 30000}));
        FloorplanSpec fp;
        fp.connectors.push_back({"J1", "right", std::nullopt, {}});
        CHECK_FALSE(place_board(exact_tie, fp, opt).ok);
    }

    SECTION("Locked connector inside the narrow slot triggers blocked mating-face audit finding in JSON and HTML") {
        const std::vector<Vec2> slot_mm = {
            {0, 0}, {40, 0}, {40, 12.5}, {30, 12.5}, {30, 17.5}, {40, 17.5}, {40, 30}, {0, 30},
        };
        const std::string pcb_text = make_kicad_board(
            make_kicad_poly_edges(slot_mm),
            make_kicad_connector_fp("J1", "Connector_USB:USB_C_Receptacle", 28.4, 15.0, 0.0,
                                    4.0, 1.5, 3.5, true));
        const KiCadPcb pcb = read_kicad_pcb(pcb_text);

        const BoardAuditReport ba = audit_board(pcb);
        CHECK(ba.connector_mating.connectors_checked == 1);
        CHECK_FALSE(ba.connector_mating.passed());
        REQUIRE(ba.connector_mating.findings.size() == 1);
        const auto& f = ba.connector_mating.findings.front();
        CHECK(f.reference == "J1");
        CHECK(f.body_width_um == Approx(4000.0).margin(1.0));
        CHECK(f.required_opening_um == Approx(6000.0).margin(1.0));
        CHECK(f.available_opening_um == Approx(5000.0).margin(2.0));
        CHECK(f.blocker_um.has_value());

        const std::string ba_json = format_board_audit_json(ba);
        CHECK_THAT(ba_json, ContainsSubstring("\"connector_mating\""));
        CHECK_THAT(ba_json, ContainsSubstring("connector.mating_face_blocked"));

        const UnifiedAuditResult ures = run_unified_board_audit(pcb);
        const std::string u_json = format_unified_audit_json(ures);
        const std::string u_html = render_unified_audit_html(ures);
        CHECK_THAT(u_json, ContainsSubstring("\"connector_mating\""));
        CHECK_THAT(u_json, ContainsSubstring("connector.mating_face_blocked"));
        CHECK_THAT(u_json, ContainsSubstring("blocked_connector_mating_faces=1"));
        CHECK_THAT(u_html, ContainsSubstring("Connector mating access"));
        CHECK_THAT(u_html, ContainsSubstring("connector.mating_face_blocked"));
    }

    SECTION("Audit skips vertical headers, switches, DNP connectors, and internal connectors") {
        const std::vector<Vec2> slot_mm = {
            {0, 0}, {40, 0}, {40, 12.5}, {30, 12.5}, {30, 17.5}, {40, 17.5}, {40, 30}, {0, 30},
        };
        const std::string fps =
            make_kicad_connector_fp("J1", "Connector_PinHeader_2.54mm:PinHeader_1x02_Vertical",
                                    28.4, 15.0, 0.0, 4.0, 1.5, 3.5, true) +
            make_kicad_connector_fp("J2", "Button_Switch_THT:SW_PUSH",
                                    28.4, 15.0, 0.0, 4.0, 1.5, 3.5, true) +
            make_kicad_connector_fp("J3", "Connector_USB:USB_C_Receptacle",
                                    28.4, 15.0, 0.0, 4.0, 1.5, 3.5, true, /*dnp=*/true) +
            make_kicad_connector_fp("J4", "Connector_USB:USB_C_Receptacle",
                                    10.0, 15.0, 0.0, 4.0, 1.5, 3.5, true);
        const KiCadPcb pcb = read_kicad_pcb(make_kicad_board(make_kicad_poly_edges(slot_mm), fps));
        const ConnectorMatingReport cm = audit_connector_mating_access(pcb);
        CHECK(cm.connectors_checked == 0);
        CHECK(cm.passed());
    }
}
