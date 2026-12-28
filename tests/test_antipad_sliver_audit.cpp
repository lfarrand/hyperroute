// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/antipad_sliver_audit.hpp"
#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct SlotTestBoard {
    std::vector<std::string> extra_nets;
    std::vector<std::string> footprints;
    std::vector<std::string> segments;
    std::vector<std::string> arcs;
    std::vector<std::string> vias;
    std::vector<std::string> zones;

    void add_net(const std::string& net) {
        if (!net.empty()) extra_nets.push_back(net);
    }

    void add_smd_pad(const std::string& ref, const std::string& pad_num,
                     double x_mm, double y_mm, double sx_mm, double sy_mm,
                     const std::string& layer, const std::string& net,
                     const std::string& shape = "rect", double rot_deg = 0.0,
                     const std::string& extra_pad_tokens = "") {
        std::ostringstream os;
        os << "\t(footprint \"Test:SMD\" (layer \"" << layer << "\") (at " << x_mm << " " << y_mm << ")\n"
           << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -2) (layer \"F.SilkS\"))\n"
           << "\t\t(pad \"" << pad_num << "\" smd " << shape << " (at 0 0";
        if (rot_deg != 0.0) os << " " << rot_deg;
        os << ") (size " << sx_mm << " " << sy_mm << ") (layers \"" << layer << "\") (net \"" << net << "\")";
        if (!extra_pad_tokens.empty()) os << " " << extra_pad_tokens;
        os << ")\n\t)\n";
        footprints.push_back(os.str());
        add_net(net);
    }

    void add_th_pad(const std::string& ref, double x_mm, double y_mm,
                    double size_mm, double drill_mm, const std::string& net,
                    const std::string& pad_type = "thru_hole",
                    const std::string& extra = "") {
        std::ostringstream os;
        os << "\t(footprint \"Test:TH\" (layer \"F.Cu\") (at " << x_mm << " " << y_mm << ")\n"
           << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -2) (layer \"F.SilkS\"))\n"
           << "\t\t(pad \"1\" " << pad_type << " circle (at 0 0) (size " << size_mm << " " << size_mm
           << ") (drill " << drill_mm << ") (layers \"*.Cu\")";
        if (!net.empty()) os << " (net \"" << net << "\")";
        if (!extra.empty()) os << " " << extra;
        os << ")\n\t)\n";
        footprints.push_back(os.str());
        add_net(net);
    }

    void add_seg(double x0, double y0, double x1, double y1, double w_mm,
                 const std::string& layer, const std::string& net) {
        std::ostringstream os;
        os << "\t(segment (start " << x0 << " " << y0 << ") (end " << x1 << " " << y1
           << ") (width " << w_mm << ") (layer \"" << layer << "\") (net \"" << net << "\"))\n";
        segments.push_back(os.str());
        add_net(net);
    }

    void add_arc(double x0, double y0, double xm, double ym, double x1, double y1,
                 double w_mm, const std::string& layer, const std::string& net) {
        std::ostringstream os;
        os << "\t(arc (start " << x0 << " " << y0 << ") (mid " << xm << " " << ym
           << ") (end " << x1 << " " << y1 << ") (width " << w_mm
           << ") (layer \"" << layer << "\") (net \"" << net << "\"))\n";
        arcs.push_back(os.str());
        add_net(net);
    }

    void add_via(double x, double y, double size_mm, double drill_mm,
                 const std::string& l0, const std::string& l1, const std::string& net,
                 const std::string& extra = "") {
        std::ostringstream os;
        os << "\t(via (at " << x << " " << y << ") (size " << size_mm << ") (drill " << drill_mm
           << ") (layers \"" << l0 << "\" \"" << l1 << "\") (net \"" << net << "\")";
        if (!extra.empty()) os << " " << extra;
        os << ")\n";
        vias.push_back(os.str());
        add_net(net);
    }

    // Add a zone with optional keyhole-bridged rectangular cutout hole(s) inside filled_polygon.
    void add_plane_zone(const std::string& layer, const std::string& net,
                        double x0, double y0, double x1, double y1,
                        double clearance_mm, bool with_filled_polygon,
                        const std::vector<std::array<double, 4>>& hole_rects = {},
                        const std::string& extra_zone_tokens = "") {
        std::ostringstream os;
        os << "\t(zone (net \"" << net << "\") (net_name \"" << net << "\") (layer \"" << layer << "\")\n"
           << "\t\t(connect_pads (clearance " << clearance_mm << "))\n"
           << "\t\t(min_thickness 0.2)\n"
           << "\t\t(fill yes)\n";
        if (!extra_zone_tokens.empty()) os << "\t\t" << extra_zone_tokens << "\n";
        os << "\t\t(polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0
           << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n";
        if (with_filled_polygon) {
            // Emit one KiCad-style keyhole-bridged filled_polygon when holes are present.
            os << "\t\t(filled_polygon (layer \"" << layer << "\") (pts\n"
               << "\t\t\t(xy " << x0 << " " << y0 << ")\n";
            for (const auto& hr : hole_rects) {
                const double hx0 = hr[0], hy0 = hr[1], hx1 = hr[2], hy1 = hr[3];
                // Walk from top edge into hole (CW), trace hole, walk back to top edge.
                os << "\t\t\t(xy " << hx0 << " " << y0 << ")\n"
                   << "\t\t\t(xy " << hx0 << " " << hy0 << ")\n"
                   << "\t\t\t(xy " << hx0 << " " << hy1 << ")\n"
                   << "\t\t\t(xy " << hx1 << " " << hy1 << ")\n"
                   << "\t\t\t(xy " << hx1 << " " << hy0 << ")\n"
                   << "\t\t\t(xy " << hx0 << " " << hy0 << ")\n"
                   << "\t\t\t(xy " << hx0 << " " << y0 << ")\n";
            }
            os << "\t\t\t(xy " << x1 << " " << y0 << ")\n"
               << "\t\t\t(xy " << x1 << " " << y1 << ")\n"
               << "\t\t\t(xy " << x0 << " " << y1 << ")\n"
               << "\t\t))\n";
        }
        os << "\t)\n";
        zones.push_back(os.str());
        add_net(net);
    }

    std::string build() const {
        std::vector<std::string> uniq_nets;
        for (const auto& n : extra_nets) {
            if (std::find(uniq_nets.begin(), uniq_nets.end(), n) == uniq_nets.end()) {
                uniq_nets.push_back(n);
            }
        }
        std::ostringstream os;
        os << "(kicad_pcb (version 20241229) (generator \"test\")\n"
           << "\t(layers\n"
           << "\t\t(0 \"F.Cu\" signal)\n"
           << "\t\t(1 \"In1.Cu\" power)\n"
           << "\t\t(2 \"In2.Cu\" power)\n"
           << "\t\t(31 \"B.Cu\" signal)\n"
           << "\t)\n"
           << "\t(setup\n"
           << "\t\t(stackup\n"
           << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.20) (epsilon_r 4.4))\n"
           << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.00) (epsilon_r 4.5))\n"
           << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.20) (epsilon_r 4.4))\n"
           << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "\t\t)\n"
           << "\t)\n"
           << "\t(net 0 \"\")\n";
        for (std::size_t i = 0; i < uniq_nets.size(); ++i) {
            os << "\t(net " << (i + 1) << " \"" << uniq_nets[i] << "\")\n";
        }
        os << "\t(gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\"))\n";
        for (const auto& s : footprints) os << s;
        for (const auto& s : segments) os << s;
        for (const auto& s : arcs) os << s;
        for (const auto& s : vias) os << s;
        for (const auto& s : zones) os << s;
        os << ")\n";
        return os.str();
    }
};

}  // namespace

