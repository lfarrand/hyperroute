// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <regex>
#include <string>

#include "kr/kicad_pcb.hpp"
#include "kr/teardrops.hpp"

using Catch::Approx;

namespace {

std::string make_synthetic_teardrop_board_v10(const std::string& extra_elements = {},
                                              bool lock_j2 = false,
                                              bool lock_via = false) {
    std::string s =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(general\n"
        "\t\t(thickness 1.6)\n"
        "\t\t(legacy_teardrops no)\n"
        "\t)\n"
        "\t(paper \"A4\")\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal)\n"
        "\t\t(2 \"B.Cu\" signal)\n"
        "\t\t(5 \"F.SilkS\" user)\n"
        "\t\t(44 \"Edge.Cuts\" user)\n"
        "\t)\n"
        "\t(setup\n"
        "\t\t(pad_to_mask_clearance 0)\n"
        "\t)\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"SIG\")\n"
        "\t(net 2 \"GND\")\n"
        "\t(net 3 \"OTHER\")\n"
        "\t(gr_rect\n"
        "\t\t(start 0 0)\n"
        "\t\t(end 40 30)\n"
        "\t\t(stroke (width 0.1) (type solid))\n"
        "\t\t(layer \"Edge.Cuts\")\n"
        "\t\t(uuid \"10000000-0000-4000-8000-000000000001\")\n"
        "\t)\n"
        "\t(gr_text \"SILK_PRESERVE_ME\"\n"
        "\t\t(at 20 2 0)\n"
        "\t\t(layer \"F.SilkS\")\n"
        "\t\t(uuid \"10000000-0000-4000-8000-000000000002\")\n"
        "\t\t(effects (font (size 1 1) (thickness 0.15)))\n"
        "\t)\n"
        "\t(footprint \"Test:PTH\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"20000000-0000-4000-8000-000000000001\")\n"
        "\t\t(at 6 15)\n"
        "\t\t(property \"Reference\" \"J1\" (at 0 -2 0) (layer \"F.SilkS\") (uuid \"20000000-0000-4000-8000-000000000002\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"Value\" \"Pad1\" (at 0 2 0) (layer \"F.Fab\") (uuid \"20000000-0000-4000-8000-000000000003\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(pad \"1\" thru_hole circle\n"
        "\t\t\t(at 0 0)\n"
        "\t\t\t(size 1.6 1.6)\n"
        "\t\t\t(drill 0.8)\n"
        "\t\t\t(layers \"*.Cu\" \"*.Mask\")\n"
        "\t\t\t(net \"SIG\")\n"
        "\t\t\t(uuid \"20000000-0000-4000-8000-000000000004\")\n"
        "\t\t)\n"
        "\t)\n"
        "\t(footprint \"Test:SMD\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"20000000-0000-4000-8000-000000000010\")\n"
        "\t\t(at 26 15)\n";
    if (lock_j2) s += "\t\t(locked yes)\n";
    s +=
        "\t\t(property \"Reference\" \"J2\" (at 0 -2 0) (layer \"F.SilkS\") (uuid \"20000000-0000-4000-8000-000000000011\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"Value\" \"Pad2\" (at 0 2 0) (layer \"F.Fab\") (uuid \"20000000-0000-4000-8000-000000000012\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(pad \"1\" smd roundrect\n"
        "\t\t\t(at 0 0 90)\n"
        "\t\t\t(size 1.2 1.8)\n"
        "\t\t\t(layers \"B.Cu\" \"B.Mask\")\n"
        "\t\t\t(roundrect_rratio 0.2)\n"
        "\t\t\t(net \"SIG\")\n"
        "\t\t\t(uuid \"20000000-0000-4000-8000-000000000013\")\n"
        "\t\t)\n"
        "\t)\n"
        "\t(segment (start 6 15) (end 16 15) (width 0.25) (layer \"F.Cu\") (net \"SIG\") (uuid \"30000000-0000-4000-8000-000000000001\"))\n"
        "\t(via (at 16 15) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net \"SIG\")";
    if (lock_via) s += " (locked yes)";
    s += " (uuid \"30000000-0000-4000-8000-000000000002\"))\n"
         "\t(segment (start 16 15) (end 26 15) (width 0.25) (layer \"B.Cu\") (net \"SIG\") (uuid \"30000000-0000-4000-8000-000000000003\"))\n";
    s += extra_elements;
    s += ")\n";
    return s;
}

bool is_valid_rfc4122_uuidv5(const std::string& uuid) {
    static const std::regex kRe(
        "^[0-9a-f]{8}-[0-9a-f]{4}-5[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$");
    return std::regex_match(uuid, kRe);
}

}  // namespace

TEST_CASE("Teardrops: deterministic pad and via generation, lossless write-back, and idempotency",
          "[teardrops]") {
    const std::string raw = make_synthetic_teardrop_board_v10();
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);

