// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board.hpp"
#include "kr/board_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/sense_tap.hpp"
#include "kr/ses_writer.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using Catch::Matchers::WithinAbs;

namespace {

// Build a synthetic KiCadPcb with a regulated buck output rail (/VOUT), switching node (/SW),
// feedback net (/FB), and local decoupling loop (VCC/GND).
KiCadPcb make_buck_kicad_pcb(bool tap_at_c6, bool mid_load_tap, bool fb_over_sw_same_layer,
                             bool fb_under_sw_adj_layer, bool use_arc_tap = false,
                             bool four_layer = false, bool fb_on_bottom_4l = false) {
    KiCadPcb pcb;
    pcb.format_version = 20260206;
    if (four_layer) {
        pcb.layers = {
            {0, "F.Cu", "", "signal", KiCadLayerKind::Signal, true, 0},
            {4, "In1.Cu", "", "signal", KiCadLayerKind::Signal, true, 1},
            {6, "In2.Cu", "", "signal", KiCadLayerKind::Signal, true, 2},
            {2, "B.Cu", "", "signal", KiCadLayerKind::Signal, true, 3},
        };
    } else {
        pcb.layers = {
            {0, "F.Cu", "", "signal", KiCadLayerKind::Signal, true, 0},
            {2, "B.Cu", "", "signal", KiCadLayerKind::Signal, true, 1},
        };
    }
    pcb.stackup.has_stackup = true;
    pcb.stackup.board_thickness_um = 1600.0;
    pcb.nets = {
        {1, "/VOUT"},
        {2, "/SW"},
        {3, "/FB"},
        {4, "GND"},
        {5, "/VCC"},
    };

    auto add_smd_pad = [&](KiCadFootprint& fp, const std::string& num, const std::string& fn,
                           const std::string& net, Vec2 pos, Vec2 size = {800.0, 800.0},
                           const std::string& layer = "F.Cu") {
        KiCadPad p;
        p.footprint_ref = fp.reference;
        p.pad_number = num;
        p.pin_function = fn;
        p.net_name = net;
        p.pad_type = "smd";
        p.pad_shape = "rect";
        p.position_um = pos;
        p.size_um = size;
        p.copper_layers = {layer};
        fp.pads.push_back(std::move(p));
    };

    // Inductor L1: pin 1 = /SW at (6, 10) mm, pin 2 = /VOUT at (10, 10) mm.
    KiCadFootprint l1;
    l1.reference = "L1";
    l1.layer = "F.Cu";
    add_smd_pad(l1, "1", "", "/SW", {6000.0, 10000.0}, {1400.0, 1400.0});
    add_smd_pad(l1, "2", "", "/VOUT", {10000.0, 10000.0}, {1400.0, 1400.0});
    pcb.footprints.push_back(std::move(l1));

    // Output capacitor C6: pin 1 = /VOUT at (20, 10) mm, pin 2 = GND at (20, 14) mm.
    KiCadFootprint c6;
    c6.reference = "C6";
    c6.layer = "F.Cu";
    add_smd_pad(c6, "1", "", "/VOUT", {20000.0, 10000.0}, {1000.0, 1000.0});
    add_smd_pad(c6, "2", "", "GND", {20000.0, 14000.0}, {1000.0, 1000.0});
    pcb.footprints.push_back(std::move(c6));

    // Load connector J2: pin 1 = /VOUT at (28, 10) mm.
    KiCadFootprint j2;
    j2.reference = "J2";
    j2.layer = "F.Cu";
    add_smd_pad(j2, "1", "", "/VOUT", {28000.0, 10000.0}, {1200.0, 1200.0});
    pcb.footprints.push_back(std::move(j2));

    // Controller U1: pin 3 (FB) on /FB at (14, 20) mm, pin 4 (VOUT_SENSE) on /VOUT at (20, 20) mm.
    KiCadFootprint u1;
    u1.reference = "U1";
    u1.layer = "F.Cu";
    add_smd_pad(u1, "3", "FB", "/FB", {14000.0, 20000.0}, {600.0, 600.0});
    add_smd_pad(u1, "4", "VOUT_SENSE", "/VOUT", {20000.0, 20000.0}, {600.0, 600.0});
    pcb.footprints.push_back(std::move(u1));

    // Top feedback resistor R_top: pin 1 on /VOUT (unused here), pin 2 on /FB at (22, 16) mm.
    KiCadFootprint rtop;
    rtop.reference = "R_top";
    rtop.layer = "F.Cu";
    add_smd_pad(rtop, "2", "", "/FB", {22000.0, 16000.0}, {600.0, 600.0});
    pcb.footprints.push_back(std::move(rtop));

    // Switching copper pour on /SW on F.Cu: [4..8] x [6..14] mm.
    KiCadZone sw_zone;
    sw_zone.name = "Compact SW bridge";
    sw_zone.net_name = "/SW";
    sw_zone.layers = {"F.Cu"};
    sw_zone.connect_pads_mode = "yes";
    sw_zone.outline_um = {{4000.0, 6000.0}, {8000.0, 6000.0}, {8000.0, 14000.0}, {4000.0, 14000.0}};
    KiCadFilledPolygon sw_fp;
    sw_fp.layer = "F.Cu";
    sw_fp.net_name = "/SW";
    sw_fp.pts_um = sw_zone.outline_um;
    sw_zone.filled_polygons.push_back(std::move(sw_fp));
    pcb.zones.push_back(std::move(sw_zone));

    // Main load copper on /VOUT: wide F.Cu track from L1:2 (10,10) -> C6:1 (20,10) -> J2:1 (28,10).
    KiCadSegment load1;
    load1.net_name = "/VOUT";
    load1.layer = "F.Cu";
    load1.width_um = 1000.0;
    load1.start_um = {10000.0, 10000.0};
    load1.end_um = {20000.0, 10000.0};
    pcb.segments.push_back(load1);

    KiCadSegment load2;
    load2.net_name = "/VOUT";
    load2.layer = "F.Cu";
    load2.width_um = 1000.0;
    load2.start_um = {20000.0, 10000.0};
    load2.end_um = {28000.0, 10000.0};
    pcb.segments.push_back(load2);

    // Sense trace on /VOUT from U1:4 (20, 20) to either C6:1 (20, 10), L1:2 (10, 10), or mid-span (15, 10).
    if (tap_at_c6) {
        if (use_arc_tap) {
            KiCadArc arc;
            arc.net_name = "/VOUT";
            arc.layer = "F.Cu";
            arc.width_um = 200.0;
            arc.start_um = {20000.0, 20000.0};
            arc.mid_um = {21500.0, 15000.0};
            arc.end_um = {20000.0, 10000.0};
            pcb.arcs.push_back(arc);
        } else {
            KiCadSegment s;
            s.net_name = "/VOUT";
            s.layer = "F.Cu";
            s.width_um = 200.0;
            s.start_um = {20000.0, 20000.0};
            s.end_um = {20000.0, 10000.0};
            pcb.segments.push_back(s);
        }
    } else if (mid_load_tap) {
        KiCadSegment s1;
        s1.net_name = "/VOUT";
        s1.layer = "F.Cu";
        s1.width_um = 200.0;
        s1.start_um = {20000.0, 20000.0};
        s1.end_um = {15000.0, 20000.0};
        pcb.segments.push_back(s1);
        KiCadSegment s2;
        s2.net_name = "/VOUT";
        s2.layer = "F.Cu";
        s2.width_um = 200.0;
        s2.start_um = {15000.0, 20000.0};
        s2.end_um = {15000.0, 10000.0};
        pcb.segments.push_back(s2);
    } else {
        // Bad tap directly to L1:2 (10, 10) on the exact same /VOUT net.
        KiCadSegment s1;
        s1.net_name = "/VOUT";
        s1.layer = "F.Cu";
        s1.width_um = 200.0;
        s1.start_um = {20000.0, 20000.0};
        s1.end_um = {10000.0, 20000.0};
        pcb.segments.push_back(s1);
        KiCadSegment s2;
        s2.net_name = "/VOUT";
        s2.layer = "F.Cu";
        s2.width_um = 200.0;
        s2.start_um = {10000.0, 20000.0};
        s2.end_um = {10000.0, 10000.0};
        pcb.segments.push_back(s2);
    }

    auto push_seg = [&](Vec2 a, Vec2 b, double w, const std::string& layer, const std::string& net, int nid) {
        KiCadSegment s;
        s.start_um = a;
        s.end_um = b;
        s.width_um = w;
        s.layer = layer;
        s.net_name = net;
        s.net_id = nid;
        pcb.segments.push_back(std::move(s));
    };

    // Feedback trace /FB from U1:3 (14, 20) to R_top:2 (22, 16).
    if (fb_over_sw_same_layer) {
        // Passes within 200 um of /SW pour edge (x = 8000) on F.Cu.
        push_seg({14000.0, 20000.0}, {8200.0, 12000.0}, 200.0, "F.Cu", "/FB", 3);
        push_seg({8200.0, 12000.0}, {22000.0, 16000.0}, 200.0, "F.Cu", "/FB", 3);
    } else if (fb_under_sw_adj_layer) {
        const std::string adj_layer = four_layer ? (fb_on_bottom_4l ? "B.Cu" : "In1.Cu") : "B.Cu";
        push_seg({14000.0, 20000.0}, {6000.0, 10000.0}, 200.0, adj_layer, "/FB", 3);
        push_seg({6000.0, 10000.0}, {22000.0, 16000.0}, 200.0, adj_layer, "/FB", 3);
    } else {
        // Quiet path far from /SW pour (x >= 14000, > 6000 um clearance).
        push_seg({14000.0, 20000.0}, {22000.0, 16000.0}, 200.0, "F.Cu", "/FB", 3);
    }

    return pcb;
}

// Build a synthetic Board for live routing with sense_taps:
// - /VOUT has L1:2 (near U1:FB!), C6:1 (further from U1:FB), and U1:FB.
// - /SW has a pad and plane sitting between U1:FB and the straight path to C6:1,
//   plus /FB connects R_top:2 to U2:FB around the /SW pour.
Board make_routable_buck_board() {
    Board b;
    b.name = "buck_sense_tap_fixture";
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {34000.0, 0.0}, {34000.0, 26000.0}, {0.0, 26000.0}}};
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.vias.push_back({"via_std", 600.0, 300.0, 0, 1});

    auto add_net = [&](const std::string& name, double w = 250.0) -> int {
        const int idx = static_cast<int>(b.nets.size());
        Net n;
        n.name = name;
        n.width = w;
        n.clearance = 200.0;
        n.via = 0;
        b.nets.push_back(std::move(n));
        return idx;
    };

    const int n_sw = add_net("/SW", 400.0);
    const int n_vout = add_net("/VOUT", 300.0);
    const int n_fb = add_net("/FB", 200.0);

    auto add_pad = [&](const std::string& ref, const std::string& pin, int net, Vec2 pos,
                       double rx = 400.0, double ry = 400.0, int layer = 0) {
        const int pid = static_cast<int>(b.pads.size());
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({layer, Shape::rect(pos.x - rx, pos.y - ry, pos.x + rx, pos.y + ry)});
        b.pads.push_back(std::move(p));
        if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(pid);
    };

    // /SW pads and pour island at x=[12..16] mm, y=[12..16] mm on F.Cu.
    add_pad("Q1", "S", n_sw, {13000.0, 15000.0}, 500.0, 500.0, 0);
    add_pad("L1", "1", n_sw, {15000.0, 13000.0}, 500.0, 500.0, 0);
    Plane sw_plane;
    sw_plane.net = n_sw;
    sw_plane.layer = 0;
    sw_plane.outline = {{12000.0, 12000.0}, {16000.0, 12000.0}, {16000.0, 16000.0}, {12000.0, 16000.0}};
    b.planes.push_back(std::move(sw_plane));

    // /VOUT pads:
    // L1:2 at (18, 13) mm is CLOSER to U1:FB (18, 8) mm than C6:1 at (26, 13) mm!
    // Without sense_taps, Prim/greedy routing connects U1:FB directly to L1:2.
    // With sense_taps (allowed={C6:1}, forbidden={L1:2}), U1:FB must route to C6:1.
    add_pad("L1", "2", n_vout, {18000.0, 13000.0}, 500.0, 500.0, 0);
    add_pad("C6", "1", n_vout, {26000.0, 13000.0}, 500.0, 500.0, 0);
    add_pad("U1", "FB", n_vout, {18000.0, 7000.0}, 350.0, 350.0, 0);

    // Dedicated /FB net whose straight line from (9, 14) to (21, 18) would cross /SW pour.
    add_pad("U2", "FB", n_fb, {8000.0, 14000.0}, 350.0, 350.0, 0);
    add_pad("R_top", "2", n_fb, {22000.0, 18000.0}, 350.0, 350.0, 0);

    return b;
}

}  // namespace