TEST_CASE("MergedPlaneAntipadSlot detects 4-via 0.70 mm row under diff pair and passes at 1.20 mm pitch",
          "[antipad_sliver_audit]") {
    auto build_four_via_board = [](double pitch_mm, bool with_refill) {
        SlotTestBoard b;
        const double x0 = 10.0;
        const double y0 = 10.0;
        // Via diameter 0.60 mm (r=0.30) + plane clearance 0.20 mm => antipad radius 0.50 mm.
        for (int i = 0; i < 4; ++i) {
            b.add_via(x0 + i * pitch_mm, y0, 0.60, 0.30, "F.Cu", "B.Cu", "SIG_" + std::to_string(i));
        }
        // Differential pair on F.Cu crossing perpendicular over the middle of the 4-via row.
        const double x_mid = x0 + 1.5 * pitch_mm;
        b.add_seg(x_mid - 0.15, 5.0, x_mid - 0.15, 15.0, 0.15, "F.Cu", "USB_D+");
        b.add_seg(x_mid + 0.15, 5.0, x_mid + 0.15, 15.0, 0.15, "F.Cu", "USB_D-");

        if (with_refill) {
            std::vector<std::array<double, 4>> holes;
            if (pitch_mm < 1.0) {
                // Single merged antipad slot cutout enclosing all 4 vias: [9.5, 12.6] x [9.5, 10.5].
                holes.push_back({x0 - 0.50, y0 - 0.50, x0 + 3.0 * pitch_mm + 0.50, y0 + 0.50});
            } else {
                // Four separate antipad holes with 0.20 mm ground webs between them.
                for (int i = 0; i < 4; ++i) {
                    const double vx = x0 + i * pitch_mm;
                    holes.push_back({vx - 0.50, y0 - 0.50, vx + 0.50, y0 + 0.50});
                }
            }
            b.add_plane_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0, 0.20, true, holes);
        } else {
            b.add_plane_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0, 0.20, false);
        }
        return read_kicad_pcb(b.build());
    };

    SECTION("0.70 mm pitch refilled zone hole polygon triggers merged_plane_antipad_slot") {
        const KiCadPcb pcb = build_four_via_board(0.70, true);
        const auto rep = audit_antipad_slots_and_etch_slivers(pcb);
        REQUIRE(rep.merged_plane_antipad_slots.size() == 1);
        const auto& f = rep.merged_plane_antipad_slots[0];
        CHECK(f.code == "merged_plane_antipad_slot");
        CHECK(f.severity == "error");
        CHECK(f.source == AntipadSlotSource::RefilledZonePolygon);
        CHECK(f.reference_layer == "In1.Cu");
        CHECK(f.reference_net == "GND");
        CHECK(f.hole_count == 4);
        CHECK(f.slot_length_um == Approx(3100.0).margin(5.0));
        CHECK(f.slot_width_um == Approx(1000.0).margin(5.0));
        CHECK(f.min_web_um == Approx(0.0).margin(1.0));
        REQUIRE(f.crossed_nets.size() == 2);
        CHECK(f.crossed_nets[0] == "USB_D+");
        CHECK(f.crossed_nets[1] == "USB_D-");
        REQUIRE(f.crossed_traces.size() == 2);
        CHECK(f.crossed_traces[0].classification == "diff_pair");
        CHECK(f.crossed_traces[0].signal_layer == "F.Cu");
    }

    SECTION("0.70 mm pitch unrefilled antipad union triggers merged_plane_antipad_slot") {
        const KiCadPcb pcb = build_four_via_board(0.70, false);
        const auto rep = audit_antipad_slots_and_etch_slivers(pcb);
        REQUIRE(rep.merged_plane_antipad_slots.size() == 1);
        const auto& f = rep.merged_plane_antipad_slots[0];
        CHECK(f.source == AntipadSlotSource::UnrefilledAntipadUnion);
        CHECK(f.hole_count == 4);
        CHECK(f.slot_length_um == Approx(3100.0).margin(5.0));
        CHECK(f.min_web_um == Approx(0.0).margin(1.0));
        REQUIRE(f.crossed_nets.size() == 2);
        CHECK(f.crossed_nets[0] == "USB_D+");
        CHECK(f.crossed_nets[1] == "USB_D-");
    }

    SECTION("Vias in a cutout of an unrefilled plane have no antipads") {
        KiCadPcb pcb = build_four_via_board(0.70, false);
        pcb.zones.at(0).cutouts_um = {{{8000, 8000}, {14000, 8000}, {14000, 12000}, {8000, 12000}}};
        CHECK(audit_antipad_slots_and_etch_slivers(pcb).merged_plane_antipad_slots.empty());
    }

    SECTION("1.20 mm pitch preserves >= 0.15 mm ground webs and passes in both modes") {
        const KiCadPcb pcb_refilled = build_four_via_board(1.20, true);
        const auto rep_refilled = audit_antipad_slots_and_etch_slivers(pcb_refilled);
        CHECK(rep_refilled.merged_plane_antipad_slots.empty());

        const KiCadPcb pcb_unrefilled = build_four_via_board(1.20, false);
        const auto rep_unrefilled = audit_antipad_slots_and_etch_slivers(pcb_unrefilled);
        CHECK(rep_unrefilled.merged_plane_antipad_slots.empty());
    }
}