    kr::TeardropOptions opt;
    kr::TeardropPlanResult plan1;
    kr::TeardropPlanResult plan2;
    const std::string out1 = kr::apply_teardrops_to_pcb_text(pcb, opt, nullptr, &plan1);
    const std::string out2 = kr::apply_teardrops_to_pcb_text(pcb, opt, nullptr, &plan2);

    // Determinism
    REQUIRE(out1 == out2);
    REQUIRE(plan1.junctions_evaluated == 4);  // J1:1 on F.Cu, via on F.Cu, via on B.Cu, J2:1 on B.Cu
    REQUIRE(plan1.teardrops_generated == 4);
    REQUIRE(plan1.pad_teardrops_generated == 2);
    REQUIRE(plan1.via_teardrops_generated == 2);
    REQUIRE(plan1.skipped_for_clearance == 0);
    REQUIRE(plan1.pad_param_blocks_updated == 2);
    REQUIRE(plan1.via_param_blocks_updated == 1);

    // Every generated teardrop carries a deterministic RFC-4122 UUIDv5 and valid polygon.
    for (const auto& td : plan1.generated) {
        CHECK(is_valid_rfc4122_uuidv5(td.zone_uuid));
        CHECK(td.polygon_um.size() == 5);
        CHECK(td.length_um > 0.0);
        CHECK(td.base_width_um > td.track_width_um);
    }

    // Lossless preservation of unrelated silkscreen, UUIDs, and KiCad 10 syntax.
    REQUIRE(out1.find("(gr_text \"SILK_PRESERVE_ME\"") != std::string::npos);
    REQUIRE(out1.find("10000000-0000-4000-8000-000000000002") != std::string::npos);
    REQUIRE(out1.find("(attr\n\t\t\t(teardrop\n\t\t\t\t(type padvia)") != std::string::npos);
    REQUIRE(out1.find("(best_length_ratio 0.5)") != std::string::npos);

    // Re-parse cleanly via read_kicad_pcb() and verify idempotency on second pass.
    const kr::KiCadPcb reparsed = kr::read_kicad_pcb(out1);
    REQUIRE(reparsed.zones.size() == 4);
    for (const auto& z : reparsed.zones) {
        CHECK(z.name == "$teardrop_padvia$");
        CHECK(z.net_name == "SIG");
        CHECK(z.filled_polygons.size() == 1);
    }

    const kr::TeardropPlanResult second = kr::plan_teardrops(reparsed, opt);
    REQUIRE(second.teardrops_generated == 0);
    REQUIRE(second.skipped_existing == 4);
    // Applying again with identical params changes zero bytes!
    const std::string out3 = kr::apply_teardrops_to_pcb_text(reparsed, opt);
    REQUIRE(out3 == out1);
}

