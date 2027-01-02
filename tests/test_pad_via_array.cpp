// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/current_sizing.hpp"
#include "kr/pad_via_array.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;

namespace {

Shape rotated_rect(Vec2 center, double width_um, double height_um, double deg) {
    const double hw = 0.5 * width_um;
    const double hh = 0.5 * height_um;
    std::vector<Vec2> corners = {
        {-hw, -hh},
        {hw, -hh},
        {hw, hh},
        {-hw, hh},
    };
    std::vector<Vec2> pts;
    pts.reserve(4);
    for (Vec2 c : corners) pts.push_back(center + rotate(c, deg));
    return Shape::polygon(std::move(pts));
}

Shape rotated_chamfered_rect(Vec2 center, double width_um, double height_um, double chamfer_um, double deg) {
    const double hw = 0.5 * width_um;
    const double hh = 0.5 * height_um;
    const double c = chamfer_um;
    std::vector<Vec2> local = {
        {-hw + c, -hh},
        {hw - c, -hh},
        {hw, -hh + c},
        {hw, hh - c},
        {hw - c, hh},
        {-hw + c, hh},
        {-hw, hh - c},
        {-hw, -hh + c},
    };
    std::vector<Vec2> pts;
    pts.reserve(local.size());
    for (Vec2 p : local) pts.push_back(center + rotate(p, deg));
    return Shape::polygon(std::move(pts));
}

KiCadStackup make_four_layer_stackup() {
    KiCadStackup st;
    st.has_stackup = true;
    st.board_thickness_um = 1600.0;
    auto add_cu = [&](int lid, int order, int sidx, const char* name, double th) {
        StackupCopperLayer c;
        c.layer_id = lid;
        c.copper_order = order;
        c.stackup_index = sidx;
        c.canonical_name = name;
        c.type = "copper";
        c.thickness_um = th;
        st.copper_layers.push_back(std::move(c));
    };
    auto add_di = [&](int sidx, const char* name, const char* type, double th, const char* up, const char* lo) {
        StackupDielectricLayer d;
        d.stackup_index = sidx;
        d.name = name;
        d.type = type;
        d.material = "FR4";
        d.thickness_um = th;
        d.epsilon_r = 4.5;
        d.loss_tangent = 0.02;
        d.upper_copper_layer = up;
        d.lower_copper_layer = lo;
        st.dielectrics.push_back(std::move(d));
    };
    add_cu(0, 0, 0, "F.Cu", 35.0);
    add_di(1, "dielectric 1", "prepreg", 200.0, "F.Cu", "In1.Cu");
    add_cu(1, 1, 2, "In1.Cu", 35.0);
    add_di(3, "dielectric 2", "core", 1060.0, "In1.Cu", "In2.Cu");
    add_cu(2, 2, 4, "In2.Cu", 35.0);
    add_di(5, "dielectric 3", "prepreg", 200.0, "In2.Cu", "B.Cu");
    add_cu(31, 3, 6, "B.Cu", 35.0);
    return st;
}

// Synthetic 4-layer board with:
//  - QFN U1 with 0-deg 4.0 x 4.0 mm GND exposed pad on F.Cu
//  - MOSFET Q1 with 45-deg 5.0 x 3.0 mm PWR exposed drain pad on F.Cu
//  - MOSFET Q2 with 90-deg 4.5 x 2.5 mm PWR exposed pad on F.Cu
//  - Inner GND plane on In1.Cu and inner PWR plane on In2.Cu
//  - Signal nets SIG1, SIG2 connecting across the board
Board make_qfn_mosfet_board() {
    Board b;
    b.name = "qfn_mosfet_pad_vias";
    b.resolution_unit = "um";
    b.resolution_value = 10.0;
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.layers = {
        {"F.Cu", false},
        {"In1.Cu", true},
        {"In2.Cu", true},
        {"B.Cu", false},
    };
    b.boundaries.push_back({{0.0, 0.0}, {40000.0, 0.0}, {40000.0, 30000.0}, {0.0, 30000.0}});

    ViaPadstack vp;
    vp.name = "Via[0-3]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.kind = ViaKind::Through;
    vp.layer_from = 0;
    vp.layer_to = 3;
    vp.top = 0;
    vp.bot = 3;
    b.vias.push_back(vp);

    auto add_net = [&](const std::string& name) {
        Net n;
        n.name = name;
        n.width = 250.0;
        n.clearance = 200.0;
        n.via = 0;
        n.class_name = "Default";
        b.nets.push_back(std::move(n));
        return static_cast<int>(b.nets.size() - 1);
    };
    const int n_gnd = add_net("GND");
    const int n_pwr = add_net("PWR");
    const int n_sig1 = add_net("SIG1");
    const int n_sig2 = add_net("SIG2");

    auto add_pad = [&](const std::string& ref, const std::string& pin, int net, Vec2 pos, int layer, Shape shape) {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({layer, std::move(shape)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(p));
        if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
        return idx;
    };

    // U1: 0-deg 4.0 x 4.0 mm GND exposed pad on F.Cu + companion GND pin
    add_pad("U1", "EP", n_gnd, {10000.0, 15000.0}, 0, rotated_rect({10000.0, 15000.0}, 4000.0, 4000.0, 0.0));
    add_pad("C1", "2", n_gnd, {5000.0, 15000.0}, 0, rotated_rect({5000.0, 15000.0}, 1000.0, 1000.0, 0.0));

    // Q1: 45-deg 5.0 x 3.0 mm PWR exposed drain pad on F.Cu
    add_pad("Q1", "D", n_pwr, {21000.0, 15000.0}, 0, rotated_rect({21000.0, 15000.0}, 5000.0, 3000.0, 45.0));
    // Q2: 90-deg 4.5 x 2.5 mm PWR exposed drain pad on F.Cu
    add_pad("Q2", "D", n_pwr, {31000.0, 15000.0}, 0, rotated_rect({31000.0, 15000.0}, 4500.0, 2500.0, 90.0));
    // Companion PWR pad
    add_pad("C2", "1", n_pwr, {36000.0, 15000.0}, 0, rotated_rect({36000.0, 15000.0}, 1000.0, 1000.0, 0.0));

    // Signal nets running above and below the exposed pads
    add_pad("U1", "1", n_sig1, {10000.0, 22000.0}, 0, rotated_rect({10000.0, 22000.0}, 800.0, 800.0, 0.0));
    add_pad("R1", "1", n_sig1, {31000.0, 22000.0}, 0, rotated_rect({31000.0, 22000.0}, 800.0, 800.0, 0.0));

    add_pad("U1", "2", n_sig2, {10000.0, 8000.0}, 0, rotated_rect({10000.0, 8000.0}, 800.0, 800.0, 0.0));
    add_pad("R2", "1", n_sig2, {31000.0, 8000.0}, 0, rotated_rect({31000.0, 8000.0}, 800.0, 800.0, 0.0));

    // Inner continuous GND plane on In1.Cu and PWR plane on In2.Cu
    Plane gnd_plane;
    gnd_plane.net = n_gnd;
    gnd_plane.layer = 1;
    gnd_plane.outline = {{1000.0, 1000.0}, {39000.0, 1000.0}, {39000.0, 29000.0}, {1000.0, 29000.0}};
    b.planes.push_back(std::move(gnd_plane));

    Plane pwr_plane;
    pwr_plane.net = n_pwr;
    pwr_plane.layer = 2;
    pwr_plane.outline = {{1000.0, 1000.0}, {39000.0, 1000.0}, {39000.0, 29000.0}, {1000.0, 29000.0}};
    b.planes.push_back(std::move(pwr_plane));

    return b;
}

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream ss;
    write_ses(ss, b, r, "out.ses", "in.dsn");
    return ss.str();
}

}  // namespace