TEST_CASE("MergedPlaneAntipadSlot handles switching loops, PTH/NPTH holes, own-via landing, and options",
          "[antipad_sliver_audit]") {
    SECTION("2-via missing-web slot under switching node SW and clock SPI_CLK") {
        SlotTestBoard b;
        b.add_via(10.0, 10.0, 0.50, 0.25, "F.Cu", "B.Cu", "A1", "(remove_unused_layers yes)");
        b.add_via(10.55, 10.0, 0.50, 0.25, "F.Cu", "B.Cu", "A2");
        // Own-via landing trace on A1 ending at its own via center (must NOT be flagged).
        b.add_seg(6.0, 10.0, 10.0, 10.0, 0.15, "F.Cu", "A1");
        // Switching loop crossing the slot.
        b.add_seg(10.25, 7.0, 10.25, 13.0, 0.40, "F.Cu", "SW1");
        b.add_plane_zone("In1.Cu", "GND", 0.0, 0.0, 25.0, 20.0, 0.20, false);
        // Teardrop zone on GND must not be treated as a reference plane.
        b.add_plane_zone("F.Cu", "GND", 1.0, 1.0, 2.0, 2.0, 0.20, true, {}, "(attr (teardrop (type padvia)))");

        const KiCadPcb pcb = read_kicad_pcb(b.build());
        const auto slots = audit_merged_plane_antipad_slots(pcb);
        REQUIRE(slots.size() == 1);
        CHECK(slots[0].severity == "error");
        REQUIRE(slots[0].crossed_nets.size() == 1);
        CHECK(slots[0].crossed_nets[0] == "SW1");
        CHECK(slots[0].crossed_traces[0].classification == "switching_loop");
    }

    SECTION("PTH/NPTH holes, general signal crossing, net-class rules, and flag_uncrossed_slots") {
        SlotTestBoard b;
        b.add_th_pad("J1", 10.0, 10.0, 1.2, 0.8, "SIG_P1");
        b.add_th_pad("J2", 11.4, 10.0, 1.2, 0.8, "SIG_P2");
        b.add_th_pad("H1", 12.8, 10.0, 1.0, 1.0, "", "np_thru_hole");
        // Same-net GND PTH pad connected to plane should not create an antipad.
        b.add_th_pad("G1", 20.0, 10.0, 1.2, 0.8, "GND");
        b.add_seg(11.4, 6.0, 11.4, 14.0, 0.20, "F.Cu", "DATA0");
        b.add_plane_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0, 0.20, false);

        const KiCadPcb pcb = read_kicad_pcb(b.build());
        AntipadSlotAuditOptions opt;
        opt.include_general_adjacent_signals = true;
        const auto s_general = audit_merged_plane_antipad_slots(pcb, nullptr, opt);
        REQUIRE(s_general.size() == 1);
        CHECK(s_general[0].severity == "warning");
        CHECK(s_general[0].hole_count == 3);
        REQUIRE(s_general[0].crossed_nets.size() == 1);
        CHECK(s_general[0].crossed_nets[0] == "DATA0");

        opt.include_general_adjacent_signals = false;
        opt.flag_uncrossed_slots = false;
        CHECK(audit_merged_plane_antipad_slots(pcb, nullptr, opt).empty());

        opt.flag_uncrossed_slots = true;
        const auto s_uncrossed = audit_merged_plane_antipad_slots(pcb, nullptr, opt);
        REQUIRE(s_uncrossed.size() == 1);
        CHECK(s_uncrossed[0].crossed_nets.empty());

        // Classify DATA0 via design rules net class.
        KiCadDesignRules rules;
        KiCadNetClass nc;
        nc.name = "HS_CLK";
        rules.net_classes.push_back(nc);
        rules.netclass_assignments.push_back({"DATA0", {"HS_CLK"}});
        AntipadSlotAuditOptions opt_cls;
        opt_cls.include_general_adjacent_signals = false;
        const auto s_cls = audit_merged_plane_antipad_slots(pcb, &rules, opt_cls);
        REQUIRE(s_cls.size() == 1);
        CHECK(s_cls[0].severity == "error");
        CHECK(s_cls[0].crossed_traces[0].classification == "clock_high_speed");
    }
}