TEST_CASE("Teardrops: locked footprints/vias verbatim, curved edges, two-segment extension, toggles, and v9 numeric nets",
          "[teardrops]") {
    SECTION("Locked copper preserves original bytes verbatim") {
        const std::string raw = make_synthetic_teardrop_board_v10({}, /*lock_j2=*/true, /*lock_via=*/true);
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);
        kr::TeardropOptions opt;
        kr::TeardropPlanResult plan;
        const std::string out = kr::apply_teardrops_to_pcb_text(pcb, opt, nullptr, &plan);
        REQUIRE(plan.pad_param_blocks_updated == 1);  // J1 updated, locked J2 untouched
        REQUIRE(plan.via_param_blocks_updated == 0);  // locked via untouched
        REQUIRE(out.find("(via (at 16 15) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net \"SIG\") (locked yes) (uuid \"30000000-0000-4000-8000-000000000002\"))") !=
                std::string::npos);
    }

    SECTION("Curved edges produce smooth concave polygons") {
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10());
        kr::TeardropOptions opt;
        opt.curved_edges = true;
        opt.curved_edge_steps = 5;
        const kr::TeardropPlanResult plan = kr::plan_teardrops(pcb, opt);
        REQUIRE(plan.teardrops_generated == 4);
        for (const auto& td : plan.generated) {
            CHECK(td.curved);
            CHECK(td.polygon_um.size() == 13);  // 1 base + (5+1) right + (5+1) left
        }
    }

    SECTION("Two-segment continuation, filter ratio, too-short, and enable toggles") {
        // Short 0.85 mm first segment from J1 (radius 0.8 mm -> only 0.05 mm protrusion without continuation)
        // followed by collinear 5.0 mm continuation segment, plus a wide 1.5 mm track triggering filter_ratio.
        const std::string pcb_v9 =
            "(kicad_pcb\n"
            "\t(version 20241229)\n"
            "\t(generator \"pcbnew\")\n"
            "\t(generator_version \"9.0\")\n"
            "\t(layers\n"
            "\t\t(0 \"F.Cu\" signal)\n"
            "\t\t(2 \"B.Cu\" signal)\n"
            "\t\t(44 \"Edge.Cuts\" user)\n"
            "\t)\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"SIG\")\n"
            "\t(net 2 \"WIDE\")\n"
            "\t(footprint \"Test:Oval\"\n"
            "\t\t(layer \"F.Cu\")\n"
            "\t\t(uuid \"aa000000-0000-4000-8000-000000000001\")\n"
            "\t\t(at 10 10)\n"
            "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"aa000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" thru_hole oval\n"
            "\t\t\t(at 0 0)\n"
            "\t\t\t(size 1.6 1.6)\n"
            "\t\t\t(drill 0.8)\n"
            "\t\t\t(layers \"*.Cu\" \"*.Mask\")\n"
            "\t\t\t(net 1 \"SIG\")\n"
            "\t\t\t(teardrops (best_length_ratio 0.2) (max_length 0.5) (best_width_ratio 0.8) (max_width 1) (curved_edges no) (filter_ratio 0.9) (enabled yes) (allow_two_segments no) (prefer_zone_connections no))\n"
            "\t\t)\n"
            "\t\t(pad \"2\" thru_hole circle\n"
            "\t\t\t(at 0 6)\n"
            "\t\t\t(size 1.6 1.6)\n"
            "\t\t\t(drill 0.8)\n"
            "\t\t\t(layers \"*.Cu\" \"*.Mask\")\n"
            "\t\t\t(net 2 \"WIDE\")\n"
            "\t\t\t(uuid \"aa000000-0000-4000-8000-000000000004\")\n"
            "\t\t)\n"
            "\t)\n"
            "\t(segment (start 10 10) (end 10.81 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"bb000000-0000-4000-8000-000000000001\"))\n"
            "\t(segment (start 10.81 10) (end 16 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"bb000000-0000-4000-8000-000000000002\"))\n"
            "\t(segment (start 10 16) (end 18 16) (width 1.5) (layer \"F.Cu\") (net 2) (uuid \"bb000000-0000-4000-8000-000000000003\"))\n"
            ")\n";
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_v9);

        kr::TeardropOptions opt;
        opt.allow_two_segments = true;
        kr::TeardropPlanResult plan_two;
        const std::string out_v9 = kr::apply_teardrops_to_pcb_text(pcb, opt, nullptr, &plan_two);
        REQUIRE(plan_two.teardrops_generated == 1);
        REQUIRE(plan_two.generated[0].used_two_segments);
        REQUIRE(plan_two.skipped_by_filter_ratio == 1);
        // Numeric net syntax for KiCad 9 format!
        REQUIRE(out_v9.find("(net 1)") != std::string::npos);
        REQUIRE(out_v9.find("(net_name \"SIG\")") != std::string::npos);

        // Disable allow_two_segments -> 0.81 mm segment is too short past 0.80 mm pad radius.
        opt.allow_two_segments = false;
        const kr::TeardropPlanResult plan_one = kr::plan_teardrops(pcb, opt);
        REQUIRE(plan_one.teardrops_generated == 0);
        REQUIRE(plan_one.skipped_too_short == 1);

        // Disable pad teardrops -> skipped_disabled.
        opt.enable_pads = false;
        const kr::TeardropPlanResult plan_dis = kr::plan_teardrops(pcb, opt);
        REQUIRE(plan_dis.skipped_disabled == 2);
    }
}