TEST_CASE("SenseTap pad spec parsing and matching", "[sense_tap]") {
    std::string ref, pin;
    CHECK(split_pad_spec("U1:FB", ref, pin));
    CHECK(ref == "U1");
    CHECK(pin == "FB");

    CHECK(split_pad_spec("R-top-1", ref, pin));
    CHECK(ref == "R-top");
    CHECK(pin == "1");

    CHECK_FALSE(split_pad_spec("", ref, pin));
    CHECK_FALSE(split_pad_spec("U1", ref, pin));
    CHECK_FALSE(split_pad_spec(":1", ref, pin));
    CHECK_FALSE(split_pad_spec("U1:", ref, pin));

    CHECK(std::string(sense_tap_issue_kind_name(SenseTapIssueKind::SenseTapViolation)) == "SenseTapViolation");
    CHECK(std::string(sense_tap_issue_kind_name(SenseTapIssueKind::QuietZoneViolation)) == "QuietZoneViolation");
}

TEST_CASE("Fixed-netlist regulated output rail distinguishes C6:1 tap vs L1:2 tap and mid-load tap", "[sense_tap]") {
    SenseTapContract c;
    c.name = "vout_kelvin_tap";
    c.net = "/VOUT";
    c.sense_pin = "U1:VOUT_SENSE";
    c.allowed_tap_pads = {"C6:1"};
    c.forbidden_shared_load_pads = {"L1:2"};
    c.tap_radius_um = 750.0;
    c.quiet_sense_nets = {"/FB"};
    QuietKeepAwaySpec sw_ka;
    sw_ka.net = "/SW";
    sw_ka.min_clearance_um = 600.0;
    sw_ka.adjacent_layer_guard = true;
    c.quiet_keep_away = {sw_ka};

    SECTION("Tapping VOUT at C6:1 away from SW passes") {
        const KiCadPcb pcb = make_buck_kicad_pcb(/*tap_at_c6=*/true, false, false, false);
        const SenseTapBoardAuditReport rep = audit_sense_taps_kicad(pcb, {c});
        REQUIRE(rep.sense_taps.size() == 1);
        CHECK(rep.passed());
        CHECK(rep.total_tap_violations() == 0);
        CHECK(rep.total_quiet_violations() == 0);
        CHECK(rep.sense_taps[0].tap_checked);
        CHECK(rep.sense_taps[0].quiet_checked);
        CHECK(rep.sense_taps[0].nearest_allowed_pad == "C6:1");
        REQUIRE(rep.sense_taps[0].dist_to_allowed_um.has_value());
        CHECK_THAT(*rep.sense_taps[0].dist_to_allowed_um, WithinAbs(0.0, 1.0));
    }

    SECTION("Tapping VOUT at C6:1 via a routed KiCadArc also passes") {
        const KiCadPcb pcb = make_buck_kicad_pcb(/*tap_at_c6=*/true, false, false, false, /*use_arc_tap=*/true);
        const SenseTapBoardAuditReport rep = audit_sense_taps_kicad(pcb, {c});
        REQUIRE(rep.sense_taps.size() == 1);
        CHECK(rep.passed());
        CHECK(rep.total_tap_violations() == 0);
    }

    SECTION("Moving tap attachment to L1:2 on the exact same VOUT net triggers SenseTapViolation") {
        const KiCadPcb pcb = make_buck_kicad_pcb(/*tap_at_c6=*/false, false, false, false);
        const SenseTapBoardAuditReport rep = audit_sense_taps_kicad(pcb, {c});
        REQUIRE(rep.sense_taps.size() == 1);
        CHECK_FALSE(rep.passed());
        CHECK(rep.total_tap_violations() == 1);
        CHECK(rep.total_quiet_violations() == 0);
        const auto& tv = rep.sense_taps[0].tap_violations[0];
        CHECK(tv.hit_forbidden_pad);
        CHECK(tv.attached_pad == "L1:2");
        CHECK(tv.dist_to_allowed_um > 8000.0);
        CHECK(tv.reason.find("SenseTapViolation") != std::string::npos);
    }

    SECTION("Tapping main load track midway between L1:2 and C6:1 triggers SenseTapViolation") {
        const KiCadPcb pcb = make_buck_kicad_pcb(/*tap_at_c6=*/false, /*mid_load_tap=*/true, false, false);
        const SenseTapBoardAuditReport rep = audit_sense_taps_kicad(pcb, {c});
        REQUIRE(rep.sense_taps.size() == 1);
        CHECK_FALSE(rep.passed());
        CHECK(rep.total_tap_violations() == 1);
        CHECK_FALSE(rep.sense_taps[0].tap_violations[0].hit_forbidden_pad);
        CHECK(rep.sense_taps[0].tap_violations[0].dist_to_allowed_um > 4000.0);
    }

    SECTION("Refilled VOUT filled_polygon pour catches pour entry near L1:2 vs near C6:1") {
        KiCadPcb pcb = make_buck_kicad_pcb(/*tap_at_c6=*/true, false, false, false);
        pcb.segments.erase(pcb.segments.begin(), pcb.segments.begin() + 2);  // Replace load tracks with refilled pour.
        KiCadZone vout_zone;
        vout_zone.name = "Output bus";
        vout_zone.net_name = "/VOUT";
        vout_zone.layers = {"F.Cu"};
        vout_zone.connect_pads_mode = "yes";
        vout_zone.outline_um = {{9000.0, 9000.0}, {29000.0, 9000.0}, {29000.0, 11000.0}, {9000.0, 11000.0}};
        KiCadFilledPolygon vout_fp;
        vout_fp.layer = "F.Cu";
        vout_fp.net_name = "/VOUT";
        vout_fp.pts_um = vout_zone.outline_um;
        vout_zone.filled_polygons.push_back(vout_fp);
        pcb.zones.push_back(vout_zone);

        // Sense trace enters pour directly at C6:1 -> PASS.
        const auto good = audit_sense_taps_kicad(pcb, {c});
        CHECK(good.passed());

        // Move sense trace so it enters the same /VOUT pour at x=12000 (near L1:2, 8 mm from C6:1) -> FAIL.
        pcb.segments[0].end_um = {12000.0, 11000.0};
        const auto bad = audit_sense_taps_kicad(pcb, {c});
        CHECK_FALSE(bad.passed());
        CHECK(bad.total_tap_violations() >= 1);
    }
}