TEST_CASE("SameNetEtchSliver detects 25 um pad gap and 15 um via-track gap with zero false positives",
          "[antipad_sliver_audit]") {
    SECTION("Meander leg 25 um from same-net pad and via 15 um from non-incident same-net track") {
        SlotTestBoard b;
        // Pad U1:1 centered at (10, 10), size 1.0 x 1.0 mm => top edge y = 9.500 mm.
        // Track width 0.200 mm (r = 0.100 mm) at y = 9.375 mm => bottom edge y = 9.475 mm.
        // Gap = 9.500 - 9.475 = 0.025 mm = 25.0 um!
        b.add_smd_pad("U1", "1", 10.0, 10.0, 1.0, 1.0, "F.Cu", "SIG_TUNE", "rect");
        b.add_seg(9.0, 9.375, 11.0, 9.375, 0.200, "F.Cu", "SIG_TUNE");

        // Non-incident same-net track at y = 20.0 mm (width 0.200 mm => bottom edge y = 20.100 mm).
        // Same-net via at (15.0, 20.415) with size 0.600 mm (r = 0.300 mm => top edge y = 20.115 mm).
        // Gap = 20.115 - 20.100 = 0.015 mm = 15.0 um!
        b.add_seg(12.0, 20.0, 18.0, 20.0, 0.200, "F.Cu", "SIG_VIA");
        b.add_via(15.0, 20.415, 0.600, 0.300, "F.Cu", "B.Cu", "SIG_VIA");

        const KiCadPcb pcb = read_kicad_pcb(b.build());
        const auto slivers = audit_same_net_etch_slivers(pcb);
        REQUIRE(slivers.size() == 2);

        const SameNetEtchSliverFinding* f_pad = nullptr;
        const SameNetEtchSliverFinding* f_via = nullptr;
        for (const auto& s : slivers) {
            if (s.pair_kind == "track_pad") f_pad = &s;
            if (s.pair_kind == "via_track") f_via = &s;
        }
        REQUIRE(f_pad != nullptr);
        CHECK(f_pad->code == "same_net_etch_sliver");
        CHECK(f_pad->net_name == "SIG_TUNE");
        CHECK(f_pad->layer == "F.Cu");
        CHECK(f_pad->gap_um == Approx(25.0).margin(0.5));
        CHECK(f_pad->pos_um.x == Approx(10000.0).margin(1.0));
        CHECK(f_pad->pos_um.y == Approx(9487.5).margin(1.0));
        CHECK(f_pad->reference_b == "U1:1");

        REQUIRE(f_via != nullptr);
        CHECK(f_via->code == "same_net_etch_sliver");
        CHECK(f_via->net_name == "SIG_VIA");
        CHECK(f_via->layer == "F.Cu");
        CHECK(f_via->gap_um == Approx(15.0).margin(0.5));
        CHECK(f_via->pos_um.x == Approx(15000.0).margin(1.0));
        CHECK(f_via->pos_um.y == Approx(20107.5).margin(1.0));
    }

    SECTION("Tight parallel meander legs, via-pad, via-via, and arc slivers") {
        SlotTestBoard b;
        // Parallel U-turn meander legs with 50 um open-air gap (w=0.15 mm => pitch 0.20 mm).
        b.add_seg(5.0, 5.0, 8.0, 5.0, 0.15, "F.Cu", "MEANDER_BAD");
        b.add_seg(8.0, 5.0, 8.0, 5.20, 0.15, "F.Cu", "MEANDER_BAD");
        b.add_seg(8.0, 5.20, 5.0, 5.20, 0.15, "F.Cu", "MEANDER_BAD");

        // Unbridged via 20 um from roundrect pad.
        b.add_smd_pad("U2", "1", 20.0, 5.0, 1.0, 1.0, "F.Cu", "VP_NET", "roundrect", 0.0, "(roundrect_rratio 0.25)");
        b.add_via(20.820, 5.0, 0.600, 0.300, "F.Cu", "B.Cu", "VP_NET");

        // Two vias 30 um apart on F.Cu (r=0.30 + r=0.30 + 0.030 = 0.630 mm center distance).
        b.add_via(25.0, 5.0, 0.600, 0.300, "F.Cu", "F.Cu", "VV_NET");
        b.add_via(25.630, 5.0, 0.600, 0.300, "F.Cu", "F.Cu", "VV_NET");

        // Routed arc near a same-net track (35 um gap at apex).
        b.add_arc(10.0, 15.0, 11.0, 14.5, 12.0, 15.0, 0.20, "F.Cu", "ARC_NET");
        b.add_seg(10.0, 14.265, 12.0, 14.265, 0.20, "F.Cu", "ARC_NET");

        const KiCadPcb pcb = read_kicad_pcb(b.build());
        const auto slivers = audit_same_net_etch_slivers(pcb);
        std::vector<std::string> kinds;
        for (const auto& s : slivers) kinds.push_back(s.pair_kind);
        CHECK(std::find(kinds.begin(), kinds.end(), "track_track") != kinds.end());
        CHECK(std::find(kinds.begin(), kinds.end(), "via_pad") != kinds.end());
        CHECK(std::find(kinds.begin(), kinds.end(), "via_via") != kinds.end());
        int arc_slivers = 0;
        for (const auto& s : slivers) {
            if (s.net_name == "ARC_NET") ++arc_slivers;
        }
        CHECK(arc_slivers == 1);
    }

    SECTION("Clean pad entries, shared vertices, collinear chains, bridged via-pad, and 0.15 mm meanders pass") {
        SlotTestBoard b;
        // 1. Clean pad entry + immediate 45-deg bend just outside the pad (bridged by entry track).
        b.add_smd_pad("U1", "1", 5.0, 5.0, 1.0, 1.0, "F.Cu", "CLEAN_PAD", "rect");
        b.add_seg(5.0, 5.0, 5.60, 5.0, 0.15, "F.Cu", "CLEAN_PAD");
        b.add_seg(5.60, 5.0, 6.20, 5.60, 0.15, "F.Cu", "CLEAN_PAD");

        // 2. Collinear 3-segment chain where middle segment length (0.23 mm) < 2*r + 0.09 mm.
        b.add_seg(10.0, 5.0, 11.0, 5.0, 0.20, "F.Cu", "COLLINEAR");
        b.add_seg(11.0, 5.0, 11.23, 5.0, 0.20, "F.Cu", "COLLINEAR");
        b.add_seg(11.23, 5.0, 12.23, 5.0, 0.20, "F.Cu", "COLLINEAR");

        // 3. Clean 0.15 mm-spaced meander legs (w=0.15 mm => pitch 0.30 mm, edge gap 150 um >= 90 um).
        b.add_seg(5.0, 12.0, 9.0, 12.0, 0.15, "F.Cu", "MEANDER_OK");
        b.add_seg(9.0, 12.0, 9.0, 12.30, 0.15, "F.Cu", "MEANDER_OK");
        b.add_seg(9.0, 12.30, 5.0, 12.30, 0.15, "F.Cu", "MEANDER_OK");

        // 4. Fanout via 25 um from SMD pad, cleanly bridged by a connecting trace.
        b.add_smd_pad("U2", "1", 20.0, 12.0, 1.0, 1.0, "F.Cu", "FANOUT_OK", "oval");
        b.add_via(20.825, 12.0, 0.60, 0.30, "F.Cu", "B.Cu", "FANOUT_OK");
        b.add_seg(20.0, 12.0, 20.825, 12.0, 0.25, "F.Cu", "FANOUT_OK");

        // 5. Same-net vias inside flooded GND planes on all spanned layers (solid copper, no air gap).
        b.add_via(25.0, 15.0, 0.60, 0.30, "F.Cu", "B.Cu", "GND");
        b.add_via(25.62, 15.0, 0.60, 0.30, "F.Cu", "B.Cu", "GND");
        b.add_plane_zone("F.Cu", "GND", 23.0, 13.0, 28.0, 18.0, 0.20, true);
        b.add_plane_zone("In1.Cu", "GND", 23.0, 13.0, 28.0, 18.0, 0.20, true);
        b.add_plane_zone("In2.Cu", "GND", 23.0, 13.0, 28.0, 18.0, 0.20, true);
        b.add_plane_zone("B.Cu", "GND", 23.0, 13.0, 28.0, 18.0, 0.20, true);

        const KiCadPcb pcb = read_kicad_pcb(b.build());
        const auto slivers = audit_same_net_etch_slivers(pcb);
        CHECK(slivers.empty());
    }
}