TEST_CASE("Teardrops: exact-clearance guard skips unsafe junctions cleanly across obstacle kinds",
          "[teardrops]") {
    SECTION("Tight foreign track triggers ClearanceForeignTrack") {
        // Place foreign GND track at y=14.42 (clears J1 pad r=0.8 at (6,15) and SIG track at y=15,
        // but sits within 0.21 mm of J1's teardrop shoulder).
        const std::string extra =
            "\t(segment (start 6.5 14.35) (end 9.0 14.35) (width 0.25) (layer \"F.Cu\") (net \"GND\") "
            "(uuid \"40000000-0000-4000-8000-000000000001\"))\n";
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra));
        const kr::TeardropPlanResult plan = kr::plan_teardrops(pcb);
        REQUIRE(plan.skipped_for_clearance >= 1);
        REQUIRE(plan.teardrops_generated == 3);  // J1 skipped; via F/B and J2 clean
        bool found_track_skip = false;
        for (const auto& sk : plan.skipped) {
            if (sk.footprint_ref == "J1" && sk.reason == kr::TeardropSkipReason::ClearanceForeignTrack) {
                found_track_skip = true;
                CHECK(sk.observed_clearance_um < sk.required_clearance_um);
            }
        }
        REQUIRE(found_track_skip);
    }

    SECTION("Tight foreign pad, foreign via, foreign filled zone, keepout, NPTH hole, Edge.Cuts, and graphic copper") {
        // 1. Foreign pad beside J1 (6,15)
        {
            const std::string extra =
                "\t(footprint \"Test:Foreign\" (layer \"F.Cu\") (uuid \"41000000-0000-4000-8000-000000000001\") (at 7.2 14.1)\n"
                "\t\t(property \"Reference\" \"R9\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"41000000-0000-4000-8000-000000000002\"))\n"
                "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"41000000-0000-4000-8000-000000000003\"))\n"
                "\t)\n";
            const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
            REQUIRE(plan.skipped_for_clearance == 1);
            REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignPad);
        }
        // 2. Foreign via beside via (16,15)
        {
            const std::string extra =
                "\t(via (at 15.5 14.35) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"GND\") (uuid \"42000000-0000-4000-8000-000000000001\"))\n";
            const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
            REQUIRE(plan.skipped_for_clearance >= 1);
            bool saw_via = false;
            for (const auto& sk : plan.skipped) {
                if (sk.reason == kr::TeardropSkipReason::ClearanceForeignVia) saw_via = true;
            }
            REQUIRE(saw_via);
        }
        // 3. Foreign filled zone beside J1
        {
            const std::string extra =
                "\t(zone (net \"GND\") (layer \"F.Cu\") (uuid \"43000000-0000-4000-8000-000000000001\")\n"
                "\t\t(connect_pads (clearance 0.2)) (min_thickness 0.2) (fill yes)\n"
                "\t\t(polygon (pts (xy 6.6 13.0) (xy 9.0 13.0) (xy 9.0 14.4) (xy 6.6 14.4)))\n"
                "\t\t(filled_polygon (layer \"F.Cu\") (pts (xy 6.6 13.0) (xy 9.0 13.0) (xy 9.0 14.4) (xy 6.6 14.4)))\n"
                "\t)\n";
            const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
            REQUIRE(plan.skipped_for_clearance == 1);
            REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignZone);
        }
        // 4. Keepout zone beside J1
        {
            const std::string extra =
                "\t(zone (net \"\") (layer \"F.Cu\") (name \"KO1\") (uuid \"44000000-0000-4000-8000-000000000001\")\n"
                "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads not_allowed) (copperpour not_allowed) (footprints allowed))\n"
                "\t\t(polygon (pts (xy 6.6 13.5) (xy 9.0 13.5) (xy 9.0 14.45) (xy 6.6 14.45)))\n"
                "\t)\n";
            const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
            REQUIRE(plan.skipped_for_clearance == 1);
            REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceKeepout);
        }
        // 5. NPTH mounting hole beside J1
        {
            const std::string extra =
                "\t(footprint \"Test:MH\" (layer \"F.Cu\") (uuid \"45000000-0000-4000-8000-000000000001\") (at 7.0 13.9)\n"
                "\t\t(property \"Reference\" \"H1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"45000000-0000-4000-8000-000000000002\"))\n"
                "\t\t(pad \"\" np_thru_hole circle (at 0 0) (size 1.0 1.0) (drill 1.0) (layers \"*.Cu\" \"*.Mask\") (uuid \"45000000-0000-4000-8000-000000000003\"))\n"
                "\t)\n";
            const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
            REQUIRE(plan.skipped_for_clearance == 1);
            REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceHole);
        }
        // 6. Board edge cutout line (`gr_line` + `gr_arc` + `gr_circle` + `gr_poly` on Edge.Cuts)
        {
            const std::string extra =
                "\t(gr_line (start 6.5 14.3) (end 8.5 14.3) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") (uuid \"46000000-0000-4000-8000-000000000001\"))\n"
                "\t(gr_arc (start 30 2) (mid 31 3) (end 30 4) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") (uuid \"46000000-0000-4000-8000-000000000002\"))\n"
                "\t(gr_circle (center 35 5) (end 36 5) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") (uuid \"46000000-0000-4000-8000-000000000003\"))\n"
                "\t(gr_poly (pts (xy 33 20) (xy 35 20) (xy 34 22)) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") (uuid \"46000000-0000-4000-8000-000000000004\"))\n";
            const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
            REQUIRE(plan.skipped_for_clearance == 1);
            REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceBoardEdge);
        }
        // 7. Graphic copper polygon on F.Cu
        {
            const std::string extra =
                "\t(gr_rect (start 6.6 13.5) (end 8.0 14.4) (stroke (width 0.1) (type solid)) (fill yes) (layer \"F.Cu\") (uuid \"47000000-0000-4000-8000-000000000001\"))\n";
            const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
            REQUIRE(plan.skipped_for_clearance == 1);
            REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceGraphicCopper);
        }
        // 8. Design rules raising clearance floor skip an otherwise clean neighbor
        {
            const std::string extra =
                "\t(segment (start 6.5 13.95) (end 9.0 13.95) (width 0.25) (layer \"F.Cu\") (net \"GND\") "
                "(uuid \"48000000-0000-4000-8000-000000000001\"))\n";
            const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra));
            REQUIRE(kr::plan_teardrops(pcb).skipped_for_clearance == 0);
            kr::KiCadDesignRules rules;
            rules.board_rules.min_clearance_um = 600.0;
            const auto plan_strict = kr::plan_teardrops(pcb, {}, &rules);
            REQUIRE(plan_strict.skipped_for_clearance >= 1);
        }
    }
}