TEST_CASE("QuietZoneViolation catches same-layer and vertical/adjacent-layer SW projection", "[sense_tap]") {
    SenseTapContract c;
    c.name = "fb_quiet_guard";
    c.net = "/VOUT";
    c.sense_pin = "U1:4";
    c.allowed_tap_pads = {"C6:1"};
    c.forbidden_shared_load_pads = {"L1:2"};
    c.tap_radius_um = 750.0;
    c.quiet_sense_nets = {"/FB"};
    QuietKeepAwaySpec sw_ka;
    sw_ka.net = "/SW";
    sw_ka.zone_name = "Compact SW bridge";
    sw_ka.min_clearance_um = 600.0;
    sw_ka.adjacent_layer_guard = true;
    c.quiet_keep_away = {sw_ka};

    SECTION("An SW pour without a fill has no copper in its cutout") {
        KiCadPcb pcb = make_buck_kicad_pcb(true, false, /*fb_over_sw_same_layer=*/true, false);
        const auto sw = std::find_if(pcb.zones.begin(), pcb.zones.end(), [](const auto& z) { return z.net_name == "/SW"; });
        REQUIRE(sw != pcb.zones.end());
        sw->filled_polygons.clear();
        CHECK_FALSE(audit_sense_taps_kicad(pcb, {c}).passed());
        sw->outline_um = {{-1e5, -1e5}, {1e5, -1e5}, {1e5, 1e5}, {-1e5, 1e5}};
        sw->cutouts_um = {{{-9e4, -9e4}, {9e4, -9e4}, {9e4, 9e4}, {-9e4, 9e4}}};
        CHECK(audit_sense_taps_kicad(pcb, {c}).total_quiet_violations() == 0);
    }

    SECTION("Same-layer FB trace within min_clearance_um of SW pour triggers QuietZoneViolation") {
        const KiCadPcb pcb = make_buck_kicad_pcb(true, false, /*fb_over_sw_same_layer=*/true, false);
        const SenseTapBoardAuditReport rep = audit_sense_taps_kicad(pcb, {c});
        CHECK_FALSE(rep.passed());
        CHECK(rep.total_tap_violations() == 0);
        CHECK(rep.total_quiet_violations() >= 1);
        CHECK_FALSE(rep.sense_taps[0].quiet_violations[0].vertical_projection);
        CHECK(rep.sense_taps[0].quiet_violations[0].zone_name == "Compact SW bridge");
        CHECK(rep.sense_taps[0].quiet_violations[0].measured_clearance_um < 600.0);
    }

    SECTION("Adjacent-layer FB trace under F.Cu SW pour triggers vertical QuietZoneViolation") {
        const KiCadPcb pcb = make_buck_kicad_pcb(true, false, false, /*fb_under_sw_adj_layer=*/true);
        const SenseTapBoardAuditReport rep = audit_sense_taps_kicad(pcb, {c});
        CHECK_FALSE(rep.passed());
        CHECK(rep.total_quiet_violations() >= 1);
        CHECK(rep.sense_taps[0].quiet_violations[0].vertical_projection);
        CHECK(rep.sense_taps[0].quiet_violations[0].sense_layer == "B.Cu");
        CHECK(rep.sense_taps[0].quiet_violations[0].quiet_layer == "F.Cu");

        // Disabling adjacent_layer_guard allows B.Cu trace under F.Cu SW pour.
        SenseTapContract relaxed = c;
        relaxed.quiet_keep_away[0].adjacent_layer_guard = false;
        const SenseTapBoardAuditReport rep_relaxed = audit_sense_taps_kicad(pcb, {relaxed});
        CHECK(rep_relaxed.passed());
    }

    SECTION("4-layer all_layers_projection catches B.Cu trace under F.Cu SW pour") {
        const KiCadPcb pcb =
            make_buck_kicad_pcb(true, false, false, true, false, /*four_layer=*/true, /*fb_on_bottom_4l=*/true);
        // Adjacent-layer only does not catch layer 3 (B.Cu) against layer 0 (F.Cu).
        const SenseTapBoardAuditReport adj_only = audit_sense_taps_kicad(pcb, {c});
        CHECK(adj_only.passed());

        SenseTapContract all_proj = c;
        all_proj.quiet_keep_away[0].all_layers_projection = true;
        const SenseTapBoardAuditReport rep_all = audit_sense_taps_kicad(pcb, {all_proj});
        CHECK_FALSE(rep_all.passed());
        CHECK(rep_all.total_quiet_violations() >= 1);
        CHECK(rep_all.sense_taps[0].quiet_violations[0].vertical_projection);
    }

    SECTION("Sense via inside SW keep-away envelope triggers QuietZoneViolation") {
        KiCadPcb pcb = make_buck_kicad_pcb(true, false, false, false);
        KiCadVia via;
        via.net_name = "/FB";
        via.position_um = {8100.0, 10000.0};
        via.size_um = 600.0;
        via.drill_um = 300.0;
        via.start_layer = "F.Cu";
        via.end_layer = "B.Cu";
        via.span_layers = {"F.Cu", "B.Cu"};
        pcb.vias.push_back(via);

        const SenseTapBoardAuditReport rep = audit_sense_taps_kicad(pcb, {c});
        CHECK_FALSE(rep.passed());
        CHECK(rep.total_quiet_violations() >= 1);
    }
}

TEST_CASE("Role-aware decoupling copper-path loop audit separates tight loop from slotted pour detour", "[sense_tap]") {
    auto make_decoupling_pcb = [](bool slotted_detour, bool via_return) {
        KiCadPcb pcb;
        pcb.layers = {
            {0, "F.Cu", "", "signal", KiCadLayerKind::Signal, true, 0},
            {2, "B.Cu", "", "signal", KiCadLayerKind::Signal, true, 1},
        };
        pcb.stackup.has_stackup = true;
        pcb.stackup.board_thickness_um = 1600.0;

        KiCadFootprint u1;
        u1.reference = "U1";
        u1.layer = "F.Cu";
        KiCadPad p_vcc;
        p_vcc.footprint_ref = "U1";
        p_vcc.pad_number = "1";
        p_vcc.pin_function = "VCC";
        p_vcc.net_name = "/VCC";
        p_vcc.pad_type = "smd";
        p_vcc.pad_shape = "rect";
        p_vcc.position_um = {10000.0, 10000.0};
        p_vcc.size_um = {600.0, 600.0};
        p_vcc.copper_layers = {"F.Cu"};
        u1.pads.push_back(p_vcc);

        KiCadPad p_gnd = p_vcc;
        p_gnd.pad_number = "2";
        p_gnd.pin_function = "GND";
        p_gnd.net_name = "GND";
        p_gnd.position_um = {10000.0, 12000.0};
        u1.pads.push_back(p_gnd);
        pcb.footprints.push_back(std::move(u1));

        // C7 sits just 1.0 mm east of U1 (Euclidean loop = 1.0 + 1.0 = 2.0 mm).
        KiCadFootprint c7;
        c7.reference = "C7";
        c7.layer = "F.Cu";
        KiCadPad c1 = p_vcc;
        c1.footprint_ref = "C7";
        c1.pad_number = "1";
        c1.pin_function = "";
        c1.net_name = "/VCC";
        c1.position_um = {11000.0, 10000.0};
        c7.pads.push_back(c1);

        KiCadPad c2 = p_gnd;
        c2.footprint_ref = "C7";
        c2.pad_number = "2";
        c2.pin_function = "";
        c2.net_name = "GND";
        c2.position_um = {11000.0, 12000.0};
        c7.pads.push_back(c2);
        pcb.footprints.push_back(std::move(c7));

        auto push_seg = [&](Vec2 a, Vec2 b, double w, const std::string& layer, const std::string& net, int nid) {
            KiCadSegment s;
            s.start_um = a;
            s.end_um = b;
            s.width_um = w;
            s.layer = layer;
            s.net_name = net;
            s.net_id = nid;
            pcb.segments.push_back(std::move(s));
        };
        auto push_via = [&](Vec2 pos, const std::string& net, int nid) {
            KiCadVia v;
            v.position_um = pos;
            v.size_um = 600.0;
            v.drill_um = 300.0;
            v.via_type = "through";
            v.start_layer = "F.Cu";
            v.end_layer = "B.Cu";
            v.span_layers = {"F.Cu", "B.Cu"};
            v.net_name = net;
            v.net_id = nid;
            pcb.vias.push_back(std::move(v));
        };

        // Supply leg: direct 1.0 mm F.Cu track U1:VCC -> C7:1.
        push_seg({10000.0, 10000.0}, {11000.0, 10000.0}, 300.0, "F.Cu", "/VCC", 1);

        if (slotted_detour) {
            // U-shaped slotted GND filled_polygon: pads at (10, 12) and (11, 12) are separated
            // by a vertical slot at x in [10.4, 10.6] extending down to y = 20 mm, forcing
            // current to detour ~17 mm around the bottom of the U-shaped pour!
            KiCadZone gnd_zone;
            gnd_zone.name = "Slotted GND pour";
            gnd_zone.net_name = "GND";
            gnd_zone.layers = {"F.Cu"};
            gnd_zone.connect_pads_mode = "yes";
            std::vector<Vec2> u_poly = {
                {9000.0, 11500.0},  {10350.0, 11500.0}, {10350.0, 19500.0}, {10650.0, 19500.0},
                {10650.0, 11500.0}, {12000.0, 11500.0}, {12000.0, 20500.0}, {9000.0, 20500.0},
            };
            gnd_zone.outline_um = u_poly;
            KiCadFilledPolygon fp;
            fp.layer = "F.Cu";
            fp.net_name = "GND";
            fp.pts_um = u_poly;
            gnd_zone.filled_polygons.push_back(std::move(fp));
            pcb.zones.push_back(std::move(gnd_zone));
        } else if (via_return) {
            // Return leg drops through 2 vias to B.Cu across 1.6 mm board thickness (+3.2 mm barrel).
            push_seg({11000.0, 12000.0}, {11000.0, 13000.0}, 300.0, "F.Cu", "GND", 2);
            push_seg({11000.0, 13000.0}, {10000.0, 13000.0}, 300.0, "B.Cu", "GND", 2);
            push_seg({10000.0, 13000.0}, {10000.0, 12000.0}, 300.0, "F.Cu", "GND", 2);
            push_via({11000.0, 13000.0}, "GND", 2);
            push_via({10000.0, 13000.0}, "GND", 2);
        } else {
            // Tight direct F.Cu return track (1.0 mm).
            push_seg({11000.0, 12000.0}, {10000.0, 12000.0}, 300.0, "F.Cu", "GND", 2);
        }
        return pcb;
    };

    DecouplingLoopSpec spec;
    spec.name = "u1_driver_vcc_c7";
    spec.role = "driver_vcc";
    spec.ic_supply_pin = "U1:VCC";
    spec.cap_supply_pad = "C7:1";
    spec.cap_return_pad = "C7:2";
    spec.ic_return_pin = "U1:GND";
    spec.max_loop_mm = 6.0;
    spec.max_detour_ratio = 2.5;

    const auto tight_rep = audit_sense_taps_kicad(make_decoupling_pcb(false, false), {}, {spec});
    REQUIRE(tight_rep.decoupling_loops.size() == 1);
    CHECK(tight_rep.passed());
    CHECK(tight_rep.decoupling_loops[0].passed);
    CHECK_THAT(tight_rep.decoupling_loops[0].euclidean_loop_mm, WithinAbs(2.0, 0.01));
    CHECK_THAT(tight_rep.decoupling_loops[0].total_loop_mm, WithinAbs(2.0, 0.2));
    CHECK(tight_rep.decoupling_loops[0].detour_ratio < 1.2);

    // Same Euclidean distance (2.0 mm), but slotted pour forces a ~16+ mm copper detour!
    const auto detour_rep = audit_sense_taps_kicad(make_decoupling_pcb(true, false), {}, {spec});
    REQUIRE(detour_rep.decoupling_loops.size() == 1);
    CHECK_FALSE(detour_rep.passed());
    CHECK_FALSE(detour_rep.decoupling_loops[0].passed);
    CHECK_THAT(detour_rep.decoupling_loops[0].euclidean_loop_mm, WithinAbs(2.0, 0.01));
    CHECK(detour_rep.decoupling_loops[0].total_loop_mm > 15.0);
    CHECK(detour_rep.decoupling_loops[0].detour_ratio > 7.0);

    // Via barrel contribution is counted accurately in via_barrel_mm and total_loop_mm.
    const auto via_rep = audit_sense_taps_kicad(make_decoupling_pcb(false, true), {}, {spec});
    REQUIRE(via_rep.decoupling_loops.size() == 1);
    CHECK(via_rep.decoupling_loops[0].return_vias == 2);
    CHECK_THAT(via_rep.decoupling_loops[0].via_barrel_mm, WithinAbs(3.2, 0.05));
    CHECK(via_rep.decoupling_loops[0].total_loop_mm > 6.0);
    CHECK_FALSE(via_rep.decoupling_loops[0].passed);
}