TEST_CASE("Unified audit JSON/HTML and CLI --audit-json/--report-html are deterministic (1t == 4t)",
          "[antipad_sliver_audit]") {
    SlotTestBoard b;
    for (int i = 0; i < 4; ++i) {
        b.add_via(10.0 + i * 0.70, 10.0, 0.60, 0.30, "F.Cu", "B.Cu", "SIG_" + std::to_string(i), "(tenting (front none) (back yes))");
    }
    b.add_seg(10.80, 5.0, 10.80, 15.0, 0.15, "F.Cu", "USB_D+");
    b.add_seg(11.30, 5.0, 11.30, 15.0, 0.15, "F.Cu", "USB_D-");
    b.add_plane_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0, 0.20, true, {{9.5, 9.5, 12.6, 10.5}});
    b.add_smd_pad("U1", "1", 20.0, 10.0, 1.0, 1.0, "F.Cu", "TUNE_NET", "rect");
    b.add_seg(19.0, 9.375, 21.0, 9.375, 0.20, "F.Cu", "TUNE_NET");

    const std::string pcb_text = b.build();
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // Direct API JSON + HTML checks.
    const BoardAuditReport ba = audit_board(pcb);
    const std::string ba_json = format_board_audit_json(ba);
    CHECK_THAT(ba_json, ContainsSubstring("\"antipad_sliver_audit\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"merged_plane_antipad_slot\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"same_net_etch_sliver\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"USB_D+\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"USB_D-\""));

    UnifiedAuditOptions uopt;
    uopt.board_name = "antipad_sliver_fixture";
    const UnifiedAuditResult ures = run_unified_board_audit(pcb, nullptr, uopt);
    const std::string ujson = format_unified_audit_json(ures);
    const std::string uhtml = render_unified_audit_html(ures);
    CHECK_THAT(ujson, ContainsSubstring("\"merged_plane_antipad_slot\""));
    CHECK_THAT(ujson, ContainsSubstring("\"same_net_etch_sliver\""));
    CHECK_THAT(ujson, ContainsSubstring("\"slot_length_mm\":3.1000"));
    CHECK_THAT(ujson, ContainsSubstring("\"gap_um\":25.00"));
    CHECK_THAT(uhtml, ContainsSubstring("merged_plane_antipad_slot"));
    CHECK_THAT(uhtml, ContainsSubstring("same_net_etch_sliver"));
    CHECK_THAT(uhtml, ContainsSubstring("USB_D+, USB_D-"));

    // CLI 1t vs 4t byte-identical determinism on --audit-json and --report-html.
    const fs::path tmp = fs::temp_directory_path() / "hr_item191_det_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const fs::path pcb_path = tmp / "board.kicad_pcb";
    {
        std::ofstream ofs(pcb_path);
        ofs << pcb_text;
    }
    const fs::path j1 = tmp / "audit_1t.json";
    const fs::path h1 = tmp / "report_1t.html";
    const fs::path j4 = tmp / "audit_4t.json";
    const fs::path h4 = tmp / "report_4t.html";

    std::ostringstream out1, err1, out4, err4;
    const int rc1 = run_cli(
        {"--pcb-in", pcb_path.string(), "--audit-board", "--threads", "1",
         "--audit-json", j1.string(), "--report-html", h1.string()},
        out1, err1);
    const int rc4 = run_cli(
        {"--pcb-in", pcb_path.string(), "--audit-board", "--threads", "4",
         "--audit-json", j4.string(), "--report-html", h4.string()},
        out4, err4);
    INFO(err1.str());
    CHECK((rc1 == 0 || rc1 == 3));
    CHECK(rc1 == rc4);

    auto read_all = [](const fs::path& p) {
        std::ifstream ifs(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    };
    const std::string s_j1 = read_all(j1);
    const std::string s_j4 = read_all(j4);
    const std::string s_h1 = read_all(h1);
    const std::string s_h4 = read_all(h4);
    REQUIRE_FALSE(s_j1.empty());
    REQUIRE_FALSE(s_h1.empty());
    CHECK(s_j1 == s_j4);
    CHECK(s_h1 == s_h4);
    CHECK_THAT(s_j1, ContainsSubstring("\"merged_plane_antipad_slot\""));
    CHECK_THAT(s_j1, ContainsSubstring("\"same_net_etch_sliver\""));
    fs::remove_all(tmp);
}