TEST_CASE("Copperhead fab-rules.max-drill & min-drill audit", "[teardrops][fab-drill]") {
    const std::string raw =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"GND\")\n"
        "\t(footprint \"MountingHole:H9.4\" (layer \"F.Cu\") (uuid \"50000000-0000-4000-8000-000000000001\") (at 50 25)\n"
        "\t\t(property \"Reference\" \"H2\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"50000000-0000-4000-8000-000000000002\"))\n"
        "\t\t(pad \"\" np_thru_hole circle (at 0 0) (size 9.4 9.4) (drill 9.4) (layers \"*.Cu\" \"*.Mask\") (uuid \"50000000-0000-4000-8000-000000000003\"))\n"
        "\t)\n"
        "\t(footprint \"Connector:Slot\" (layer \"F.Cu\") (uuid \"50000000-0000-4000-8000-000000000010\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"50000000-0000-4000-8000-000000000011\"))\n"
        "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.8 1.8) (drill 1.0) (layers \"*.Cu\" \"*.Mask\") (net \"GND\") (uuid \"50000000-0000-4000-8000-000000000012\"))\n"
        "\t\t(pad \"2\" thru_hole oval (at 5 0) (size 2.0 8.0) (drill oval 0.12 7.0) (layers \"*.Cu\" \"*.Mask\") (net \"GND\") (uuid \"50000000-0000-4000-8000-000000000013\"))\n"
        "\t)\n"
        "\t(via (at 20 12) (size 0.3) (drill 0.1) (layers \"F.Cu\" \"B.Cu\") (net \"GND\") (uuid \"50000000-0000-4000-8000-000000000020\"))\n"
        "\t(via (at 22 12) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"GND\") (uuid \"50000000-0000-4000-8000-000000000021\"))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);
    const kr::FabDrillAuditReport rep = kr::audit_fab_drills(pcb);

    REQUIRE_FALSE(rep.passed());
    REQUIRE(rep.total_drills_checked == 5);
    REQUIRE(rep.npth_pad_drills_checked == 1);
    REQUIRE(rep.pth_pad_drills_checked == 2);
    REQUIRE(rep.via_drills_checked == 2);
    REQUIRE(rep.observed_min_drill_um == Approx(100.0));
    REQUIRE(rep.observed_max_drill_um == Approx(9400.0));
    REQUIRE(rep.violations.size() == 4);  // H2 max, J1:2 max (7.0mm), J1:2 min (0.12mm), via min (0.10mm)

    bool caught_h2 = false;
    bool caught_via = false;
    for (const auto& v : rep.violations) {
        CHECK(v.severity == "major");
        if (v.footprint_ref == "H2") {
            caught_h2 = true;
            CHECK(v.rule_id == "fab-rules.max-drill");
            CHECK(v.entity_kind == kr::DrillEntityKind::NpthPad);
            CHECK(v.position_um.x == Approx(50000.0));
            CHECK(v.position_um.y == Approx(25000.0));
            CHECK(v.drill_um == Approx(9400.0));
            CHECK(v.limit_um == Approx(6300.0));
        }
        if (v.entity_kind == kr::DrillEntityKind::Via) {
            caught_via = true;
            CHECK(v.rule_id == "fab-rules.min-drill");
            CHECK(v.position_um.x == Approx(20000.0));
            CHECK(v.position_um.y == Approx(12000.0));
            CHECK(v.drill_um == Approx(100.0));
            CHECK(v.limit_um == Approx(150.0));
        }
    }
    REQUIRE(caught_h2);
    REQUIRE(caught_via);

    // Clean board passes.
    const kr::FabDrillAuditReport clean = kr::audit_fab_drills(
        kr::read_kicad_pcb(make_synthetic_teardrop_board_v10()));
    REQUIRE(clean.passed());
    REQUIRE(clean.total_drills_checked == 2);
}