TEST_CASE("Pad via arrays: 0/45/90 deg rotated exposed pads, strict annular-ring containment, and narrow-pad floor",
          "[pad_via_array]") {
    Board b = make_qfn_mosfet_board();
    // Add a 45-deg narrow pad (4.0 x 1.5 mm) whose AABB exceeds 2.0 mm but true short side is 1.5 mm < 2.0 mm.
    {
        Pad narrow;
        narrow.ref = "U9";
        narrow.pin = "TAB";
        narrow.net = b.net_index("GND");
        narrow.pos = {20000.0, 25000.0};
        narrow.copper.push_back({0, rotated_rect({20000.0, 25000.0}, 4000.0, 1500.0, 45.0)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(narrow));
        b.nets[static_cast<std::size_t>(b.net_index("GND"))].pads.push_back(idx);
    }
    // Check roundrect / chamfered 45-deg principal frame extraction directly.
    {
        const Shape rr = rotated_chamfered_rect({1000.0, 2000.0}, 5000.0, 3000.0, 400.0, 45.0);
        const PadPrincipalFrame f = compute_pad_principal_frame({rr});
        REQUIRE(f.valid);
        CHECK(f.angle_deg == Approx(45.0).margin(1e-3));
        CHECK(f.extent_u_um == Approx(5000.0).margin(1.0));
        CHECK(f.extent_v_um == Approx(3000.0).margin(1.0));
    }

    // Add a 3.8 mm diameter circular pad on GND to test circular pads and corner clipping.
    {
        Pad circ;
        circ.ref = "U8";
        circ.pin = "EP";
        circ.net = b.net_index("GND");
        circ.pos = {20000.0, 5000.0};
        circ.copper.push_back({0, Shape::circle({20000.0, 5000.0}, 1900.0)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(circ));
        b.nets[static_cast<std::size_t>(b.net_index("GND"))].pads.push_back(idx);
    }

    RouterOptions opt;
    opt.threads = 1;
    opt.skip_nets = {"GND", "PWR"};
    opt.stackup = make_four_layer_stackup();
    opt.pad_vias = true;
    opt.pad_via_config.enabled = true;
    opt.pad_via_config.min_short_side_mm = 2.0;
    opt.pad_via_config.pitch_mm = 1.2;

    const RouteResult res = route_board(b, opt);
    REQUIRE(verify_routes(b, res, opt).empty());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (res.nets[ni].fanout) {
            CHECK(res.nets[ni].complete());
        } else {
            CHECK(krtest::copper_connected(b, res, static_cast<int>(ni)));
        }
    }

    REQUIRE(res.pad_vias.enabled);
    REQUIRE(res.pad_vias.disclosure_emitted);
    REQUIRE(res.pad_vias.pads_with_arrays == 4);  // U1-EP (0°), Q1-D (45°), Q2-D (90°), U8-EP (45° chamfered); U9-TAB excluded!

    const auto find_entry = [&](const std::string& ref) -> const PadViaArrayEntry* {
        for (const auto& e : res.pad_vias.arrays) {
            if (e.ref == ref) return &e;
        }
        return nullptr;
    };

    // U9-TAB (4.0 x 1.5 mm @ 45°) must be excluded by the 2.0 mm principal short-side floor.
    CHECK(find_entry("U9") == nullptr);

    const auto* u1 = find_entry("U1");
    REQUIRE(u1 != nullptr);
    CHECK(u1->frame.angle_deg == Approx(0.0).margin(1e-3));
    CHECK(u1->grid_cols == 3);
    CHECK(u1->grid_rows == 3);
    CHECK(u1->placed_vias == 9);
    CHECK(u1->contacted_plane_layers == std::vector<std::string>{"In1.Cu"});

    const auto* q1 = find_entry("Q1");
    REQUIRE(q1 != nullptr);
    CHECK(q1->frame.angle_deg == Approx(45.0).margin(1e-3));
    CHECK(q1->frame.extent_u_um == Approx(5000.0).margin(1.0));
    CHECK(q1->frame.extent_v_um == Approx(3000.0).margin(1.0));
    CHECK(q1->grid_cols == 4);
    CHECK(q1->grid_rows == 2);
    CHECK(q1->placed_vias == 8);
    CHECK(q1->contacted_plane_layers == std::vector<std::string>{"In2.Cu"});

    const auto* q2 = find_entry("Q2");
    REQUIRE(q2 != nullptr);
    CHECK(q2->frame.angle_deg == Approx(90.0).margin(1e-3));
    CHECK(q2->placed_vias == 8);  // 4.5 mm -> 4 cols, 2.5 mm -> 2 rows

    const auto* u8 = find_entry("U8");
    REQUIRE(u8 != nullptr);
    CHECK(u8->rejections.outside_pad_polygon == 4);  // 4 corners of 3x3 grid clipped by 3.8 mm circle
    CHECK(u8->placed_vias == 5);
    CHECK(u8->placed_vias < u8->candidate_sites);

    // Verify EVERY placed via's full annular ring lies strictly inside its host pad polygon/circle.
    for (const auto& e : res.pad_vias.arrays) {
        const Pad& pad = b.pads[static_cast<std::size_t>(e.pad_index)];
        std::vector<Shape> shapes;
        for (const auto& cs : pad.copper) shapes.push_back(cs.shape);
        const double r = 0.5 * e.via_diameter_um;
        for (const Vec2 p : e.via_positions_dsn) {
            CHECK(via_annular_ring_strictly_inside_pad(p, r, 0.0, shapes));
            if (shapes.front().kind == Shape::Kind::Polygon) {
                CHECK(dist_point_polyline_closed(p, shapes.front().pts) >= r + 0.5 - 1e-6);
            } else if (shapes.front().kind == Shape::Kind::Circle) {
                CHECK(norm(p - shapes.front().a) + r + 0.5 <= shapes.front().r + 1e-6);
            }
        }
    }
}

TEST_CASE("Pad via arrays: opposite-side pad, drill/hole-to-hole, keepout, foreign copper, and plane cutout exclusion",
          "[pad_via_array]") {
    Board b = make_qfn_mosfet_board();
    const int n_gnd = b.net_index("GND");
    const int n_sig1 = b.net_index("SIG1");

    // 1. Place a B.Cu foreign pad directly beneath the bottom-left quadrant of U1-EP (10000, 15000).
    {
        Pad opp;
        opp.ref = "U_BOT";
        opp.pin = "1";
        opp.net = n_sig1;
        opp.pos = {8800.0, 13800.0};
        opp.copper.push_back({3, rotated_rect({8800.0, 13800.0}, 1200.0, 1200.0, 0.0)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(opp));
        b.nets[static_cast<std::size_t>(n_sig1)].pads.push_back(idx);
    }
    // 2. Place a B.Cu SAME-net SMD pad directly beneath the top-right quadrant of U1-EP (11200, 16200).
    {
        Pad opp_same;
        opp_same.ref = "C_BOT";
        opp_same.pin = "2";
        opp_same.net = n_gnd;
        opp_same.pos = {11200.0, 16200.0};
        opp_same.copper.push_back({3, rotated_rect({11200.0, 16200.0}, 1000.0, 1000.0, 0.0)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(opp_same));
        b.nets[static_cast<std::size_t>(n_gnd)].pads.push_back(idx);
    }
    // 3. Place an NPTH drill / hole-to-hole obstacle near the center of U1-EP (10000, 15000).
    {
        PadClearance hole_pc;
        hole_pc.uuid = "npth-center";
        hole_pc.net = -1;
        hole_pc.holes.push_back(Shape::circle({10000.0, 15000.0}, 200.0));
        b.pad_clearances.push_back(std::move(hole_pc));
    }
    // 4. Place a Via Keepout on In1.Cu over the top-left corner of U1-EP (8800, 16200).
    {
        Keepout ko;
        ko.kind = Keepout::Kind::Via;
        ko.layer = 1;
        ko.shape = Shape::rect(8300.0, 15700.0, 9300.0, 16700.0);
        b.keepouts.push_back(std::move(ko));
    }
    // 5. Cut a window out of the In2.Cu PWR plane over half of Q1-D (21000, 15000).
    b.planes[1].windows.push_back({
        {21000.0, 11000.0},
        {25000.0, 11000.0},
        {25000.0, 19000.0},
        {21000.0, 19000.0},
    });
    // 6. Add a foreign FixedWire on B.Cu crossing Q2-D (31000, 15000).
    {
        FixedWire fw;
        fw.net = n_sig1;
        fw.layer = 3;
        fw.width = 300.0;
        fw.pts = {{30000.0, 13800.0}, {32000.0, 13800.0}};
        b.fixed_wires.push_back(std::move(fw));
    }

    RouterOptions opt;
    opt.threads = 1;
    opt.skip_nets = {"GND", "PWR"};
    opt.stackup = make_four_layer_stackup();
    opt.pad_vias = true;
    opt.pad_via_config.enabled = true;

    const RouteResult res = route_board(b, opt);
    REQUIRE(verify_routes(b, res, opt).empty());

    const auto find_entry = [&](const std::string& ref) -> const PadViaArrayEntry* {
        for (const auto& e : res.pad_vias.arrays) {
            if (e.ref == ref) return &e;
        }
        return nullptr;
    };

    const auto* u1 = find_entry("U1");
    REQUIRE(u1 != nullptr);
    CHECK(u1->rejections.opposite_side_pad >= 2);
    CHECK(u1->rejections.drill_or_hole_clearance >= 1);
    CHECK(u1->rejections.keepout_or_rule_area >= 1);
    CHECK(u1->placed_vias > 0);
    CHECK(u1->placed_vias < 9);

    const auto* q1 = find_entry("Q1");
    REQUIRE(q1 != nullptr);
    CHECK(q1->rejections.no_target_plane > 0);
    CHECK(q1->placed_vias > 0);
    CHECK(q1->placed_vias < 8);
    // Every accepted via on Q1 must lie strictly inside the non-windowed PWR plane copper.
    for (const Vec2 p : q1->via_positions_dsn) {
        CHECK(point_in_polygon(p, b.planes[1].outline, b.planes[1].windows));
    }

    const auto* q2 = find_entry("Q2");
    REQUIRE(q2 != nullptr);
    CHECK(q2->rejections.foreign_copper > 0);
    CHECK(q2->placed_vias > 0);
    CHECK(q2->placed_vias < 8);
}

TEST_CASE("Pad via arrays: IPC-2152 barrel ampacity, thermal resistance, and mandatory VIPPO/wicking disclosures",
          "[pad_via_array]") {
    Board b = make_qfn_mosfet_board();
    RouterOptions opt;
    opt.threads = 1;
    opt.stackup = make_four_layer_stackup();

    PadViaArrayConfig cfg;
    cfg.enabled = true;
    cfg.vippo_mode = VippoMode::OpenHoleDisclosed;
    cfg.delta_t_c = 15.0;
    cfg.parallel_sharing_factor = 0.75;

    // Override Q1 to filled_and_capped_vippo with a 12 A target current.
    PadViaRule q1_rule;
    q1_rule.ref = "Q1";
    q1_rule.pin = "D";
    q1_rule.vippo_mode = VippoMode::FilledAndCappedVippo;
    q1_rule.target_current_a = 12.0;
    q1_rule.delta_t_c = 15.0;
    cfg.rules.push_back(q1_rule);

    // Override U1 with a modest 3 A target current.
    PadViaRule u1_rule;
    u1_rule.ref = "U1";
    u1_rule.pin = "EP";
    u1_rule.target_current_a = 3.0;
    u1_rule.delta_t_c = 15.0;
    cfg.rules.push_back(u1_rule);

    const PadViaSynthesisOutput syn = synthesize_pad_via_arrays(b, cfg, opt);
    REQUIRE(syn.report.enabled);
    REQUIRE(syn.report.disclosure_emitted);
    CHECK(syn.report.open_hole_arrays == 2);  // U1, Q2
    CHECK(syn.report.vippo_arrays == 1);      // Q1
    REQUIRE(syn.report.manufacturing_disclosures.size() == 3);

    // Cross-check U1 IPC-2152 single-via ampacity and thermal resistance against Item 533 directly.
    const auto* u1 = &syn.report.arrays[0];
    REQUIRE(u1->ref == "U1");
    REQUIRE(u1->placed_vias == 9);
    REQUIRE(u1->electrical_thermal.resolved);
    CHECK(u1->electrical_thermal.span_source == "stackup");
    CHECK(u1->electrical_thermal.thermal_span_layers == "F.Cu->In1.Cu");
    CHECK(u1->electrical_thermal.thermal_span_length_um == Approx(235.0).margin(1e-3));

    ViaBarrelSpec ref_spec = make_via_barrel_spec(*opt.stackup, "F.Cu", "B.Cu", 300.0, kDefaultViaPlatingUm);
    CurrentSizingConfig scfg;
    scfg.model = SizingModel::Ipc2152Universal;
    scfg.delta_t_c = 15.0;
    const ViaBarrelAmpacityResult ref_amp = via_barrel_ampacity_a(ref_spec, scfg);
    REQUIRE(ref_amp.resolved);
    CHECK(u1->electrical_thermal.single_via_ampacity_a == Approx(ref_amp.ampacity_a).epsilon(1e-9));
    CHECK(u1->electrical_thermal.array_ampacity_a == Approx(9.0 * ref_amp.ampacity_a * 0.75).epsilon(1e-9));
    CHECK(u1->electrical_thermal.single_via_thermal_resistance_c_per_w > 0.0);
    CHECK(u1->electrical_thermal.array_thermal_resistance_c_per_w ==
          Approx(u1->electrical_thermal.single_via_thermal_resistance_c_per_w / 9.0).epsilon(1e-9));
    CHECK(u1->electrical_thermal.current_adequacy == "pass");

    // Check open-hole disclosure on U1.
    CHECK(u1->disclosure.vippo_mode == VippoMode::OpenHoleDisclosed);
    CHECK(u1->disclosure.solder_wicking_risk == "high");
    CHECK(u1->disclosure.requires_stencil_reduction);
    CHECK_FALSE(u1->disclosure.requires_vippo_fab_note);
    CHECK(u1->disclosure.summary.find("wicking") != std::string::npos);

    // Check VIPPO disclosure on Q1.
    const auto* q1 = &syn.report.arrays[1];
    REQUIRE(q1->ref == "Q1");
    CHECK(q1->disclosure.vippo_mode == VippoMode::FilledAndCappedVippo);
    CHECK(q1->disclosure.solder_wicking_risk == "mitigated_by_vippo");
    CHECK(q1->disclosure.requires_vippo_fab_note);
    CHECK_FALSE(q1->disclosure.requires_stencil_reduction);
    CHECK(q1->disclosure.summary.find("Type VII") != std::string::npos);
    CHECK(q1->electrical_thermal.required_vias > 0);

    // Check JSON serialization contains all mandatory fields.
    const std::string json = format_pad_via_array_json(syn.report);
    CHECK(json.find("\"disclosure_emitted\":true") != std::string::npos);
    CHECK(json.find("\"manufacturing_disclosures\":[") != std::string::npos);
    CHECK(json.find("\"ipc2152_thermal\":{") != std::string::npos);
    CHECK(json.find("\"array_thermal_resistance_c_per_w\":") != std::string::npos);
    CHECK(json.find("\"open_hole_disclosed\"") != std::string::npos);
    CHECK(json.find("\"filled_and_capped_vippo\"") != std::string::npos);
}

TEST_CASE("Pad via arrays: default-off byte-identical, forbid_via_in_pad refusal, and 1t == 4t determinism",
          "[pad_via_array]") {
    const Board b = make_qfn_mosfet_board();

    // 1. Default-off must insert zero pad vias and remain byte-identical.
    RouterOptions off_opt;
    off_opt.threads = 1;
    off_opt.skip_nets = {"GND", "PWR"};
    const RouteResult off_a = route_board(b, off_opt);
    const RouteResult off_b = route_board(b, off_opt);
    CHECK_FALSE(off_a.pad_vias.enabled);
    CHECK(off_a.pad_vias.total_vias_placed == 0);
    CHECK(render_ses(b, off_a) == render_ses(b, off_b));

    // 2. Board with forbid_via_in_pad must refuse silently inserting pad vias.
    Board forbid_b = b;
    forbid_b.forbid_via_in_pad = true;
    RouterOptions forbid_opt = off_opt;
    forbid_opt.pad_vias = true;
    forbid_opt.pad_via_config.enabled = true;
    const RouteResult forbid_res = route_board(forbid_b, forbid_opt);
    REQUIRE(verify_routes(forbid_b, forbid_res, forbid_opt).empty());
    CHECK(forbid_res.pad_vias.enabled);
    CHECK(forbid_res.pad_vias.disclosure_emitted);
    CHECK(forbid_res.pad_vias.total_vias_placed == 0);
    CHECK_FALSE(forbid_res.pad_vias.refusals.empty());

    // 3. 1t == 4t determinism with pad vias active.
    RouterOptions opt1 = off_opt;
    opt1.threads = 1;
    opt1.stackup = make_four_layer_stackup();
    opt1.pad_vias = true;
    opt1.pad_via_config.enabled = true;

    RouterOptions opt4 = opt1;
    opt4.threads = 4;

    const RouteResult r1 = route_board(b, opt1);
    const RouteResult r4 = route_board(b, opt4);
    REQUIRE(verify_routes(b, r1, opt1).empty());
    REQUIRE(verify_routes(b, r4, opt4).empty());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (r1.nets[ni].fanout) {
            CHECK(r1.nets[ni].complete());
            CHECK(r4.nets[ni].complete());
        } else {
            CHECK(krtest::copper_connected(b, r1, static_cast<int>(ni)));
            CHECK(krtest::copper_connected(b, r4, static_cast<int>(ni)));
        }
    }
    CHECK(r1.pad_vias.total_vias_placed == 25);  // 9 (U1) + 8 (Q1) + 8 (Q2)
    CHECK(r1.expansions == r4.expansions);
    CHECK(render_ses(b, r1) == render_ses(b, r4));
    CHECK(format_pad_via_array_json(r1.pad_vias) == format_pad_via_array_json(r4.pad_vias));

    // 4. Non-skipped routing with pad vias active: every net (including GND/PWR) is copper_connected.
    RouterOptions non_skip = opt1;
    non_skip.skip_nets.clear();
    const RouteResult r_ns = route_board(b, non_skip);
    REQUIRE(verify_routes(b, r_ns, non_skip).empty());
    CHECK(r_ns.pad_vias.total_vias_placed == 25);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        CHECK(krtest::copper_connected(b, r_ns, static_cast<int>(ni)));
    }
}

TEST_CASE("Pad via arrays: declarative RoutingPlan JSON round-trip, strict validation, and pipeline execution",
          "[pad_via_array]") {
    const std::string plan_json = R"({
  "schema_version": 1,
  "kind": "hyperroute_pipeline_plan",
  "name": "pad-via-array-plan",
  "pad_vias": {
    "enabled": true,
    "min_short_side_mm": 2.0,
    "pitch_mm": 1.2,
    "via_diameter_mm": 0.5,
    "drill_mm": 0.25,
    "span": "through",
    "vippo_mode": "open_hole_disclosed",
    "rules": [
      {
        "net": "PWR",
        "ref": "Q1",
        "pin": "D",
        "pitch_mm": 1.0,
        "via_diameter_mm": 0.5,
        "drill_mm": 0.25,
        "vippo_mode": "filled_and_capped_vippo",
        "target_current_a": 8.0,
        "target_layers": ["In2.Cu"]
      }
    ]
  },
  "stages": [
    {"id": "route", "stage": "route", "params": {"threads": 1, "max_iterations": 10}},
    {"id": "verify", "stage": "verify", "params": {"require_zero_drc": true, "min_routed_ratio": 1.0}}
  ]
})";

    const PlanParseResult parsed = parse_routing_plan_json(plan_json);
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan.pad_vias.has_value());
    CHECK(parsed.plan.pad_vias->enabled);
    CHECK(parsed.plan.pad_vias->rules.size() == 1);
    CHECK(parsed.plan.pad_vias->rules[0].vippo_mode == VippoMode::FilledAndCappedVippo);

    // Canonical round-trip check.
    const std::string canonical = serialize_routing_plan_json(parsed.plan);
    const PlanParseResult reparsed = parse_routing_plan_json(canonical);
    REQUIRE(reparsed.ok);
    CHECK(reparsed.plan == parsed.plan);
    CHECK(serialize_routing_plan_json(reparsed.plan) == canonical);

    // Strict rejection of unknown key and invalid vippo_mode.
    const PlanParseResult bad_key = parse_routing_plan_json(R"({
  "schema_version": 1,
  "pad_vias": {"enabled": true, "bogus_opt": 1},
  "stages": [{"id": "route", "stage": "route"}]
})");
    CHECK_FALSE(bad_key.ok);

    const PlanParseResult bad_mode = parse_routing_plan_json(R"({
  "schema_version": 1,
  "pad_vias": {"enabled": true, "vippo_mode": "silent_unfilled"},
  "stages": [{"id": "route", "stage": "route"}]
})");
    CHECK_FALSE(bad_mode.ok);

    // Execute end-to-end through RoutingPlanRunner with custom padstack pre-registered.
    Board b = make_qfn_mosfet_board();
    RoutingPlanRunnerOptions runner_opt;
    runner_opt.base_options.threads = 1;
    runner_opt.base_options.stackup = make_four_layer_stackup();
    ensure_pad_via_padstacks(b, *parsed.plan.pad_vias, runner_opt.base_options);

    RoutingPlanRunner runner(runner_opt);
    const PlanExecutionReport exec = runner.run(b, parsed.plan);
    REQUIRE(exec.ok);
    REQUIRE(exec.verdict == PlanVerdict::CompleteClean);
    REQUIRE(verify_routes(b, exec.result, runner_opt.base_options).empty());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        CHECK(krtest::copper_connected(b, exec.result, static_cast<int>(ni)));
    }
    REQUIRE(exec.result.pad_vias.enabled);
    CHECK(exec.result.pad_vias.total_vias_placed > 0);
    CHECK(exec.result.pad_vias.vippo_arrays == 1);
    const std::string report_json = format_plan_report_json(exec, /*include_timing=*/false);
    CHECK(report_json.find("\"pad_vias\": {") != std::string::npos);
    CHECK(report_json.find("\"filled_and_capped_vippo\"") != std::string::npos);
}