TEST_CASE("Antipad and sliver audit covers pad shapes, wildcard layers, no-stackup fallback, and escaping",
          "[antipad_sliver_audit]") {
    SECTION("Pad shapes: oval capsule, circle, full-radius roundrect, trapezoid, and custom primitives") {
        SlotTestBoard b;
        // Oval pad (capsule) rotated 0 deg: size 2.0 x 1.0 => top edge at y = 9.5 mm.
        // Track w=0.20 at y=9.37 => 30 um gap; via size=0.60 at (10.0, 10.825) => 25 um gap.
        b.add_smd_pad("P1", "1", 10.0, 10.0, 2.0, 1.0, "F.Cu", "OVAL_NET", "oval");
        b.add_seg(9.0, 9.37, 11.0, 9.37, 0.20, "F.Cu", "OVAL_NET");
        b.add_via(10.0, 10.825, 0.60, 0.30, "F.Cu", "F.Cu", "OVAL_NET");

        // Full-radius roundrect (rratio 0.5 -> circle) at (15, 10), size 1.0 x 1.0 (r=0.5).
        b.add_smd_pad("P2", "1", 15.0, 10.0, 1.0, 1.0, "F.Cu", "CIRC_NET", "roundrect", 0.0, "(roundrect_rratio 0.5)");
        b.add_seg(14.5, 9.37, 15.5, 9.37, 0.20, "F.Cu", "CIRC_NET");
        b.add_via(15.0, 10.825, 0.60, 0.30, "F.Cu", "F.Cu", "CIRC_NET");

        // Trapezoid pad with rect_delta at (20, 10), size 1.0 x 1.0, delta (0.1, 0.0).
        b.add_smd_pad("P3", "1", 20.0, 10.0, 1.0, 1.0, "F.Cu", "TRAP_NET", "trapezoid", 90.0, "(rect_delta 0.1 0)");
        b.add_seg(19.5, 9.37, 20.5, 9.37, 0.20, "F.Cu", "TRAP_NET");

        // Custom pad with gr_poly, gr_rect, gr_line, and gr_circle primitives.
        const std::string custom_prims =
            "(primitives "
            "(gr_poly (pts (xy -0.5 -0.5) (xy 0.5 -0.5) (xy 0.5 0.5) (xy -0.5 0.5)) (fill solid)) "
            "(gr_rect (start -0.4 -0.4) (end 0.4 0.4) (fill solid)) "
            "(gr_line (start -0.5 0.0) (end 0.5 0.0) (width 0.1)) "
            "(gr_circle (center 0 0) (end 0.5 0) (stroke (width 0.05))))";
        b.add_smd_pad("P4", "1", 25.0, 10.0, 0.4, 0.4, "F.Cu", "CUST_NET", "custom", 0.0, custom_prims);
        b.add_seg(24.5, 9.34, 25.5, 9.34, 0.20, "F.Cu", "CUST_NET");

        const KiCadPcb pcb = read_kicad_pcb(b.build());
        const auto slivers = audit_same_net_etch_slivers(pcb);
        CHECK(slivers.size() >= 6);
    }

    SECTION("The wide end of a trapezoid pad is at +Y, as in KiCad") {
        // The corners are at x = 11.2 mm for y = 11 mm, and at x = 10.2 mm for y = 9 mm.
        const auto gaps = [](double y0, double y1) {
            SlotTestBoard b;
            b.add_smd_pad("P1", "1", 10.0, 10.0, 1.4, 2.0, "F.Cu", "TRAP_NET", "trapezoid", 0.0, "(rect_delta 0 1)");
            b.add_seg(11.33, y0, 11.33, y1, 0.20, "F.Cu", "TRAP_NET");
            return audit_same_net_etch_slivers(read_kicad_pcb(b.build()));
        };
        const auto wide = gaps(10.95, 12.0);
        REQUIRE(wide.size() == 1);
        CHECK(wide[0].gap_um == Approx(30.0).margin(0.1));
        CHECK(gaps(8.0, 9.05).empty());
    }

    SECTION("Wildcard zone layers, no-stackup board, explicit reference_nets, and special-char escaping") {
        // Build a minimal 4-layer board without (stackup ...) and with wildcard zone layers.
        std::ostringstream os;
        os << "(kicad_pcb (version 20241229) (generator \"test\")\n"
           << "\t(layers (0 \"F.Cu\" signal) (1 \"In1.Cu\" signal) (2 \"In2.Cu\" signal) (31 \"B.Cu\" signal))\n"
           << "\t(net 0 \"\") (net 1 \"CUSTOM_REF\") (net 2 \"SIG_A\") (net 3 \"SIG_B\") "
           << "(net 4 \"MY_DIFF\") (net 5 \"MY_SW\") (net 6 \"SPI_CLK\") (net 7 \"PWR_GND_AUX\")\n"
           << "\t(via (at 10 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"SIG_A\"))\n"
           << "\t(via (at 10.7 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"SIG_B\"))\n"
           << "\t(via (at 11.4 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"SIG_A\"))\n"
           << "\t(via (at 12.1 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"SIG_B\"))\n"
           << "\t(segment (start 10.5 6) (end 10.5 14) (width 0.15) (layer \"F.Cu\") (net \"MY_DIFF\"))\n"
           << "\t(segment (start 11.0 6) (end 11.0 14) (width 0.15) (layer \"F.Cu\") (net \"MY_SW\"))\n"
           << "\t(segment (start 11.5 6) (end 11.5 14) (width 0.15) (layer \"F.Cu\") (net \"SPI_CLK\"))\n"
           << "\t(zone (net \"CUSTOM_REF\") (net_name \"CUSTOM_REF\") (layer \"*.Inner.Cu\") "
           << "(connect_pads (clearance 0.2)) (polygon (pts (xy 0 0) (xy 25 0) (xy 25 20) (xy 0 20))))\n"
           << "\t(zone (net \"PWR_GND_AUX\") (net_name \"PWR_GND_AUX\") (layer \"F&B.Cu\") "
           << "(connect_pads (clearance 0.2)) (polygon (pts (xy 20 0) (xy 25 0) (xy 25 5) (xy 20 5))))\n"
           << "\t(zone (net \"SIG_A\") (net_name \"SIG_A\") (layer \"*.Cu\") "
           << "(connect_pads (clearance 0.2)) (polygon (pts (xy 20 15) (xy 25 15) (xy 25 20) (xy 20 20))))\n"
           << ")\n";
        const KiCadPcb pcb = read_kicad_pcb(os.str());

        KiCadDesignRules rules;
        rules.netclass_assignments.push_back({"MY_DIFF", {"USB_DIFF"}});
        rules.netclass_assignments.push_back({"MY_SW", {"BUCK_SW"}});

        AntipadSliverAuditOptions opt;
        opt.antipad_slots.reference_nets = {"CUSTOM_REF"};
        auto rep = audit_antipad_slots_and_etch_slivers(pcb, &rules, opt);
        REQUIRE_FALSE(rep.merged_plane_antipad_slots.empty());
        CHECK(rep.merged_plane_antipad_slots[0].source == AntipadSlotSource::UnrefilledAntipadUnion);

        // Also exercise auto-detection of wildcard F&B.Cu / *.Cu zones with PWR_GND_AUX.
        const auto auto_slots = audit_merged_plane_antipad_slots(pcb);
        CHECK(auto_slots.empty());

        // Exercise JSON and HTML escaping for quotes, backslashes, control chars, and HTML entities.
        rep.merged_plane_antipad_slots[0].reason = "a\"b\\c\b\f\n\r\t\x01<&>'";
        const std::string j = format_antipad_sliver_audit_json(rep, 0);
        const std::string h = render_antipad_sliver_audit_html(rep);
        CHECK_THAT(j, ContainsSubstring("unrefilled_antipad_union"));
        CHECK_THAT(j, ContainsSubstring("\\\""));
        CHECK_THAT(j, ContainsSubstring("\\\\"));
        CHECK_THAT(j, ContainsSubstring("\\u0001"));
        CHECK_THAT(h, ContainsSubstring("&lt;&amp;&gt;&#39;"));
    }
}