TEST_CASE("Router enforces sense-tap target restriction and quiet-zone keep-away deterministically (1t == 4t)",
          "[sense_tap]") {
    const Board b = make_routable_buck_board();

    SenseTapContract st;
    st.name = "vout_tap_c6";
    st.net = "/VOUT";
    st.sense_pin = "U1:FB";
    st.allowed_tap_pads = {"C6:1"};
    st.forbidden_shared_load_pads = {"L1:2"};
    st.tap_radius_um = 750.0;
    st.quiet_sense_nets = {"/FB"};
    QuietKeepAwaySpec sw_ka;
    sw_ka.net = "/SW";
    sw_ka.min_clearance_um = 600.0;
    sw_ka.adjacent_layer_guard = true;
    sw_ka.hard = true;
    st.quiet_keep_away = {sw_ka};

    RouterOptions opt1;
    opt1.grid_um = 250.0;
    opt1.threads = 1;
    opt1.max_iterations = 20;
    opt1.sense_taps = {st};

    RouterOptions opt4 = opt1;
    opt4.threads = 4;

    const RouteResult r1 = route_board(b, opt1);
    const RouteResult r4 = route_board(b, opt4);

    CHECK(r1.nets_complete == r1.nets_to_route);
    CHECK(r1.connections_routed == r1.connections);
    CHECK(r1.sense_tap_violations == 0);
    CHECK(r1.quiet_zone_violations == 0);
    CHECK(verify_routes(b, r1, opt1).empty());

    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        INFO("net " << b.nets[ni].name);
        CHECK(krtest::copper_connected(b, r1, static_cast<int>(ni)));
    }

    const SenseTapBoardAuditReport rep1 = audit_sense_taps_board(b, r1, opt1.sense_taps);
    CHECK(rep1.passed());
    CHECK(rep1.total_tap_violations() == 0);
    CHECK(rep1.total_quiet_violations() == 0);

    // 1t == 4t byte-identical session output and expansion counts.
    CHECK(r1.expansions == r4.expansions);
    std::ostringstream s1, s4;
    write_ses(s1, b, r1, "buck.ses", b.name);
    write_ses(s4, b, r4, "buck.ses", b.name);
    CHECK(s1.str() == s4.str());

    // Soft quiet-keep-away mode routes cleanly and stays deterministic too.
    RouterOptions opt_soft = opt1;
    opt_soft.sense_taps[0].quiet_keep_away[0].hard = false;
    opt_soft.sense_taps[0].quiet_keep_away[0].soft_penalty = 30.0;
    const RouteResult rs = route_board(b, opt_soft);
    std::string soft_diag;
    for (const auto& note : rs.notes) soft_diag += note + "; ";
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        soft_diag += b.nets[ni].name + "=" + std::to_string(rs.nets[ni].connections_routed) + "/" +
                     std::to_string(rs.nets[ni].connections) + " ";
        for (const auto& iss : rs.nets[ni].issues) soft_diag += "[" + iss + "] ";
    }
    INFO(soft_diag);
    CHECK(rs.connections_routed == rs.connections);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        CHECK(krtest::copper_connected(b, rs, static_cast<int>(ni)));
    }
}

TEST_CASE("RoutingPlan JSON schema, validation, serialization, and runner integrate sense_taps and decoupling_loops",
          "[sense_tap]") {
    RoutingPlan plan = make_default_autoroute_plan();
    plan.name = "buck_sense_tap_plan";

    SenseTapContract st;
    st.name = "vout_tap";
    st.net = "/VOUT";
    st.sense_pin = "U1:FB";
    st.allowed_tap_pads = {"C6:1"};
    st.forbidden_shared_load_pads = {"L1:2"};
    st.tap_radius_um = 750.0;
    st.quiet_sense_nets = {"/FB"};
    QuietKeepAwaySpec q;
    q.net = "/SW";
    q.min_clearance_um = 600.0;
    q.adjacent_layer_guard = true;
    q.hard = true;
    q.soft_penalty = 25.0;
    st.quiet_keep_away = {q};
    plan.sense_taps = {st};

    DecouplingLoopSpec dl;
    dl.name = "vout_loop";
    dl.role = "output_filter";
    dl.ic_supply_pin = "L1:2";
    dl.cap_supply_pad = "C6:1";
    dl.cap_return_pad = "C6:1";
    dl.ic_return_pin = "U1:FB";
    dl.max_loop_mm = 40.0;
    dl.max_detour_ratio = 4.0;
    plan.decoupling_loops = {dl};

    REQUIRE(validate_routing_plan(plan).empty());

    const std::string json1 = serialize_routing_plan_json(plan);
    const PlanParseResult parsed = parse_routing_plan_json(json1);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    CHECK(serialize_routing_plan_json(parsed.plan) == json1);

    // Plugin schema cannot represent sense_taps or decoupling_loops.
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);

    // Strict unknown-key and range validation.
    const PlanParseResult bad_key = parse_routing_plan_json(R"({
      "schema_version": 1,
      "kind": "hyperroute_pipeline_plan",
      "sense_taps": [{"sense_pin": "U1:FB", "allowed_tap_pads": ["C6:1"], "bogus_key": 1}],
      "stages": [{"id": "route", "stage": "route"}]
    })");
    CHECK_FALSE(bad_key.ok);
    const auto typos = parse_routing_plan_json(R"({
      "schema_version": 1,
      "sense_tap": [], "decoupling_loop": [],
      "sense_taps": [{"sense_pn": "U1:FB", "quiet_keep_away": [{"zone_nam": "switch"}]}],
      "decoupling_loops": [{"max_loop_m": 2}],
      "stages": [{"id": "route", "stage": "route"}]
    })");
    CHECK_FALSE(typos.ok);
    for (const std::string key : {"sense_taps", "decoupling_loops", "sense_pin", "zone_name", "max_loop_mm"}) {
        CAPTURE(key);
        CHECK(std::any_of(typos.errors.begin(), typos.errors.end(), [&](const auto& error) {
            return error.unknown_key && error.message.find("Did you mean '" + key + "'?") != std::string::npos;
        }));
    }

    RoutingPlan invalid = plan;
    invalid.sense_taps[0].tap_radius_um = -10.0;
    invalid.sense_taps[0].forbidden_shared_load_pads.push_back("C6:1");
    invalid.decoupling_loops[0].max_loop_mm = 0.0;
    const auto errs = validate_routing_plan(invalid);
    CHECK(errs.size() >= 3);

    // Run RoutingPlanRunner end-to-end on the routable buck board.
    const Board b = make_routable_buck_board();
    RoutingPlanRunnerOptions ropt;
    ropt.base_options.grid_um = 250.0;
    ropt.base_options.threads = 1;
    ropt.base_options.max_iterations = 20;
    RoutingPlanRunner runner(ropt);
    const PlanExecutionReport rep = runner.run(b, plan);
    CHECK(rep.verdict == PlanVerdict::CompleteClean);
    CHECK(rep.ok);
    CHECK(rep.sense_tap_audit.passed());
    const std::string rep_json = format_plan_report_json(rep, /*include_timing=*/false);
    CHECK(rep_json.find("\"sense_tap_audit\"") != std::string::npos);
    CHECK(rep_json.find("\"vout_tap\"") != std::string::npos);
}