TEST_CASE("Copperhead decoupling-review.net-uncoupled and proximity PI audit", "[teardrops][decoupling]") {
    SECTION("Canonical net classifiers") {
        CHECK(kr::is_canonical_ground_net("GND"));
        CHECK(kr::is_canonical_ground_net("AGND"));
        CHECK(kr::is_canonical_ground_net("DGND"));
        CHECK(kr::is_canonical_ground_net("VSS"));
        CHECK(kr::is_canonical_ground_net("/Power/GND"));
        CHECK_FALSE(kr::is_canonical_ground_net("GND_DETECT"));
        CHECK_FALSE(kr::is_canonical_ground_net("unconnected-(U1-Pad1)"));

        CHECK(kr::is_canonical_supply_net("+3V3"));
        CHECK(kr::is_canonical_supply_net("+5V"));
        CHECK(kr::is_canonical_supply_net("+1V8"));
        CHECK(kr::is_canonical_supply_net("+1V2"));
        CHECK(kr::is_canonical_supply_net("+5V_USB"));
        CHECK(kr::is_canonical_supply_net("VDD"));
        CHECK(kr::is_canonical_supply_net("VCC"));
        CHECK(kr::is_canonical_supply_net("3V3_DIG"));
        CHECK(kr::is_canonical_supply_net("VDD3V3"));
        CHECK(kr::is_canonical_supply_net("/MCU/VDD_CORE"));
        CHECK_FALSE(kr::is_canonical_supply_net("VCC_EN"));
        CHECK_FALSE(kr::is_canonical_supply_net("VDD_PGOOD"));
        CHECK_FALSE(kr::is_canonical_supply_net("GND"));
        CHECK_FALSE(kr::is_canonical_supply_net("SPI_MOSI"));
    }

    SECTION("Catches net-uncoupled, Euclidean too-far, routed-path too-far, and passes local cap") {
        const std::string raw =
            "(kicad_pcb\n"
            "\t(version 20260206)\n"
            "\t(generator \"pcbnew\")\n"
            "\t(generator_version \"10.0\")\n"
            "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"GND\")\n"
            "\t(net 2 \"+3V3\")\n"
            "\t(net 3 \"+5V\")\n"
            "\t(net 4 \"+1V8\")\n"
            "\t(net 5 \"VDD_ANA\")\n"
            "\t(net 6 \"SIG_A\")\n"
            // Active IC U1 (4 pins): +3V3 (clean local C1 @ 2mm), +5V (far C2 @ 25mm), +1V8 (uncoupled!), GND
            "\t(footprint \"Pkg:QFN4\" (layer \"F.Cu\") (uuid \"60000000-0000-4000-8000-000000000001\") (at 10 10)\n"
            "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"60000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net \"+3V3\") (pinfunction \"VDD33\") (uuid \"60000000-0000-4000-8000-000000000003\"))\n"
            "\t\t(pad \"2\" smd rect (at 0 2) (size 0.8 0.8) (layers \"F.Cu\") (net \"+5V\") (pinfunction \"VDD5\") (uuid \"60000000-0000-4000-8000-000000000004\"))\n"
            "\t\t(pad \"3\" smd rect (at 0 4) (size 0.8 0.8) (layers \"F.Cu\") (net \"+1V8\") (pinfunction \"VDDCORE\") (uuid \"60000000-0000-4000-8000-000000000005\"))\n"
            "\t\t(pad \"4\" smd rect (at 2 0) (size 0.8 0.8) (layers \"F.Cu\") (net \"GND\") (pinfunction \"GND\") (uuid \"60000000-0000-4000-8000-000000000006\"))\n"
            "\t)\n"
            // Active IC IC2 (4 pins): VDD_ANA with C3 physically 3mm away, but meandering 18mm routed copper path
            "\t(footprint \"Pkg:QFN4\" (layer \"F.Cu\") (uuid \"60000000-0000-4000-8000-000000000010\") (at 10 30)\n"
            "\t\t(property \"Reference\" \"IC2\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"60000000-0000-4000-8000-000000000011\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net \"VDD_ANA\") (pinfunction \"AVDD\") (uuid \"60000000-0000-4000-8000-000000000012\"))\n"
            "\t\t(pad \"2\" smd rect (at 0 2) (size 0.8 0.8) (layers \"F.Cu\") (net \"SIG_A\") (uuid \"60000000-0000-4000-8000-000000000013\"))\n"
            "\t\t(pad \"3\" smd rect (at 2 2) (size 0.8 0.8) (layers \"F.Cu\") (net \"SIG_A\") (uuid \"60000000-0000-4000-8000-000000000014\"))\n"
            "\t\t(pad \"4\" smd rect (at 2 0) (size 0.8 0.8) (layers \"F.Cu\") (net \"GND\") (uuid \"60000000-0000-4000-8000-000000000015\"))\n"
            "\t)\n"
            // 2-pin non-IC U99 (ignored: < 4 pins) and connector USB1 (ignored: not U<digit>)
            "\t(footprint \"Pkg:SOT2\" (layer \"F.Cu\") (uuid \"60000000-0000-4000-8000-000000000020\") (at 40 40)\n"
            "\t\t(property \"Reference\" \"U99\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"60000000-0000-4000-8000-000000000021\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net \"+1V8\") (uuid \"60000000-0000-4000-8000-000000000022\"))\n"
            "\t\t(pad \"2\" smd rect (at 2 0) (size 0.8 0.8) (layers \"F.Cu\") (net \"GND\") (uuid \"60000000-0000-4000-8000-000000000023\"))\n"
            "\t)\n"
            // C1: local decoupling on +3V3 -> GND, 2 mm from U1 pin 1 (10, 10)
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"61000000-0000-4000-8000-000000000001\") (at 12 10)\n"
            "\t\t(property \"Reference\" \"C1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"61000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(property \"Value\" \"100nF\" (at 0 1 0) (layer \"F.Fab\") (uuid \"61000000-0000-4000-8000-000000000003\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+3V3\") (uuid \"61000000-0000-4000-8000-000000000004\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"61000000-0000-4000-8000-000000000005\"))\n"
            "\t)\n"
            // C2: distant decoupling on +5V -> GND, 25 mm from U1 pin 2 (10, 12)
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"61000000-0000-4000-8000-000000000010\") (at 35 12)\n"
            "\t\t(property \"Reference\" \"C2\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"61000000-0000-4000-8000-000000000011\"))\n"
            "\t\t(property \"Value\" \"100nF\" (at 0 1 0) (layer \"F.Fab\") (uuid \"61000000-0000-4000-8000-000000000012\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+5V\") (uuid \"61000000-0000-4000-8000-000000000013\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"61000000-0000-4000-8000-000000000014\"))\n"
            "\t)\n"
            // C3: physically 3 mm from IC2 pin 1 (10, 30), routed via long 18 mm detour through B.Cu
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"61000000-0000-4000-8000-000000000020\") (at 13 30)\n"
            "\t\t(property \"Reference\" \"C3\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"61000000-0000-4000-8000-000000000021\"))\n"
            "\t\t(property \"Value\" \"100nF\" (at 0 1 0) (layer \"F.Fab\") (uuid \"61000000-0000-4000-8000-000000000022\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"VDD_ANA\") (uuid \"61000000-0000-4000-8000-000000000023\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"61000000-0000-4000-8000-000000000024\"))\n"
            "\t)\n"
            "\t(segment (start 10 30) (end 10 37.5) (width 0.25) (layer \"F.Cu\") (net \"VDD_ANA\") (uuid \"62000000-0000-4000-8000-000000000001\"))\n"
            "\t(via (at 10 37.5) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"VDD_ANA\") (uuid \"62000000-0000-4000-8000-000000000002\"))\n"
            "\t(segment (start 10 37.5) (end 13 37.5) (width 0.25) (layer \"B.Cu\") (net \"VDD_ANA\") (uuid \"62000000-0000-4000-8000-000000000003\"))\n"
            "\t(via (at 13 37.5) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"VDD_ANA\") (uuid \"62000000-0000-4000-8000-000000000004\"))\n"
            "\t(segment (start 13 37.5) (end 13 30) (width 0.25) (layer \"F.Cu\") (net \"VDD_ANA\") (uuid \"62000000-0000-4000-8000-000000000005\"))\n"
            ")\n";

        const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);
        const kr::DecouplingAuditReport rep = kr::audit_decoupling_proximity(pcb);

        REQUIRE_FALSE(rep.passed());
        REQUIRE(rep.active_ics_checked == 2);
        REQUIRE(rep.decoupling_caps_found == 3);
        REQUIRE(rep.total_ic_supply_pins_checked == 4);
        REQUIRE(rep.coupled_ic_supply_pins == 1);  // U1:+3V3 passes with C1 @ 2mm!
        REQUIRE(rep.uncoupled_rail_findings == 1);
        REQUIRE(rep.distant_decoupling_findings == 2);

        bool saw_uncoupled = false;
        bool saw_euclid_far = false;
        bool saw_routed_far = false;
        for (const auto& f : rep.findings) {
            CHECK(f.severity == "major");
            if (f.ic_ref == "U1" && f.pin_number == "3") {
                saw_uncoupled = true;
                CHECK(f.rule_id == "decoupling-review.net-uncoupled");
                CHECK(f.kind == kr::DecouplingIssueKind::NetUncoupled);
                CHECK(f.net_name == "+1V8");
                CHECK_FALSE(f.euclidean_distance_um.has_value());
            } else if (f.ic_ref == "U1" && f.pin_number == "2") {
                saw_euclid_far = true;
                CHECK(f.rule_id == "decoupling-review.decoupling-too-far");
                CHECK(f.kind == kr::DecouplingIssueKind::DecouplingTooFar);
                CHECK(f.net_name == "+5V");
                CHECK(f.nearest_cap_ref == "C2");
                CHECK(f.distance_basis == "euclidean");
                REQUIRE(f.euclidean_distance_um.has_value());
                CHECK(*f.euclidean_distance_um == Approx(25000.0));
            } else if (f.ic_ref == "IC2" && f.pin_number == "1") {
                saw_routed_far = true;
                CHECK(f.rule_id == "decoupling-review.decoupling-too-far");
                CHECK(f.nearest_cap_ref == "C3");
                CHECK(f.distance_basis == "routed_copper");
                REQUIRE(f.euclidean_distance_um.has_value());
                CHECK(*f.euclidean_distance_um == Approx(3000.0));
                REQUIRE(f.routed_distance_um.has_value());
                CHECK(*f.routed_distance_um == Approx(18000.0));
            }
        }
        REQUIRE(saw_uncoupled);
        REQUIRE(saw_euclid_far);
        REQUIRE(saw_routed_far);

        // Clean pass when excluded nets + explicit routed tolerance allow the remaining rails.
        kr::DecouplingAuditOptions relaxed;
        relaxed.max_distance_mm = 30.0;
        relaxed.max_routed_distance_mm = 20.0;
        relaxed.excluded_nets = {"+1V8"};
        const kr::DecouplingAuditReport clean = kr::audit_decoupling_proximity(pcb, relaxed);
        REQUIRE(clean.passed());
        REQUIRE(clean.coupled_ic_supply_pins == 3);
    }
}