TEST_CASE("The sliver audit finds the wide end of a trapezoid", "[antipad_sliver_audit][item384]") {
    SlotTestBoard b;
    b.add_smd_pad("P1", "1", 10.0, 10.0, 2.0, 1.0, "F.Cu", "SIG", "trapezoid", 0.0, "(rect_delta 0 0.8)");
    // Only the lower edge reaches both tracks, 1.2 mm to each side of the centre.
    for (double y : {9.375, 10.625}) {
        b.add_seg(11.2, y, 12.0, y, 0.2, "F.Cu", "SIG");
        b.add_seg(8.0, y, 8.8, y, 0.2, "F.Cu", "SIG");
    }
    const auto slivers = audit_same_net_etch_slivers(read_kicad_pcb(b.build()));
    REQUIRE(slivers.size() == 2);
    for (const auto& sliver : slivers) {
        CHECK(sliver.pos_um.y == Approx(10512.5).margin(1.0));
        CHECK(sliver.gap_um == Approx(25.0).margin(0.5));
    }
}

TEST_CASE("531 Sliver audit finds the open quarter of a bridged parallel gap", "[antipad_sliver_audit]") {
    for (bool pad : {false, true}) {
        CAPTURE(pad);
        SlotTestBoard b;
        b.add_seg(9, 9.375, 11, 9.375, 0.2, "F.Cu", "SIG");
        if (pad) b.add_smd_pad("U1", "1", 10, 10, 2, 1, "F.Cu", "SIG", "rect");
        else b.add_seg(9, 9.600, 11, 9.600, 0.2, "F.Cu", "SIG");
        // Copper hides the midpoint and the first quarter. The last quarter is open.
        b.add_seg(9.5, 9.375, 9.5, 9.600, 0.2, "F.Cu", "SIG");
        b.add_seg(10, 9.375, 10, 9.600, 0.2, "F.Cu", "SIG");
        const auto findings = audit_same_net_etch_slivers(read_kicad_pcb(b.build()));
        REQUIRE(findings.size() == 1);
        CHECK(findings.front().gap_um == Approx(25));
        CHECK(findings.front().pos_um.x == Approx(10500));
        CHECK(findings.front().pos_um.y == Approx(9487.5));
    }
}