TEST_CASE("BoardAudit and UnifiedAudit JSON and HTML include sense_tap_audit and strict escalation", "[sense_tap]") {
    SenseTapContract c;
    c.name = "vout_fb_tap";
    c.net = "/VOUT";
    c.sense_pin = "U1:VOUT_SENSE";
    c.allowed_tap_pads = {"C6:1"};
    c.forbidden_shared_load_pads = {"L1:2"};
    c.tap_radius_um = 750.0;
    c.quiet_sense_nets = {"/FB"};
    QuietKeepAwaySpec q;
    q.net = "/SW";
    q.min_clearance_um = 600.0;
    c.quiet_keep_away = {q};

    const KiCadPcb bad_pcb = make_buck_kicad_pcb(/*tap_at_c6=*/false, false, /*fb_over_sw_same_layer=*/true, false);

    UnifiedAuditOptions uopt;
    uopt.board_name = "buck_bad_sense";
    uopt.strict_sense_taps = true;
    uopt.board_audit.sense_taps = {c};

    const UnifiedAuditResult ures = run_unified_board_audit(bad_pcb, nullptr, uopt);
    CHECK(ures.verdict.verdict == BoardVerdict::DrcFailed);
    CHECK_FALSE(ures.board_audit.sense_tap_audit.passed());
    CHECK(ures.board_audit.sense_tap_audit.total_tap_violations() == 1);
    const auto& rows = ures.finding_witnesses.obligations;
    const auto tap = std::find_if(rows.begin(), rows.end(), [](const auto& ob) {
        return ob.domain == ElectricalIntentDomain::KelvinSenseTap;
    });
    REQUIRE(tap != rows.end());
    CHECK(tap->status == ObligationStatus::Violated);
    CHECK(tap->limit_value == 0.75);
    const auto& measured = ures.board_audit.sense_tap_audit.sense_taps.front();
    REQUIRE(measured.dist_to_allowed_um);
    CHECK(tap->measured_value == *measured.dist_to_allowed_um / 1000.0);
    CHECK(ures.board_audit.sense_tap_audit.total_quiet_violations() >= 1);

    const std::string ba_json = format_board_audit_json(ures.board_audit);
    CHECK(ba_json.find("\"sense_tap_audit\"") != std::string::npos);
    for (auto kind : {SenseTapIssueKind::SenseTapViolation, SenseTapIssueKind::QuietZoneViolation}) {
        const std::string code = sense_tap_issue_kind_name(kind);
        CHECK(ba_json.find("\"kind\":\"" + code + "\"") != std::string::npos);
    }

    const std::string u_json = format_unified_audit_json(ures);
    CHECK(u_json.find("\"sense_tap_audit\"") != std::string::npos);

    const std::string u_html = render_unified_audit_html(ures);
    CHECK(u_html.find("Kelvin Sense-Tap") != std::string::npos);
    CHECK(u_html.find("vout_fb_tap") != std::string::npos);
}

TEST_CASE("SenseTap defensive cases, stackup Z-height, and large polygon grid fallback", "[sense_tap]") {
    KiCadPcb pcb = make_buck_kicad_pcb(true, false, false, false);
    // Add explicit stackup copper + dielectric thicknesses so build_layer_z_from_stackup uses them.
    pcb.stackup.copper_layers = {
        {0, 0, 0, "F.Cu", "copper", 35.0},
        {2, 1, 2, "B.Cu", "copper", 35.0},
    };
    pcb.stackup.dielectrics = {
        {1, 0, "dielectric 1", "core", "FR4", 1530.0, 4.5, 0.02, "F.Cu", "B.Cu"},
    };

    // Missing sense pin, missing allowed pad, and disconnected sense pin.
    SenseTapContract missing_pin;
    missing_pin.sense_pin = "U99:FB";
    missing_pin.allowed_tap_pads = {"C6:1"};
    const auto rep_missing = audit_sense_taps_kicad(pcb, {missing_pin});
    CHECK_FALSE(rep_missing.passed());
    CHECK(rep_missing.total_tap_violations() == 1);

    SenseTapContract missing_allowed;
    missing_allowed.net = "/VOUT";
    missing_allowed.sense_pin = "U1:4";
    missing_allowed.allowed_tap_pads = {"C99:1"};
    const auto rep_no_allow = audit_sense_taps_kicad(pcb, {missing_allowed});
    CHECK_FALSE(rep_no_allow.passed());

    // Pure quiet-zone contract (allowed_tap_pads empty) on /FB.
    SenseTapContract pure_quiet;
    pure_quiet.sense_pin = "U1:FB";
    QuietKeepAwaySpec qsw;
    qsw.net = "/SW";
    qsw.min_clearance_um = 600.0;
    pure_quiet.quiet_keep_away = {qsw};
    const auto rep_pq = audit_sense_taps_kicad(pcb, {pure_quiet});
    CHECK(rep_pq.passed());

    // Disconnect U1:4 completely from /VOUT tracks.
    KiCadPcb disc = pcb;
    disc.segments.erase(disc.segments.begin() + 2);  // remove sense track U1:4 -> C6:1
    SenseTapContract tap_c;
    tap_c.net = "/VOUT";
    tap_c.sense_pin = "U1:4";
    tap_c.allowed_tap_pads = {"C6:1"};
    const auto rep_disc = audit_sense_taps_kicad(disc, {tap_c});
    CHECK_FALSE(rep_disc.passed());
    CHECK(rep_disc.total_tap_violations() == 1);

    // Large (>160 vertex) filled polygon exercises the bounded 32x32 grid fallback.
    KiCadPcb big_poly_pcb;
    big_poly_pcb.layers = {{0, "F.Cu", "", "signal", KiCadLayerKind::Signal, true, 0}};
    KiCadFootprint u1;
    u1.reference = "U1";
    u1.layer = "F.Cu";
    KiCadPad p1;
    p1.footprint_ref = "U1";
    p1.pad_number = "1";
    p1.net_name = "GND";
    p1.pad_type = "smd";
    p1.pad_shape = "rect";
    p1.position_um = {5000.0, 5000.0};
    p1.size_um = {500.0, 500.0};
    p1.copper_layers = {"F.Cu"};
    KiCadPad p2 = p1;
    p2.pad_number = "2";
    p2.position_um = {9000.0, 5000.0};
    u1.pads = {p1, p2};
    big_poly_pcb.footprints.push_back(u1);

    KiCadZone gz;
    gz.name = "Big GND";
    gz.net_name = "GND";
    gz.layers = {"F.Cu"};
    gz.connect_pads_mode = "yes";
    std::vector<Vec2> circle_poly;
    constexpr int kVerts = 180;
    for (int i = 0; i < kVerts; ++i) {
        const double ang = 2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(kVerts);
        circle_poly.push_back({7000.0 + 4000.0 * std::cos(ang), 5000.0 + 4000.0 * std::sin(ang)});
    }
    gz.outline_um = circle_poly;
    gz.filled_polygons.push_back({"F.Cu", "GND", "", circle_poly, false, {}});
    big_poly_pcb.zones.push_back(std::move(gz));

    DecouplingLoopSpec d_big;
    d_big.name = "big_poly_loop";
    d_big.role = "ic_local_bypass";
    d_big.ic_supply_pin = "U1:1";
    d_big.cap_supply_pad = "U1:2";
    d_big.cap_return_pad = "U1:2";
    d_big.ic_return_pin = "U1:1";
    d_big.max_loop_mm = 10.0;
    const auto rep_big = audit_sense_taps_kicad(big_poly_pcb, {}, {d_big});
    CHECK(rep_big.passed());
    CHECK(rep_big.decoupling_loops[0].total_loop_mm > 7.5);
    CHECK(rep_big.decoupling_loops[0].total_loop_mm < 8.5);

    // Missing pad and mismatched-net decoupling checks.
    DecouplingLoopSpec d_bad = d_big;
    d_bad.ic_supply_pin = "MISSING:1";
    CHECK_FALSE(audit_sense_taps_kicad(big_poly_pcb, {}, {d_bad}).passed());

    DecouplingLoopSpec d_mismatch;
    d_mismatch.ic_supply_pin = "L1:1";
    d_mismatch.cap_supply_pad = "L1:2";
    d_mismatch.cap_return_pad = "C6:2";
    d_mismatch.ic_return_pin = "C6:2";
    CHECK_FALSE(audit_sense_taps_kicad(pcb, {}, {d_mismatch}).passed());

    // Disconnected decoupling leg, kicad_pad_matches, unfilled zone outline, and HTML decoupling table + escaping.
    KiCadPad sample_pad = pcb.footprints[3].pads[0];  // U1:3 (pin_function = "FB")
    CHECK(kicad_pad_matches(sample_pad, "U1:3"));
    CHECK(kicad_pad_matches(sample_pad, "U1:FB"));
    CHECK_FALSE(kicad_pad_matches(sample_pad, "U1:99"));
    CHECK_FALSE(kicad_pad_matches(sample_pad, "BAD"));

    KiCadPcb unfilled_pcb = make_buck_kicad_pcb(true, false, true, false);
    unfilled_pcb.zones[0].filled_polygons.clear();  // exercise unfilled zone outline fallback for quiet check
    SenseTapContract cq;
    cq.name = "esc_\"<&>'_\t\n";
    cq.sense_pin = "U1:FB";
    QuietKeepAwaySpec qz;
    qz.net = "/SW";
    qz.min_clearance_um = 600.0;
    cq.quiet_keep_away = {qz};
    const auto rep_unfilled = audit_sense_taps_kicad(unfilled_pcb, {cq}, {d_big});
    CHECK_FALSE(rep_unfilled.passed());
    const std::string html_str = render_sense_tap_audit_html(rep_unfilled);
    CHECK(html_str.find("&lt;&amp;&gt;") != std::string::npos);
    CHECK(html_str.find("Role-Aware Decoupling Copper Loops") != std::string::npos);
    const std::string json_str = format_sense_tap_audit_json(rep_unfilled);
    CHECK(json_str.find("\\\"") != std::string::npos);

    // Exercise Board fixed_wires, fixed_vias, copper keepouts, plane windows, sequential routing,
    // pure quiet-zone contract, span-aware verifier, and verify_routes violation emission.
    Board b2 = make_routable_buck_board();
    // Add a window inside /SW plane and a fixed wire + fixed via + copper keepout on /SW.
    b2.planes[0].windows.push_back({{13500.0, 13500.0}, {14500.0, 13500.0}, {14500.0, 14500.0}, {13500.0, 14500.0}});
    b2.fixed_wires.push_back({0, 0, 300.0, {{13000.0, 15000.0}, {14000.0, 15000.0}}});
    b2.fixed_vias.push_back({0, 0, {14000.0, 15000.0}, ViaKind::Through, -1, -1});
    Keepout sw_ko;
    sw_ko.kind = Keepout::Kind::All;
    sw_ko.layer = 0;
    sw_ko.allowed_net = 0;
    sw_ko.name = "SW_bridge_ko";
    sw_ko.shape = Shape::polygon({{12500.0, 12500.0}, {13200.0, 12500.0}, {13200.0, 13200.0}, {12500.0, 13200.0}});
    b2.keepouts.push_back(std::move(sw_ko));
    // Add a fixed wire on /VOUT between L1:2 and C6:1 so route_sense_tap_net_work bars fixed copper.
    b2.fixed_wires.push_back({1, 0, 300.0, {{18000.0, 13000.0}, {26000.0, 13000.0}}});

    SenseTapContract st_infer;
    st_infer.name = "inferred_vout_tap";
    st_infer.sense_pin = "U1:FB";  // net inferred automatically
    st_infer.allowed_tap_pads = {"C6:1"};
    st_infer.forbidden_shared_load_pads = {"L1:2"};
    st_infer.tap_radius_um = 750.0;
    st_infer.quiet_keep_away = {qz};

    SenseTapContract st_pure_fb;
    st_pure_fb.name = "pure_fb_quiet";
    st_pure_fb.sense_pin = "U2:FB";
    st_pure_fb.quiet_keep_away = {qz};

    RouterOptions seq_opt;
    seq_opt.grid_um = 250.0;
    seq_opt.threads = 1;
    seq_opt.wide_batch = false;  // exercises sequential form_batch + are_sense_quiet_partners
    seq_opt.max_iterations = 20;
    seq_opt.sense_taps = {st_infer, st_pure_fb};

    const RouteResult r_seq = route_board(b2, seq_opt);
    CHECK(r_seq.nets_complete == r_seq.nets_to_route);
    CHECK(verify_routes(b2, r_seq, seq_opt).empty());

    // Span-aware verifier path with intentional tap and quiet violations.
    Board b_span = make_routable_buck_board();
    b_span.vias.push_back({"blind_01", 500.0, 250.0, 0, 1, ViaKind::Blind, 0, 1, false, -1, -1});
    RouteResult bad_r;
    bad_r.nets.resize(b_span.nets.size());
    // /VOUT: load wire L1:2 -> C6:1, bad sense wire U1:FB -> L1:2.
    bad_r.nets[1].wires.push_back({0, 300.0, {{18000.0, 13000.0}, {26000.0, 13000.0}}});
    bad_r.nets[1].wires.push_back({0, 200.0, {{18000.0, 7000.0}, {18000.0, 13000.0}}});
    // /FB: crosses right over /SW plane with a via!
    bad_r.nets[2].wires.push_back({0, 200.0, {{8000.0, 14000.0}, {22000.0, 18000.0}}});
    bad_r.nets[2].vias.push_back({0, {14000.0, 14000.0}});
    const std::vector<Violation> span_viols = verify_routes(b_span, bad_r, seq_opt);
    bool saw_tap = false;
    bool saw_quiet = false;
    for (const auto& v : span_viols) {
        if (v.what.find("SenseTapViolation") != std::string::npos) saw_tap = true;
        if (v.what.find("QuietZoneViolation") != std::string::npos) saw_quiet = true;
    }
    CHECK(saw_tap);
    CHECK(saw_quiet);
}