TEST_CASE("Deterministic schema_version = 1 JSON report serialization", "[teardrops][json]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(
        "\t(segment (start 6.5 14.35) (end 9.0 14.35) (width 0.25) (layer \"F.Cu\") (net \"GND\") "
        "(uuid \"70000000-0000-4000-8000-000000000001\"))\n"));
    const kr::TeardropPlanResult td = kr::plan_teardrops(pcb);
    const kr::FabDrillAuditReport drills = kr::audit_fab_drills(pcb);
    const kr::DecouplingAuditReport dec = kr::audit_decoupling_proximity(pcb);

    const std::string j1 = kr::format_teardrop_and_pi_report_json(&td, &drills, &dec, "board\"test\n1");
    const std::string j2 = kr::format_teardrop_and_pi_report_json(&td, &drills, &dec, "board\"test\n1");
    REQUIRE(j1 == j2);
    REQUIRE(j1.find("\"schema_version\": 1") != std::string::npos);
    REQUIRE(j1.find("\"board\": \"board\\\"test\\n1\"") != std::string::npos);
    REQUIRE(j1.find("\"skipped_for_clearance\": 1") != std::string::npos);
    REQUIRE(j1.find("\"fab_drills\": {") != std::string::npos);
    REQUIRE(j1.find("\"decoupling_review\": {") != std::string::npos);

    const std::string jnull = kr::format_teardrop_and_pi_report_json(nullptr, nullptr, nullptr, "");
    REQUIRE(jnull.find("\"teardrops\": null") != std::string::npos);
    REQUIRE(jnull.find("\"fab_drills\": null") != std::string::npos);
    REQUIRE(jnull.find("\"decoupling_review\": null") != std::string::npos);
}