TEST_CASE("Kelvin terminals stay on the specified pads after incremental copper edits", "[sense_tap]") {
    Board b = make_routable_buck_board();
    // C6 is the first pad of the load group. Its merged terminals include L1.
    std::swap(b.pads[0], b.pads[3]);
    std::swap(b.pads[1], b.pads[2]);
    b.nets[0].pads = {3, 2};
    b.nets[1].pads = {0, 1, 4};
    const Vec2 tap = b.pads[0].pos;
    const Vec2 load = b.pads[1].pos;
    const Vec2 sense = b.pads[4].pos;
    SenseTapContract st;
    st.net = "/VOUT";
    st.sense_pin = "U1:FB";
    st.allowed_tap_pads = {"C6:1"};
    st.forbidden_shared_load_pads = {"L1:2"};
    RouterOptions opt;
    opt.only_nets = {st.net};
    opt.grid_um = 250.0;
    opt.threads = 1;
    opt.sense_taps = {st};

    SECTION("Remove the first wire and via and keep a part of a third wire") {
        b.fixed_wires = {{1, 0, 200, {sense, load}}, {1, 0, 300, {load, tap}},
                         {1, 1, 200, {{26000, 7000}, tap, {29000, 13000}}}};
        b.fixed_vias = {{1, 0, load}, {1, 0, {26000, 7000}}, {1, 0, tap}};
        RouteResult r;
        r.nets.resize(b.nets.size());
        r.nets[1].wires.push_back({0, 200, {sense, {26000, 7000}}});
        r.fixed_wire_removed = {1, 0, 1};
        r.fixed_via_removed = {1, 0, 0};
        r.fixed_wire_kept_parts.push_back({2, {1, 1, 200, {{26000, 7000}, tap}}});
        REQUIRE(krtest::copper_connected(b, r, 1, true));
        CHECK(audit_sense_taps_board(b, r, {st}).passed());
        CHECK(verify_routes(b, r, opt).empty());
        r.fixed_wire_kept_parts.clear();
        CHECK_FALSE(audit_sense_taps_board(b, r, {st}).passed());
        CHECK_FALSE(verify_routes(b, r, opt).empty());
    }
    SECTION("The surviving fixed sense wire moves to slot zero") {
        b.fixed_wires = {{1, 0, 200, {sense, load}}, {1, 0, 200, {sense, tap}}};
        RouteResult r;
        r.nets.resize(b.nets.size());
        r.nets[1].wires.push_back({0, 300, {load, tap}});
        r.fixed_wire_removed = {1, 0};
        REQUIRE(krtest::copper_connected(b, r, 1, true));
        CHECK(audit_sense_taps_board(b, r, {st}).passed());
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("The plan removes the switch wire and keeps the complete rail") {
        b.fixed_wires = {{0, 0, 400, {b.pads[3].pos, b.pads[2].pos}}, {1, 0, 300, {sense, tap, load}}};
        RoutingPlan plan = make_default_autoroute_plan();
        plan.sense_taps = {st};
        RoutingPlanRunnerOptions run;
        run.base_options.grid_um = opt.grid_um;
        run.base_options.threads = 1;
        run.base_options.reroute_nets = {"/SW"};
        const auto report = RoutingPlanRunner(run).run(b, plan);
        REQUIRE(report.result.fixed_wire_removed == std::vector<uint8_t>{1, 0});
        REQUIRE(krtest::copper_connected(b, report.result, 1, true));
        REQUIRE(report.sense_tap_audit.sense_taps.size() == 1);
        CHECK(report.sense_tap_audit.passed());
        CHECK(report.result.sense_tap_violations == 0);
        CHECK(verify_routes(b, report.result, opt).empty());
    }
    auto check_route = [&] {
        const RouteResult r = route_board(b, opt);
        CHECK(r.grid_um == 250);
        if (!b.fixed_wires.empty()) CHECK(r.nets[1].connections_existing == 1);
        REQUIRE(krtest::copper_connected(b, r, 1, true));
        CHECK(verify_routes(b, r, opt).empty());
        const auto audit = audit_sense_taps_board(b, r, {st});
        INFO(format_sense_tap_audit_json(audit));
        REQUIRE(audit.passed());
        CHECK(audit.sense_taps.front().nearest_allowed_pad == "C6:1");
    };
    SECTION("The pre-routed rail cannot supply a remote tap target") {
        b.pads[0].copper[0].shape = Shape::rect(tap.x - 200, tap.y - 200, tap.x + 200, tap.y + 200);
        b.fixed_wires.push_back({1, 0, 300, {load, tap}});
        check_route();
    }
    SECTION("A 400 by 400 um 0402 tap has an exit opposite the load") {
        // With only one layer the router cannot use a via to bypass a blocked exit.
        b.layers.resize(1);
        b.vias.clear();
        for (auto& net : b.nets) net.via = -1;
        b.pads[0].copper[0].shape = Shape::rect(tap.x - 200, tap.y - 200, tap.x + 200, tap.y + 200);
        check_route();
    }
    SECTION("A fixed via and a same-net plane block a shortcut from the sense pad") {
        b.fixed_wires.push_back({1, 0, 300, {load, tap}});
        b.fixed_vias.push_back({1, 0, {22000, 10000}});
        Plane plane;
        plane.net = 1;
        plane.layer = 0;
        plane.outline = {{20000, 9000}, {23000, 9000}, {23000, 13500}, {20000, 13500}};
        plane.windows = {{{21000, 9500}, {22500, 9500}, {22500, 10500}, {21000, 10500}}};
        b.planes.push_back(plane);
        check_route();
    }
}

TEST_CASE("A named quiet zone affects only its own copper", "[sense_tap]") {
    Board b = make_routable_buck_board();
    auto move_pad = [&](int id, double x, int layer) {
        b.pads[id].pos = {x, 19000};
        b.pads[id].copper = {{layer, Shape::rect(x - 350, 18650, x + 350, 19350)}};
    };
    move_pad(5, 8000, 0);
    move_pad(6, 22000, 0);
    Keepout island;
    island.name = "switch island";
    island.allowed_net = 0;
    island.layer = 0;
    island.shape = Shape::polygon({{9000, 19750}, {21000, 19750}, {21000, 21000}, {9000, 21000}});
    b.keepouts.push_back(island);
    SenseTapContract st;
    st.net = "/FB";
    st.sense_pin = "U2:FB";
    auto& rule = st.quiet_keep_away.emplace_back();
    rule.zone_name = island.name;
    rule.min_clearance_um = 1200;
    RouterOptions opt;
    opt.grid_um = 100;
    opt.threads = 1;
    opt.only_nets = {st.net};
    SECTION("Hard rule with the zone name alone") { rule.hard = true; }
    SECTION("A net filter still excludes tracks outside the zone") { rule.net = "/SW"; }
    SECTION("A static soft rule adds a path cost without a partner net") {
        rule.hard = false;
        rule.soft_penalty = 50;
    }
    SECTION("The 600 um via needs more space than the 200 um trace") {
        rule.min_clearance_um = 500;
        move_pad(6, 22000, 1);
        for (int id : {5, 6}) b.pads[id].copper.front().shape = Shape::circle(b.pads[id].pos, 90);
        for (auto shape : {Shape::rect(0, 0, 10000, 26000), Shape::rect(20000, 0, 34000, 26000)}) {
            Keepout ko;
            ko.kind = Keepout::Kind::Via;
            ko.shape = shape;
            b.keepouts.push_back(ko);
        }
    }
    opt.sense_taps = {st};
    const auto policy = detail::PolicyContext::build(b, opt);
    REQUIRE(policy.net_has_quiet_rules(2));
    const auto& resolved = policy.quiet_rules_by_net[2].front();
    CHECK(resolved.aggressor_nets.empty());
    CHECK(resolved.static_shapes.size() == 1);
    CHECK_FALSE(policy.is_quiet_aggressor(0));
    CHECK_FALSE(policy.is_quiet_aggressor(1));
    CHECK(policy.net_has_soft_keep_away(2) == !rule.hard);
    const auto r = route_board(b, opt);
    REQUIRE(krtest::copper_connected(b, r, 2));
    CHECK(verify_routes(b, r, opt).empty());
    if (b.pads[6].copper.front().layer == 1) {
        REQUIRE_FALSE(r.nets[2].vias.empty());
        for (const auto& via : r.nets[2].vias)
            CHECK(dist_point_shape(via.pos, island.shape) >= rule.min_clearance_um + 300.0);
    } else {
        double closest = 1e9;
        for (const auto& wire : r.nets[2].wires)
            for (const auto& pt : wire.pts) closest = std::min(closest, pt.y);
        CHECK(closest <= 18500);
    }
}

TEST_CASE("Pull-tight preserves the switch track detour beside a quiet sense trace", "[sense_tap]") {
    Board b = make_routable_buck_board();
    RouteResult r;
    r.nets.resize(b.nets.size());
    r.nets[0].wires.push_back({0, 400, {{8000, 21000}, {10000, 23000}, {20000, 23000}, {22000, 21000}}});
    r.nets[2].wires.push_back({0, 200, {{12000, 20300}, {18000, 20300}}});
    SenseTapContract st;
    st.net = "/FB";
    st.sense_pin = "U2:FB";
    auto& rule = st.quiet_keep_away.emplace_back();
    rule.net = "/SW";
    rule.min_clearance_um = 1000;
    RouterOptions opt;
    auto control = r;
    REQUIRE(detail::pull_tight(b, control, detail::with_margin(opt)) > 0);
    CHECK_FALSE(audit_sense_taps_board(b, control, {st}).passed());
    opt.sense_taps = {st};
    CHECK(detail::pull_tight(b, r, detail::with_margin(opt)) == 0);
    CHECK(r.nets[0].wires.front().pts.size() == 4);
    CHECK(audit_sense_taps_board(b, r, {st}).passed());
}

TEST_CASE("The shortest copper path follows the corners of a plane window", "[sense_tap]") {
    Board b = make_routable_buck_board();
    Plane plane;
    plane.net = 1;
    plane.layer = 0;
    plane.outline = {{17000, 8000}, {27000, 8000}, {27000, 18000}, {17000, 18000}};
    plane.windows = {{{21000, 12000}, {23000, 12000}, {23000, 14000}, {21000, 14000}}};
    b.planes.push_back(plane);
    b.fixed_wires.push_back({0, 0, 400, {b.pads[0].pos, b.pads[1].pos}});
    DecouplingLoopSpec loop;
    loop.ic_supply_pin = "L1:2";
    loop.cap_supply_pad = "C6:1";
    loop.ic_return_pin = "Q1:S";
    loop.cap_return_pad = "L1:1";
    loop.max_loop_mm = 12;
    double expected = 0.0;
    SECTION("No track crosses the hole") { expected = 2.0 + 2.0 * std::sqrt(10.0); }
    SECTION("A track across the hole joins the copper at both interior edges") {
        b.fixed_wires.push_back({1, 0, 200, {{20500, 12500}, {23500, 13500}}});
        // The intersections lie 1/3 mm above and below the pad axis.
        expected = 2 * std::hypot(3.0, 1.0 / 3) + std::hypot(2.0, 2.0 / 3);
    }
    const auto audit = audit_sense_taps_board(b, {}, {}, {loop});
    REQUIRE(audit.passed());
    CHECK_THAT(audit.decoupling_loops.front().supply_leg_mm, WithinAbs(expected, 1e-6));
}

namespace {
RouterOptions kelvin_options() {
    RouterOptions opt;
    opt.grid_um = 250;
    opt.threads = 1;
    opt.only_nets = {"/VOUT"};
    auto& st = opt.sense_taps.emplace_back();
    st.net = "/VOUT";
    st.sense_pin = "U1:FB";
    st.allowed_tap_pads = {"C6:1"};
    st.forbidden_shared_load_pads = {"L1:2"};
    return opt;
}

RouterOptions feedback_options() {
    RouterOptions opt;
    opt.grid_um = 100;
    opt.threads = 1;
    opt.only_nets = {"/FB"};
    auto& st = opt.sense_taps.emplace_back();
    st.net = "/FB";
    st.sense_pin = "U2:FB";
    auto& rule = st.quiet_keep_away.emplace_back();
    rule.net = "/SW";
    rule.min_clearance_um = 500;
    rule.adjacent_layer_guard = true;
    rule.all_layers_projection = false;
    return opt;
}

void check_sense_route(const Board& b, const RouterOptions& opt, const RouteResult& r, int net) {
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(r.quiet_zone_violations == 0);
    CHECK(r.sense_tap_violations == 0);
    CHECK(krtest::copper_connected(b, r, net, true));
    CHECK(verify_routes(b, r, opt).empty());
    const auto audit = audit_sense_taps_board(b, r, opt.sense_taps);
    INFO(format_sense_tap_audit_json(audit));
    CHECK(audit.passed());
}
}  // namespace

namespace kr::grid_router {
struct SenseTapRepairTest {
    static void check_corridor(const Board& b, const RouterOptions& opt) {
        GridRouter router(b, detail::with_margin(opt), opt);
        router.run();
        auto& cx = router.worker_ctx(0);
        router.begin_forbid(cx);
        std::vector<int> barred;
        router.bar_quiet_keep_away_envelopes(cx, 2, router.policy_.quiet_rules_by_net[2], {}, barred, true);
        const int x = router.to_cx(15000);
        CHECK(cx.forbid.get(1, x, router.to_cy(19000)) != cx.forbid_gen);
        CHECK(cx.forbid.get(1, x, router.to_cy(18800)) == cx.forbid_gen);
    }

    static RouteResult route_with_blind_aggressor(const Board& b, const RouterOptions& opt) {
        GridRouter router(b, detail::with_margin(opt), opt);
        auto result = router.run();
        REQUIRE(router.plans_[0].via == -1);
        REQUIRE(result.nets[0].vias.size() == 1);
        const auto& via = result.nets[0].vias.front();
        REQUIRE(via.padstack == 0);
        auto& cx = router.worker_ctx(0);
        router.begin_forbid(cx);
        std::vector<int> barred;
        router.bar_quiet_keep_away_envelopes(cx, 2, router.policy_.quiet_rules_by_net[2], {}, barred, true);
        const int x = router.to_cx(via.pos.x);
        const int y = router.to_cy(via.pos.y);
        // At 700 um the switch trace clears the rule, but the wider via does not.
        for (int l = 0; l <= 2; ++l) CHECK(cx.forbid.get(l, x, y + 7) == cx.forbid_gen);
        CHECK(cx.forbid.get(3, x, y) != cx.forbid_gen);
        return result;
    }

    static void reroute(const Board& b, const RouterOptions& opt, int net) {
        GridRouter router(b, detail::with_margin(opt), opt);
        const auto result = router.run();
        REQUIRE(krtest::copper_connected(b, result, net));
        auto& cx = router.worker_ctx(0);
        GridRouter::RepairOverlay ov;
        ov.init(router.states_.size(), static_cast<std::size_t>(router.blk_nx_) * router.blk_ny_);
        ov.epoch = 1;
        cx.ov = &ov;
        router.ov_stamp_net(cx, net, -1);
        router.begin_forbid(cx);
        const auto generation = cx.forbid_gen;
        REQUIRE(generation != 0);
        cx.count_attempts = true;
        router.route_net(cx, net);
        CHECK(router.state_of(cx, net).routed == static_cast<int>(b.nets[net].pads.size()) - 1);
        // The load and the sense branches count one attempt for each pad.
        CHECK(cx.attempts.counts.size() == b.nets[net].pads.size() - 1);
        for (const auto& [key, tries] : cx.attempts.counts) CHECK(tries == 1);
        CHECK(cx.forbid_on);
        CHECK(cx.forbid_gen == generation);
        // The rail has two independent guards, one for each routing phase.
        const unsigned changes = net == 1 ? 4 : 2;
        CHECK(cx.forbid_bars == changes);
        CHECK(ov.forbid_seq == 1 + changes);
        CHECK_FALSE(cx.forbid_any);
        CHECK(cx.quiet_via_obstacles.empty());
        router.ov_clear(cx, ov);
        cx.ov = nullptr;
    }
};
}  // namespace kr::grid_router

TEST_CASE("Quiet clearance uses the trace width and the actual via span", "[sense_tap]") {
    Board b = make_routable_buck_board();
    b.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
    b.vias.front().bot = 3;
    b.nets[2].width = 150;
    RouterOptions opt = feedback_options();
    auto pad = [&](int id, double x, int layer) {
        b.pads[id].pos = {x, 19000};
        b.pads[id].copper = {{layer, Shape::circle(b.pads[id].pos, 90)}};
    };
    auto block_vias = [&](double left, double right) {
        auto& ko = b.keepouts.emplace_back();
        ko.kind = Keepout::Kind::Via;
        ko.shape = Shape::rect(left, 0, right, 26000);
    };
    SECTION("A via from In2 to B crosses the switch layer only with a through padstack") {
        pad(5, 8000, 2);
        pad(6, 22000, 3);
        block_vias(0, 11000);
        block_vias(19000, 34000);
        b.planes.front().outline = {{9000, 18700}, {21000, 18700}, {21000, 19300}, {9000, 19300}};
        SECTION("Standard through via") { opt.allow_partial_vias = false; }
        SECTION("Through via in the partial via search") { opt.allow_partial_vias = true; }
        SECTION("Blind via outside the guarded layers") {
            opt.allow_partial_vias = true;
            b.vias.front() = {"blind", 400, 200, 2, 3, ViaKind::Blind, 2, 3};
        }
        const auto r = route_board(b, opt);
        check_sense_route(b, opt, r, 2);
        REQUIRE_FALSE(r.nets[2].vias.empty());
        for (const auto& via : r.nets[2].vias) {
            const double gap = dist_point_shape(via.pos, Shape::polygon(b.planes.front().outline));
            if (b.vias.front().kind == ViaKind::Through) CHECK(gap >= 800);
            else CHECK(gap == 0);
        }
    }
    SECTION("The 1400 um gap on In1 admits a 150 um trace but excludes a 600 um via") {
        pad(5, 8000, 1);
        pad(6, 22000, 1);
        block_vias(0, 34000);
        b.planes.front().outline = {{10000, 0}, {20000, 0}, {20000, 18300}, {10000, 18300}};
        auto& upper = b.planes.emplace_back();
        upper.net = 0;
        upper.layer = 0;
        upper.outline = {{10000, 19700}, {20000, 19700}, {20000, 26000}, {10000, 26000}};
        const auto r = route_board(b, opt);
        check_sense_route(b, opt, r, 2);
        CHECK(r.nets[2].vias.empty());
        REQUIRE_FALSE(r.nets[2].wires.empty());
        for (const auto& wire : r.nets[2].wires) CHECK(wire.layer == 1);
        grid_router::SenseTapRepairTest::check_corridor(b, opt);
    }
}

TEST_CASE("A refilled rail island cannot supply a Kelvin tap", "[sense_tap]") {
    Board b = make_routable_buck_board();
    const auto opt = kelvin_options();
    auto& island = b.keepouts.emplace_back();
    island.kind = Keepout::Kind::All;
    island.allowed_net = 1;
    island.layer = 0;
    SECTION("Polygon") { island.shape = Shape::rect(17000, 9000, 23500, 14000); }
    SECTION("Circle") { island.shape = Shape::circle({20500, 11500}, 3000); }
    SECTION("Capsule on all layers") {
        island.layer = -1;
        island.shape = Shape::capsule({18000, 13000}, {22500, 10375}, 1200);
    }
    // Both endpoints lie outside the island. The crossing touches the load before C6.
    RouteResult crossing;
    crossing.nets.resize(b.nets.size());
    crossing.nets[1].wires = {{0, 300, {b.pads[2].pos, b.pads[3].pos}},
                              {0, 300, {b.pads[4].pos, b.pads[3].pos}}};
    CHECK_FALSE(audit_sense_taps_board(b, crossing, opt.sense_taps).passed());
    check_sense_route(b, opt, route_board(b, opt), 1);
}

TEST_CASE("A new load preserves the kept Kelvin branch or its fanout", "[sense_tap]") {
    Board b = make_routable_buck_board();
    const auto opt = kelvin_options();
    Pad cap = b.pads[3];
    cap.ref = "C7";
    cap.pos = {27000, 17000};
    cap.copper = {{0, Shape::circle(cap.pos, 400)}};
    b.nets[1].pads.push_back(static_cast<int>(b.pads.size()));
    b.pads.push_back(cap);
    const Vec2 tap = b.pads[3].pos;
    const Vec2 sense = b.pads[4].pos;
    b.fixed_wires = {{1, 0, 300, {b.pads[2].pos, tap}}};
    SECTION("C6 already connects the load and sense pads") {
        b.fixed_wires.push_back({1, 0, 200, {sense, tap}});
    }
    SECTION("The sense pad is the first pad of the kept group") {
        std::swap(b.nets[1].pads[0], b.nets[1].pads[2]);
        b.fixed_wires.push_back({1, 0, 200, {sense, tap}});
    }
    SECTION("Only the sense stub and its via exist") {
        const Vec2 end{25000, 7000};
        b.fixed_wires.push_back({1, 0, 200, {sense, end}});
        b.fixed_vias.push_back({1, 0, end});
    }
    const auto r = route_board(b, opt);
    check_sense_route(b, opt, r, 1);
    CHECK(r.fixed_wire_removed.empty());
    const auto& rail = r.nets[1];
    if (b.fixed_vias.empty()) {
        CHECK(rail.connections_existing == 2);
        CHECK(rail.wires.size() == 1);
    } else {
        CHECK(rail.connections_existing == 1);
        CHECK(r.fixed_via_removed.empty());
        bool extended = false;
        for (const auto& wire : rail.wires)
            for (const auto& pt : wire.pts)
                if (norm(pt - b.fixed_vias.front().pos) <= 300) extended = true;
        CHECK(extended);
    }
    for (const auto& wire : rail.wires)
        for (const auto& pt : wire.pts) CHECK(norm(pt - sense) > 350);
}

TEST_CASE("Repair distinguishes temporary sense restrictions from the outer search", "[sense_tap]") {
    const auto b = make_routable_buck_board();
    SECTION("Dedicated quiet net") { grid_router::SenseTapRepairTest::reroute(b, feedback_options(), 2); }
    SECTION("Load and sense branches") { grid_router::SenseTapRepairTest::reroute(b, kelvin_options(), 1); }
}

namespace {
void move_sense_fixture_pad(Board& b, int id, Vec2 pos, int layer, double radius) {
    b.pads[id].pos = pos;
    b.pads[id].copper = {{layer, Shape::circle(pos, radius)}};
}

Board single_layer_bank(const std::string& ref, Vec2 pos) {
    Board b = make_routable_buck_board();
    b.layers.resize(1);
    b.vias.clear();
    for (auto& net : b.nets) net.via = -1;
    move_sense_fixture_pad(b, 2, {30500, 17000}, 0, 400);
    const int id = static_cast<int>(b.pads.size());
    b.pads.push_back(b.pads[3]);
    b.pads.back().ref = ref;
    move_sense_fixture_pad(b, id, pos, 0, 400);
    b.nets[1].pads.insert(b.nets[1].pads.begin(), id);
    return b;
}
}  // namespace

TEST_CASE("A new load detours around a kept sense trace on one layer", "[sense_tap]") {
    Board b = single_layer_bank("C7", {20000, 10000});
    const auto opt = kelvin_options();
    const Vec2 tap = b.pads[3].pos;
    const Vec2 bend{23000, 7000}, corner{23000, 13000};
    b.fixed_wires = {{1, 0, 300, {b.pads[2].pos, tap}},
                     {1, 0, 200, {b.pads[4].pos, bend, corner, tap}}};
    bool load_side = false;
    SECTION("C7 lies across the sense track") { load_side = false; }
    SECTION("The load side of the same group stays accessible") {
        move_sense_fixture_pad(b, b.nets[1].pads.front(), {30500, 20000}, 0, 400);
        load_side = true;
    }
    const auto r = route_board(b, opt);
    check_sense_route(b, opt, r, 1);
    CHECK(r.fixed_wire_removed.empty());
    CHECK(r.nets[1].connections_existing == 2);
    REQUIRE(r.nets[1].wires.size() == 1);
    const auto& path = r.nets[1].wires.front().pts;
    REQUIRE(path.size() >= 2);
    if (load_side) {
        CHECK(std::min(norm(path.front() - b.pads[2].pos), norm(path.back() - b.pads[2].pos)) <= 400);
    } else {
        CHECK(path.size() > 2);
    }
    for (std::size_t k = 1; k < path.size(); ++k)
        CHECK(dist_segment_segment(path[k - 1], path[k], bend, corner) > 250);
}

TEST_CASE("A capacitor outside the root group offers only its own pad to the load", "[sense_tap]") {
    Board b = single_layer_bank("C5", {18000, 4500});
    auto opt = kelvin_options();
    opt.sense_taps.front().allowed_tap_pads = {"C5:1", "C6:1"};
    const Vec2 tap = b.pads[3].pos;
    const Vec2 sense = b.pads[4].pos;
    b.fixed_wires = {{1, 0, 200, {sense, tap}}};
    const auto r = route_board(b, opt);
    check_sense_route(b, opt, r, 1);
    CHECK(r.fixed_wire_removed.empty());
    CHECK(r.nets[1].connections_existing == 1);
    bool reaches_tap = false;
    for (const auto& wire : r.nets[1].wires) {
        REQUIRE_FALSE(wire.pts.empty());
        bool at_c5 = false, at_c6 = false;
        for (Vec2 pt : {wire.pts.front(), wire.pts.back()}) {
            if (dist_point_shape(pt, b.pads.back().copper.front().shape) == 0) at_c5 = true;
            if (dist_point_shape(pt, b.pads[3].copper.front().shape) == 0) at_c6 = true;
            CHECK(norm(pt - sense) > 500);
        }
        if (at_c5 && at_c6) reaches_tap = true;
    }
    CHECK(reaches_tap);
}

TEST_CASE("A blind switch via protects its full diameter and only the guarded layers", "[sense_tap]") {
    Board b = make_routable_buck_board();
    b.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
    b.planes.clear();
    b.vias = {{"blind", 400, 150, 0, 1, ViaKind::Blind, 0, 1}};
    for (auto& net : b.nets) net.via = -1;
    b.nets[0].width = b.nets[2].width = 100;
    move_sense_fixture_pad(b, 0, {10000, 19000}, 0, 90);
    move_sense_fixture_pad(b, 1, {22000, 19000}, 1, 90);
    for (auto shape : {Shape::rect(0, 0, 14500, 26000), Shape::rect(17500, 0, 34000, 26000)}) {
        auto& ko = b.keepouts.emplace_back();
        ko.kind = Keepout::Kind::Via;
        ko.shape = shape;
    }
    RouterOptions opt = feedback_options();
    opt.allow_partial_vias = true;
    opt.only_nets = {"/SW", "/FB"};
    int layer = 0;
    SECTION("F.Cu") { layer = 0; }
    SECTION("In1.Cu") { layer = 1; }
    SECTION("In2.Cu") { layer = 2; }
    SECTION("B.Cu") { layer = 3; }
    move_sense_fixture_pad(b, 5, {12000, 19700}, layer, 90);
    move_sense_fixture_pad(b, 6, {20000, 19700}, layer, 90);
    const auto r = grid_router::SenseTapRepairTest::route_with_blind_aggressor(b, opt);
    check_sense_route(b, opt, r, 2);
    CHECK(krtest::copper_connected(b, r, 0));
    const auto pos = r.nets[0].vias.front().pos;
    double gap = 1e9;
    for (const auto& wire : r.nets[2].wires)
        for (std::size_t k = 1; k < wire.pts.size(); ++k)
            gap = std::min(gap, dist_point_segment(pos, wire.pts[k - 1], wire.pts[k]));
    if (layer == 3) CHECK(gap < 750);
    else CHECK(gap >= 750);
}