TEST_CASE("Real corpus read-only audits and teardrop lossless round-trip", "[teardrops][corpus]") {
#ifdef KR_SOURCE_DIR
    const std::filesystem::path krt_dir = std::filesystem::path(KR_SOURCE_DIR) / "bench" / "corpus" / "krt";
    if (!std::filesystem::exists(krt_dir)) return;

    for (const char* name : {"flat_hierarchy.kicad_pcb", "glasgow_revC.kicad_pcb", "ulx3s.kicad_pcb"}) {
        const auto p = krt_dir / name;
        if (!std::filesystem::exists(p)) continue;
        const kr::KiCadPcb pcb = kr::read_kicad_pcb_file(p.string());
        const kr::FabDrillAuditReport drills = kr::audit_fab_drills(pcb);
        const kr::DecouplingAuditReport dec = kr::audit_decoupling_proximity(pcb);
        CHECK(drills.total_drills_checked > 0);
        CHECK(dec.active_ics_checked > 0);
        const std::string json = kr::format_teardrop_and_pi_report_json(nullptr, &drills, &dec, name);
        CHECK(json.find("\"schema_version\": 1") != std::string::npos);
    }

    // Routed real board: fb_t2q_human has 1252 segments and 120 vias.
    const auto human_path = krt_dir / "fb_t2q_human.kicad_pcb";
    if (std::filesystem::exists(human_path)) {
        const kr::KiCadPcb pcb = kr::read_kicad_pcb_file(human_path.string());
        kr::TeardropPlanResult plan;
        const std::string out = kr::apply_teardrops_to_pcb_text(pcb, {}, nullptr, &plan);
        CHECK(plan.junctions_evaluated > 0);
        CHECK(plan.teardrops_generated > 0);
        const kr::KiCadPcb reparsed = kr::read_kicad_pcb(out);
        CHECK(reparsed.zones.size() == pcb.zones.size() + static_cast<std::size_t>(plan.teardrops_generated));
    }
#endif
}
