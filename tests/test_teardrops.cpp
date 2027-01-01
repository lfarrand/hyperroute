// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <regex>
#include <string>

#include "kr/kicad_pcb.hpp"
#include "kr/teardrops.hpp"
#include "kr/teardrops_parity.hpp"
#include "kr/length_match.hpp"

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

TEST_CASE("Drill depth uses the actual copper span", "[fab-drill][fab158]") {
    auto pcb = kr::read_kicad_pcb(R"(
        (kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
          (setup (stackup
            (layer "F.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 1" (type "prepreg") (thickness 0.145))
            (layer "In1.Cu" (type "copper") (thickness 0.02))
            (layer "dielectric 2" (type "core") (thickness 1.16))
            (layer "In2.Cu" (type "copper") (thickness 0.02))
            (layer "dielectric 3" (type "prepreg") (thickness 0.145))
            (layer "B.Cu" (type "copper") (thickness 0.035))))
          (via (at 1 1) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu"))
          (via blind (at 2 2) (size 0.4) (drill 0.1) (layers "In1.Cu" "F.Cu"))
          (via blind (at 3 3) (size 0.4) (drill 0.2) (layers "In1.Cu" "In2.Cu")))
    )");
    kr::FabDrillAuditOptions opt;
    opt.min_drill_um = 100;
    opt.max_aspect_ratio = 1.5;
    const auto report = kr::audit_fab_drills(pcb, opt);
    CHECK(report.passed()); // Diameter gate only.
    CHECK(report.options.max_aspect_ratio == 1.5);
    REQUIRE(report.aspect_findings.size() == 3);
    CHECK(report.aspect_findings[0].ratio == 8);
    CHECK(report.aspect_findings[1].depth_um == 200);
    CHECK(report.aspect_findings[1].ratio == 2);
    CHECK(report.aspect_findings[2].ratio == 6);
    CHECK(report.worst_aspect_ratio == 8);
    const auto json = kr::format_teardrop_and_pi_report_json(nullptr, &report, nullptr, "");
    CHECK(json.find("\"worst_ratio\":8.000000") != std::string::npos);
    CHECK(kr::audit_fab_drills(pcb).aspect_findings.empty());
    pcb.stackup.dielectrics.front().thickness_um.reset();
    CHECK(kr::audit_fab_drills(pcb).aspect_skipped == 1);
    pcb.stackup.has_stackup = false;
    const auto skipped = kr::audit_fab_drills(pcb);
    CHECK(skipped.aspect_checked == 0);
    CHECK(skipped.aspect_skipped == 3);
    CHECK_FALSE(skipped.worst_aspect_ratio.has_value());
}

TEST_CASE("KiCad 10 drill spans include both foils and each dielectric ply", "[fab-drill][fab158]") {
    const std::string header = R"(
        (kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal)
                  (8 "In3.Cu" signal) (10 "In4.Cu" signal) (2 "B.Cu" signal))
    )";
    const std::string setup = R"(
          (setup (stackup
            (layer "F.Mask" (type "Top Solder Mask") (thickness 0.011))
            (layer "F.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 1" (type "prepreg") (thickness 0.06) addsublayer (thickness 0.041))
            (layer "In1.Cu" (type "copper") (thickness 0.018))
            (layer "dielectric 2" (type "core") (thickness 0.211))
            (layer "In2.Cu" (type "copper") (thickness 0.023))
            (layer "dielectric 3" (type "prepreg") (thickness 0.744))
            (layer "In3.Cu" (type "copper") (thickness 0.027))
            (layer "dielectric 4" (type "core") (thickness 0.248))
            (layer "In4.Cu" (type "copper") (thickness 0.031))
            (layer "dielectric 5" (type "prepreg") (thickness 0.095))
            (layer "B.Cu" (type "copper") (thickness 0.042))
            (layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.014))))
    )";
    const std::string vias = R"(
          (via blind (at 10 10) (size 0.45) (drill 0.1) (layers "F.Cu" "In2.Cu"))
          (via blind (at 11 10) (size 0.45) (drill 0.1) (layers "In3.Cu" "B.Cu"))
          (via buried (at 12 10) (size 0.45) (drill 0.1) (layers "In1.Cu" "In4.Cu"))
          (via micro (at 13 10) (size 0.45) (drill 0.1) (layers "F.Cu" "In1.Cu"))
          (via micro (at 14 10) (size 0.45) (drill 0.1) (layers "In4.Cu" "B.Cu"))
          (via (at 15 10) (size 0.45) (drill 0.1) (layers "F.Cu" "B.Cu")))
    )";
    auto pcb = kr::read_kicad_pcb(header + setup + vias);
    REQUIRE(pcb.vias.size() == 6);
    CHECK(pcb.vias[2].via_type == "buried");
    kr::FabDrillAuditOptions opt;
    opt.min_drill_um = 100;
    opt.max_aspect_ratio = 1; // Show the depth of every hole.
    const auto report = kr::audit_fab_drills(pcb, opt);
    CHECK(report.passed());
    CHECK(report.aspect_checked == 6);
    REQUIRE(report.aspect_findings.size() == 6);
    const double depths[] = {388, 443, 1302, 154, 168, 1600};
    for (std::size_t i = 0; i < report.aspect_findings.size(); ++i) {
        const auto& finding = report.aspect_findings[i];
        CHECK(finding.position_um.x == 10000.0 + 1000.0 * static_cast<double>(i));
        CHECK(finding.depth_um == Approx(depths[i]));
        CHECK(finding.ratio == Approx(depths[i] / 100));
    }

    // Only the two spans from F.Cu need the second ply of the first gap.
    REQUIRE(pcb.stackup.dielectrics.size() == 6);
    pcb.stackup.dielectrics[1].thickness_um.reset();
    const auto partial = kr::audit_fab_drills(pcb, opt);
    CHECK(partial.aspect_checked == 4);
    CHECK(partial.aspect_skipped == 2);
    REQUIRE(partial.aspect_findings.size() == 4);
    for (const auto& finding : partial.aspect_findings) {
        CHECK(finding.position_um.x != 10000);
        CHECK(finding.position_um.x != 13000);
    }

    // Keep the general thickness and remove the stackup from the input.
    const auto missing = kr::read_kicad_pcb(header + vias);
    const auto skipped = kr::audit_fab_drills(missing, opt);
    CHECK(std::string(skipped.aspect_status()) == "not_run");
    CHECK(skipped.aspect_skipped == 6);
    CHECK_FALSE(skipped.worst_aspect_ratio);
    CHECK(skipped.aspect_findings.empty());
}

TEST_CASE("Manufacturing fab-rules.max-drill & min-drill audit", "[teardrops][fab-drill]") {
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

TEST_CASE("Decoupling-review.net-uncoupled and proximity PI audit", "[teardrops][decoupling]") {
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

        kr::KiCadDesignRules rules;
        rules.netclass_assignments = {{"+3V3", {"Bulk", "Core"}}, {"+5V", {"Bulk"}}, {"VDD_ANA", {"PLL"}}};
        kr::DecouplingAuditOptions limits;
        limits.max_distance_mm_by_class = {{"Core", 1.0}, {"Bulk", 30.0}, {"PLL", 15.0}};
        const auto by_class = kr::audit_decoupling_proximity(pcb, limits, &rules);
        REQUIRE(by_class.findings.size() == 3);
        for (const auto& f : by_class.findings) {
            CHECK(f.net_name != "+5V");
            if (f.net_name == "+3V3") CHECK(f.threshold_um == 1000);
            if (f.net_name == "VDD_ANA") {
                CHECK(f.threshold_um == 15000);
                CHECK(f.distance_basis == "routed_copper");
            }
            if (f.net_name == "+1V8") CHECK(f.threshold_um == 10000);
        }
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

// ---------------------------------------------------------------------------
// Regression tests for PR #227 Copilot Code Review findings (1..11)
// ---------------------------------------------------------------------------

TEST_CASE("Teardrops review regression: convex arc/circle sagitta inflation (Finding 1)",
          "[teardrops][review]") {
    // J1 at (6, 15) has teardrop tip at (7.6, 15) and upper edge near y=14.43 at x=6.6..7.0.
    // Place a 10 mm-radius Edge.Cuts semicircle centered at (6.8, 4.18) so its bottom apex
    // reaches y = 14.18 (~0.25 mm from teardrop < 0.31 mm edge clearance), right between chord endpoints.
    SECTION("Large-radius Edge.Cuts gr_arc triggers ClearanceBoardEdge with sagitta inflation") {
        // Semicircle center (6.8, 4.18), radius 10 mm: start (-3.2, 4.18), mid (6.8, 14.18), end (16.8, 4.18).
        const std::string extra =
            "\t(gr_arc (start -3.2 4.18) (mid 6.8 14.18) (end 16.8 4.18) "
            "(stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") "
            "(uuid \"81000000-0000-4000-8000-000000000001\"))\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
        REQUIRE(plan.skipped_for_clearance >= 1);
        bool caught = false;
        for (const auto& sk : plan.skipped) {
            if (sk.footprint_ref == "J1" && sk.reason == kr::TeardropSkipReason::ClearanceBoardEdge) {
                caught = true;
            }
        }
        REQUIRE(caught);
    }

    SECTION("Large-radius Edge.Cuts gr_circle triggers ClearanceBoardEdge with sagitta inflation") {
        // Circle center (6.8, 4.18), radius 10 mm -> bottom edge y = 14.18 (at chord midpoint for 32 steps).
        const std::string extra =
            "\t(gr_circle (center 6.8 4.18) (end 16.8 4.18) "
            "(stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") "
            "(uuid \"81000000-0000-4000-8000-000000000002\"))\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
        REQUIRE(plan.skipped_for_clearance >= 1);
        bool caught = false;
        for (const auto& sk : plan.skipped) {
            if (sk.footprint_ref == "J1" && sk.reason == kr::TeardropSkipReason::ClearanceBoardEdge) {
                caught = true;
            }
        }
        REQUIRE(caught);
    }
}

TEST_CASE("Teardrops review regression: filled graphic rect and poly stroke copper clearance (Finding 2)",
          "[teardrops][review]") {
    // J1 teardrop shoulder at x=6.309 is at y=14.297; at x=6.6..7.0 top edge slopes down from 14.43 to 14.61.
    // Place filled gr_rect / gr_poly with bottom interior edge at y=14.07 (227 um from y=14.297,
    // which would pass 210 um guard without stroke) and 0.1 mm stroke (50 um half-stroke -> true gap 177 um < 210 um).
    SECTION("Filled gr_rect with 0.1 mm stroke is caught") {
        const std::string extra =
            "\t(gr_rect (start 6.2 13.0) (end 6.5 14.07) (stroke (width 0.1) (type solid)) "
            "(fill yes) (layer \"F.Cu\") (uuid \"82000000-0000-4000-8000-000000000001\"))\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
        REQUIRE(plan.skipped_for_clearance == 1);
        REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceGraphicCopper);
    }

    SECTION("Filled gr_poly with 0.1 mm stroke is caught") {
        const std::string extra =
            "\t(gr_poly (pts (xy 6.2 13.0) (xy 6.5 13.0) (xy 6.5 14.07) (xy 6.2 14.07)) "
            "(stroke (width 0.1) (type solid)) (fill yes) (layer \"F.Cu\") "
            "(uuid \"82000000-0000-4000-8000-000000000002\"))\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
        REQUIRE(plan.skipped_for_clearance == 1);
        REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceGraphicCopper);
    }
}

TEST_CASE("Teardrops review regression: scoped layer_constraints and .kicad_dru custom rules (Findings 3 & 4)",
          "[teardrops][review]") {
    // Foreign GND track at y=13.95 is ~370 um from J1's teardrop (passes 210 um default, fails 600 um rule).
    const std::string extra =
        "\t(segment (start 6.3 13.95) (end 9.0 13.95) (width 0.25) (layer \"F.Cu\") (net \"GND\") "
        "(uuid \"83000000-0000-4000-8000-000000000001\"))\n";
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra));
    REQUIRE(kr::plan_teardrops(pcb).skipped_for_clearance == 0);

    SECTION("Finding 3: outer layer_constraint raises floor on F.Cu; unrelated net_pattern does not reject SIG") {
        kr::KiCadDesignRules outer_rules;
        kr::KiCadLayerConstraint lc;
        lc.name = "OuterClr";
        lc.layer_pattern = "outer";
        lc.min_clearance_um = 600.0;
        outer_rules.layer_constraints.push_back(lc);
        const auto p_outer = kr::plan_teardrops(pcb, {}, &outer_rules);
        REQUIRE(p_outer.skipped_for_clearance >= 1);

        // inner constraint must NOT reject F.Cu (outer layer).
        kr::KiCadDesignRules inner_rules;
        lc.layer_pattern = "inner";
        inner_rules.layer_constraints.push_back(lc);
        REQUIRE(kr::plan_teardrops(pcb, {}, &inner_rules).skipped_for_clearance == 0);

        // Literal F.Cu constraint scoped to net_pattern "HV*" must NOT reject SIG/GND.
        kr::KiCadDesignRules scoped_rules;
        lc.layer_pattern = "F.Cu";
        lc.net_pattern = "HV*";
        scoped_rules.layer_constraints.push_back(lc);
        REQUIRE(kr::plan_teardrops(pcb, {}, &scoped_rules).skipped_for_clearance == 0);

        // Scoped to "S*" matches SIG and skips!
        scoped_rules.layer_constraints[0].net_pattern = "S*";
        REQUIRE(kr::plan_teardrops(pcb, {}, &scoped_rules).skipped_for_clearance >= 1);
    }

    SECTION("Finding 4: .kicad_dru custom_rules enforced and unsupported conditions conservatively refused") {
        // Matching custom rule on A.NetName == 'SIG' skips the 370 um track.
        kr::KiCadDesignRules dru_match;
        kr::KiCadDruRule r;
        r.name = "SIG_Clr";
        r.condition = "A.NetName == 'SIG' && B.Type == 'Track'";
        kr::KiCadDruConstraint c;
        c.kind = "clearance";
        c.min_um = 600.0;
        r.constraints.push_back(c);
        dru_match.custom_rules.push_back(r);
        const auto p_match = kr::plan_teardrops(pcb, {}, &dru_match);
        REQUIRE(p_match.skipped_for_clearance >= 1);
        CHECK(p_match.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignTrack);

        // Non-matching custom rule on A.NetName == 'UNRELATED' leaves junction clean.
        kr::KiCadDesignRules dru_nomatch = dru_match;
        dru_nomatch.custom_rules[0].condition = "A.NetName == 'UNRELATED'";
        REQUIRE(kr::plan_teardrops(pcb, {}, &dru_nomatch).skipped_for_clearance == 0);

        // Unsupported condition A.insideArea('KeepClean') explicitly refuses with UnsupportedCustomRule.
        kr::KiCadDesignRules dru_unsup = dru_match;
        dru_unsup.custom_rules[0].name = "Area_Clr";
        dru_unsup.custom_rules[0].condition = "A.insideArea('KeepClean')";
        const auto p_unsup = kr::plan_teardrops(pcb, {}, &dru_unsup);
        REQUIRE(p_unsup.teardrops_generated == 0);
        REQUIRE(p_unsup.skipped_for_clearance == 4);
        CHECK(p_unsup.skipped[0].reason == kr::TeardropSkipReason::UnsupportedCustomRule);
        CHECK(std::string(kr::teardrop_skip_reason_name(p_unsup.skipped[0].reason)) ==
              "unsupported_custom_rule");
    }
}

TEST_CASE("Teardrops review regression: rotated offset oval NPTH drill slot capsule (Finding 5)",
          "[teardrops][review]") {
    // The slot ends at y = 13.7 mm. The offset moves only the copper to y = 14.2 mm.
    const std::string extra =
        "\t(footprint \"Test:SlotMH\" (layer \"F.Cu\") (uuid \"85000000-0000-4000-8000-000000000001\") (at 6.5 12.2)\n"
        "\t\t(property \"Reference\" \"H9\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"85000000-0000-4000-8000-000000000002\"))\n"
        "\t\t(pad \"\" np_thru_hole oval (at 0 0 90) (size 3.0 0.6) (drill oval 3.0 0.6 (offset -0.5 0)) "
        "(layers \"*.Cu\" \"*.Mask\") (uuid \"85000000-0000-4000-8000-000000000003\"))\n"
        "\t)\n";
    const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
    REQUIRE(plan.skipped_for_clearance == 0);

    // Move the drill near J1 and reverse the copper offset. The hole must now block J1.
    auto near = extra;
    near.replace(near.find("12.2"), 4, "12.7");
    near.erase(near.find("-0.5"), 1);
    const auto blocked = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(near)));
    REQUIRE(blocked.skipped_for_clearance == 1);
    REQUIRE(blocked.skipped.at(0).footprint_ref == "J1");
    REQUIRE(blocked.skipped.at(0).reason == kr::TeardropSkipReason::ClearanceHole);
}

TEST_CASE("The pad offset moves the copper boundary relative to the track endpoint", "[teardrops]") {
    auto pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10());
    auto& pad = pcb.footprints.at(0).pads.at(0);
    SECTION("Round pad") { pad.pad_shape = "circle"; }
    SECTION("Rectangular pad") { pad.pad_shape = "rect"; }
    pad.rotation_deg = 90;
    const auto original = kr::plan_teardrops(pcb);
    pad.drill_offset_um = {0, 250};
    const auto shifted = kr::plan_teardrops(pcb);
    REQUIRE(shifted.generated.size() == original.generated.size());
    const auto at_j1 = [](const auto& td) { return td.footprint_ref == "J1"; };
    const auto before = std::find_if(original.generated.begin(), original.generated.end(), at_j1);
    const auto after = std::find_if(shifted.generated.begin(), shifted.generated.end(), at_j1);
    REQUIRE(before != original.generated.end());
    REQUIRE(after != shifted.generated.end());
    CHECK(after->anchor_pos_um.x == Approx(6000));
    CHECK(after->tip_pos_um.x == Approx(before->tip_pos_um.x + 250));
}

TEST_CASE("The offset moves a rotated custom pad primitive into the teardrop", "[teardrops]") {
    const auto extra = R"pcb(
        (footprint "Test:Custom" (layer "F.Cu") (at 6.6 13.4)
            (property "Reference" "J3")
            (pad "1" thru_hole custom (at 0 0 270) (size 0.8 0.8)
                (drill 0.1 (offset 0.3 0)) (layers "*.Cu") (net "GND")
                (options (anchor circle))
                (primitives (gr_line (start 0 0) (end 0.9 0) (width 0.1)))))
    )pcb";
    const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
    REQUIRE(plan.skipped_for_clearance == 1);
    CHECK(plan.skipped.at(0).footprint_ref == "J1");
    CHECK(plan.skipped.at(0).reason == kr::TeardropSkipReason::ClearanceForeignPad);
}

TEST_CASE("Teardrops review regression: native routed (arc ...) copper tracks (Finding 6)",
          "[teardrops][review]") {
    // Foreign GND routed (arc ...) dipping down to y=14.32 right above J1's teardrop shoulder.
    const std::string extra =
        "\t(arc (start 5.5 13.5) (mid 6.8 14.32) (end 8.1 13.5) (width 0.25) (layer \"F.Cu\") "
        "(net \"GND\") (uuid \"86000000-0000-4000-8000-000000000001\"))\n";
    const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
    REQUIRE(plan.skipped_for_clearance == 1);
    REQUIRE(plan.skipped[0].footprint_ref == "J1");
    REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignTrack);
}

TEST_CASE("Teardrops review regression: multiline pad with shared-line UUID is idempotent (Finding 7)",
          "[teardrops][review]") {
    const std::string raw =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"SIG\")\n"
        "\t(footprint \"Test:PTH\" (layer \"F.Cu\") (uuid \"87000000-0000-4000-8000-000000000001\") (at 6 15)\n"
        "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"87000000-0000-4000-8000-000000000002\"))\n"
        "\t\t(pad \"1\" thru_hole circle\n"
        "\t\t\t(at 0 0) (size 1.6 1.6) (drill 0.8)\n"
        "\t\t\t(layers \"*.Cu\" \"*.Mask\")\n"
        "\t\t\t(net \"SIG\") (uuid \"87000000-0000-4000-8000-000000000003\")\n"
        "\t\t)\n"
        "\t)\n"
        "\t(segment (start 6 15) (end 14 15) (width 0.25) (layer \"F.Cu\") (net \"SIG\") "
        "(uuid \"87000000-0000-4000-8000-000000000004\"))\n"
        ")\n";
    const kr::KiCadPcb pcb1 = kr::read_kicad_pcb(raw);
    const std::string out1 = kr::apply_teardrops_to_pcb_text(pcb1);
    const kr::KiCadPcb pcb2 = kr::read_kicad_pcb(out1);
    const std::string out2 = kr::apply_teardrops_to_pcb_text(pcb2);
    REQUIRE(out2 == out1);
}

TEST_CASE("Decoupling review regression: T-junction splits, layer/shape attachment, and per-cap metric consistency (Findings 8, 9, 10, 11)",
          "[teardrops][decoupling][review]") {
    SECTION("Finding 8: interior T-junction splits segment and computes exact 15 mm routed path") {
        // U1 pin 1 at (10, 10) -> segment (10,10)->(10,22) on F.Cu, tapped at interior (10,16)
        // by branch (10,16)->(13,16)->(13,10) to C1 at (13,10). Euclidean = 3 mm, routed = 6+3+6 = 15 mm!
        const std::string raw =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\") (generator_version \"10.0\")\n"
            "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"GND\") (net 2 \"+3V3\")\n"
            "\t(footprint \"Pkg:QFN4\" (layer \"F.Cu\") (uuid \"88000000-0000-4000-8000-000000000001\") (at 10 10)\n"
            "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"88000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+3V3\") (uuid \"88000000-0000-4000-8000-000000000003\"))\n"
            "\t\t(pad \"2\" smd rect (at 0 2) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"88000000-0000-4000-8000-000000000004\"))\n"
            "\t\t(pad \"3\" smd rect (at 2 2) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"88000000-0000-4000-8000-000000000005\"))\n"
            "\t\t(pad \"4\" smd rect (at 2 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"88000000-0000-4000-8000-000000000006\"))\n"
            "\t)\n"
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"88000000-0000-4000-8000-000000000010\") (at 13 10)\n"
            "\t\t(property \"Reference\" \"C1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"88000000-0000-4000-8000-000000000011\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+3V3\") (uuid \"88000000-0000-4000-8000-000000000012\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"88000000-0000-4000-8000-000000000013\"))\n"
            "\t)\n"
            "\t(segment (start 10 10) (end 10 22) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"88000000-0000-4000-8000-000000000020\"))\n"
            "\t(segment (start 10 16) (end 13 16) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"88000000-0000-4000-8000-000000000021\"))\n"
            "\t(segment (start 13 16) (end 13 10) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"88000000-0000-4000-8000-000000000022\"))\n"
            ")\n";
        const auto rep = kr::audit_decoupling_proximity(kr::read_kicad_pcb(raw));
        REQUIRE_FALSE(rep.passed());
        REQUIRE(rep.findings.size() == 1);
        CHECK(rep.findings[0].distance_basis == "routed_copper");
        REQUIRE(rep.findings[0].routed_distance_um.has_value());
        CHECK(*rep.findings[0].routed_distance_um == Approx(15000.0));
    }

    SECTION("Finding 9: F.Cu SMD pad does not jump to B.Cu without a via or across an air gap") {
        // B.Cu shortcut (10,10)->(13,10) has NO via to F.Cu; real F.Cu detour is 17 mm!
        // Also an unconnected F.Cu stub starts at (10.45, 10) (outside 0.4 mm pad half-width 0.2 + 0.125 = 0.325 mm).
        const std::string raw =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\") (generator_version \"10.0\")\n"
            "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"GND\") (net 2 \"+3V3\")\n"
            "\t(footprint \"Pkg:QFN4\" (layer \"F.Cu\") (uuid \"89000000-0000-4000-8000-000000000001\") (at 10 10)\n"
            "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"89000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"+3V3\") (uuid \"89000000-0000-4000-8000-000000000003\"))\n"
            "\t\t(pad \"2\" smd rect (at 0 2) (size 0.4 0.4) (layers \"F.Cu\") (net \"GND\") (uuid \"89000000-0000-4000-8000-000000000004\"))\n"
            "\t\t(pad \"3\" smd rect (at 2 2) (size 0.4 0.4) (layers \"F.Cu\") (net \"GND\") (uuid \"89000000-0000-4000-8000-000000000005\"))\n"
            "\t\t(pad \"4\" smd rect (at 2 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"GND\") (uuid \"89000000-0000-4000-8000-000000000006\"))\n"
            "\t)\n"
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"89000000-0000-4000-8000-000000000010\") (at 13 10)\n"
            "\t\t(property \"Reference\" \"C1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"89000000-0000-4000-8000-000000000011\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"+3V3\") (uuid \"89000000-0000-4000-8000-000000000012\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"GND\") (uuid \"89000000-0000-4000-8000-000000000013\"))\n"
            "\t)\n"
            "\t(segment (start 10 10) (end 13 10) (width 0.25) (layer \"B.Cu\") (net \"+3V3\") (uuid \"89000000-0000-4000-8000-000000000020\"))\n"
            "\t(segment (start 10.45 10) (end 13 10) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"89000000-0000-4000-8000-000000000021\"))\n"
            "\t(segment (start 10 10) (end 10 17) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"89000000-0000-4000-8000-000000000022\"))\n"
            "\t(segment (start 10 17) (end 13 17) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"89000000-0000-4000-8000-000000000023\"))\n"
            "\t(segment (start 13 17) (end 13 10) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"89000000-0000-4000-8000-000000000024\"))\n"
            ")\n";
        const auto rep = kr::audit_decoupling_proximity(kr::read_kicad_pcb(raw));
        REQUIRE_FALSE(rep.passed());
        REQUIRE(rep.findings.size() == 1);
        CHECK(rep.findings[0].distance_basis == "routed_copper");
        REQUIRE(rep.findings[0].routed_distance_um.has_value());
        CHECK(*rep.findings[0].routed_distance_um == Approx(17000.0));
    }

    SECTION("Findings 10 & 11: Euclidean and routed distances always belong to the named capacitor") {
        // Rail +5V (Finding 10): C1 at 12 mm Euclidean (unrouted!), C2 at 15 mm Euclidean (routed 16 mm).
        // Euclidean finding must name C1 (12 mm) and report routed_distance_um == nullopt (NOT C2's 16 mm).
        // Rail +3V3 (Finding 11): C3 at 3 mm Euclidean (routed 21 mm), C4 at 8 mm Euclidean (routed 14 mm).
        // Routed finding must name C4 (14 mm) and report euclidean_distance_um == 8 mm (NOT C3's 3 mm).
        const std::string raw =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\") (generator_version \"10.0\")\n"
            "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"GND\") (net 2 \"+5V\") (net 3 \"+3V3\")\n"
            "\t(footprint \"Pkg:QFN4\" (layer \"F.Cu\") (uuid \"90000000-0000-4000-8000-000000000001\") (at 10 10)\n"
            "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"90000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+5V\") (uuid \"90000000-0000-4000-8000-000000000003\"))\n"
            "\t\t(pad \"2\" smd rect (at 0 10) (size 0.6 0.6) (layers \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000004\"))\n"
            "\t\t(pad \"3\" smd rect (at 2 10) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"90000000-0000-4000-8000-000000000005\"))\n"
            "\t\t(pad \"4\" smd rect (at 2 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"90000000-0000-4000-8000-000000000006\"))\n"
            "\t)\n"
            // C1 (+5V, 12 mm from U1:1, unrouted)
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"90000000-0000-4000-8000-000000000010\") (at 22 10)\n"
            "\t\t(property \"Reference\" \"C1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"90000000-0000-4000-8000-000000000011\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+5V\") (uuid \"90000000-0000-4000-8000-000000000012\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"90000000-0000-4000-8000-000000000013\"))\n"
            "\t)\n"
            // C2 (+5V, 15 mm from U1:1, routed 16 mm)
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"90000000-0000-4000-8000-000000000020\") (at 25 10)\n"
            "\t\t(property \"Reference\" \"C2\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"90000000-0000-4000-8000-000000000021\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+5V\") (uuid \"90000000-0000-4000-8000-000000000022\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"90000000-0000-4000-8000-000000000023\"))\n"
            "\t)\n"
            "\t(segment (start 10 10) (end 10 9.5) (width 0.25) (layer \"F.Cu\") (net \"+5V\") (uuid \"90000000-0000-4000-8000-000000000024\"))\n"
            "\t(segment (start 10 9.5) (end 25 9.5) (width 0.25) (layer \"F.Cu\") (net \"+5V\") (uuid \"90000000-0000-4000-8000-000000000025\"))\n"
            "\t(segment (start 25 9.5) (end 25 10) (width 0.25) (layer \"F.Cu\") (net \"+5V\") (uuid \"90000000-0000-4000-8000-000000000026\"))\n"
            // C3 (+3V3, 3 mm from U1:2 (10,20), routed 21 mm)
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"90000000-0000-4000-8000-000000000030\") (at 13 20)\n"
            "\t\t(property \"Reference\" \"C3\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"90000000-0000-4000-8000-000000000031\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000032\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"90000000-0000-4000-8000-000000000033\"))\n"
            "\t)\n"
            "\t(segment (start 10 20) (end 10 29) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000034\"))\n"
            "\t(segment (start 10 29) (end 13 29) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000035\"))\n"
            "\t(segment (start 13 29) (end 13 20) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000036\"))\n"
            // C4 (+3V3, 8 mm from U1:2 (10,20), routed 14 mm)
            "\t(footprint \"Cap:0402\" (layer \"F.Cu\") (uuid \"90000000-0000-4000-8000-000000000040\") (at 18 20)\n"
            "\t\t(property \"Reference\" \"C4\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"90000000-0000-4000-8000-000000000041\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000042\"))\n"
            "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"90000000-0000-4000-8000-000000000043\"))\n"
            "\t)\n"
            "\t(segment (start 10 20) (end 10 17) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000044\"))\n"
            "\t(segment (start 10 17) (end 18 17) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000045\"))\n"
            "\t(segment (start 18 17) (end 18 20) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"90000000-0000-4000-8000-000000000046\"))\n"
            ")\n";
        const auto rep = kr::audit_decoupling_proximity(kr::read_kicad_pcb(raw));
        REQUIRE(rep.findings.size() == 2);
        bool checked_5v = false;
        bool checked_3v3 = false;
        for (const auto& f : rep.findings) {
            if (f.net_name == "+5V") {
                checked_5v = true;
                CHECK(f.distance_basis == "euclidean");
                CHECK(f.nearest_cap_ref == "C1");
                REQUIRE(f.euclidean_distance_um.has_value());
                CHECK(*f.euclidean_distance_um == Approx(12000.0));
                CHECK_FALSE(f.routed_distance_um.has_value());  // C1 is unrouted; must NOT report C2's 16 mm!
            } else if (f.net_name == "+3V3") {
                checked_3v3 = true;
                CHECK(f.distance_basis == "routed_copper");
                CHECK(f.nearest_cap_ref == "C4");
                REQUIRE(f.routed_distance_um.has_value());
                CHECK(*f.routed_distance_um == Approx(14000.0));
                REQUIRE(f.euclidean_distance_um.has_value());
                CHECK(*f.euclidean_distance_um == Approx(8000.0));  // Euclidean to C4, NOT C3's 3 mm!
            }
        }
        REQUIRE(checked_5v);
        REQUIRE(checked_3v3);
    }
}

// ---------------------------------------------------------------------------
// Regression tests for PR #227 Round-2 Copilot Code Review findings (1..6)
// ---------------------------------------------------------------------------

TEST_CASE("Teardrops round-2 regression: signed literals and +/- in .kicad_dru terminate cleanly (Finding 1)",
          "[teardrops][review]") {
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10());
    for (const char* cond : {
             "A.NetName == 'SIG' && -1 < 0",
             "A.NetName == 'SIG' + 'X'",
             "-0.5 == +0.5",
         }) {
        kr::KiCadDesignRules rules;
        kr::KiCadDruRule r;
        r.name = "SignedExprRule";
        r.condition = cond;
        kr::KiCadDruConstraint c;
        c.kind = "clearance";
        c.min_um = 600.0;
        r.constraints.push_back(c);
        rules.custom_rules.push_back(r);

        const auto plan = kr::plan_teardrops(pcb, {}, &rules);
        REQUIRE(plan.teardrops_generated == 0);
        REQUIRE(plan.skipped_for_clearance == 4);
        CHECK(plan.skipped[0].reason == kr::TeardropSkipReason::UnsupportedCustomRule);
    }
}

TEST_CASE("Teardrops round-2 regression: custom pad copper (primitives ...) and conservative fallback (Finding 2)",
          "[teardrops][review]") {
    // Tiny 0.15 mm anchor at (6.6, 13.7) sits ~0.65 mm above J1's teardrop (would pass if only anchor checked),
    // while its rotated custom polygon primitive extends downward to y = 14.35 (< 0.21 mm clearance).
    SECTION("Rotated custom pad gr_poly primitive triggers ClearanceForeignPad") {
        const std::string extra =
            "\t(footprint \"Test:CustomPad\" (layer \"F.Cu\") (uuid \"91000000-0000-4000-8000-000000000001\") (at 6.6 13.7)\n"
            "\t\t(property \"Reference\" \"R10\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"91000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd custom (at 0 0 270) (size 0.15 0.15) (layers \"F.Cu\") (net \"GND\")\n"
            "\t\t\t(options (clearance outline) (anchor circle))\n"
            "\t\t\t(primitives\n"
            "\t\t\t\t(gr_poly (pts (xy 0.0 -0.2) (xy 0.65 -0.2) (xy 0.65 0.2) (xy 0.0 0.2)) (width 0) (fill yes))\n"
            "\t\t\t)\n"
            "\t\t\t(uuid \"91000000-0000-4000-8000-000000000003\")\n"
            "\t\t)\n"
            "\t)\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
        REQUIRE(plan.skipped_for_clearance == 1);
        REQUIRE(plan.skipped[0].footprint_ref == "J1");
        REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignPad);
    }

    SECTION("Custom pad with rect, line, arc, and circle primitives exercises all primitive extractors") {
        const std::string extra =
            "\t(footprint \"Test:CustomAll\" (layer \"F.Cu\") (uuid \"91100000-0000-4000-8000-000000000001\") (at 6.6 13.6)\n"
            "\t\t(property \"Reference\" \"R11\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"91100000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd custom (at 0 0) (size 0.15 0.15) (layers \"F.Cu\") (net \"GND\")\n"
            "\t\t\t(primitives\n"
            "\t\t\t\t(gr_rect (start -0.2 0.0) (end 0.2 0.75) (stroke (width 0.05) (type solid)) (fill yes))\n"
            "\t\t\t\t(gr_line (start -0.3 -0.5) (end 0.3 -0.5) (stroke (width 0.1) (type solid)))\n"
            "\t\t\t\t(gr_arc (start -0.3 -0.8) (mid 0.0 -1.0) (end 0.3 -0.8) (stroke (width 0.1) (type solid)))\n"
            "\t\t\t\t(gr_circle (center 0.0 -1.4) (end 0.2 -1.4) (stroke (width 0.05) (type solid)) (fill no))\n"
            "\t\t\t\t(gr_circle (center 0.5 -1.4) (end 0.65 -1.4) (width 0) (fill yes))\n"
            "\t\t\t)\n"
            "\t\t\t(uuid \"91100000-0000-4000-8000-000000000003\")\n"
            "\t\t)\n"
            "\t)\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
        REQUIRE(plan.skipped_for_clearance == 1);
        REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignPad);
    }

    SECTION("Unsupported custom pad primitive (gr_curve) is conservatively refused") {
        const std::string extra =
            "\t(footprint \"Test:CustomBezier\" (layer \"F.Cu\") (uuid \"91200000-0000-4000-8000-000000000001\") (at 20 5)\n"
            "\t\t(property \"Reference\" \"R12\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"91200000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd custom (at 0 0) (size 0.2 0.2) (layers \"F.Cu\") (net \"GND\")\n"
            "\t\t\t(primitives (gr_curve (pts (xy 0 0) (xy 1 0) (xy 1 1) (xy 2 1)) (width 0.1)))\n"
            "\t\t\t(uuid \"91200000-0000-4000-8000-000000000003\")\n"
            "\t\t)\n"
            "\t)\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
        REQUIRE(plan.skipped_for_clearance >= 2);  // both F.Cu junctions refused safely
        CHECK(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignPad);
    }
}

TEST_CASE("Teardrops round-2 regression: pad-level and inherited footprint (clearance ...) overrides (Finding 3)",
          "[teardrops][review]") {
    // Foreign pad at (6.5, 13.7) with size 0.6x0.6 has bottom edge at y=14.0 (~0.35 mm from J1 teardrop:
    // clean under default 0.21 mm clearance, violated under 0.60 mm local clearance override).
    const std::string base_pad =
        "\t(footprint \"Test:LocalClr\" (layer \"F.Cu\") (uuid \"92000000-0000-4000-8000-000000000001\") (at 6.5 13.7)\n"
        "\t\t(property \"Reference\" \"R20\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"92000000-0000-4000-8000-000000000002\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"92000000-0000-4000-8000-000000000003\"))\n"
        "\t)\n";
    REQUIRE(kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(base_pad))).skipped_for_clearance == 0);

    SECTION("Pad-level (clearance 0.6) override skips unsafe teardrop") {
        const std::string with_pad_clr =
            "\t(footprint \"Test:LocalClr\" (layer \"F.Cu\") (uuid \"92000000-0000-4000-8000-000000000001\") (at 6.5 13.7)\n"
            "\t\t(property \"Reference\" \"R20\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"92000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (clearance 0.6) (uuid \"92000000-0000-4000-8000-000000000003\"))\n"
            "\t)\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(with_pad_clr)));
        REQUIRE(plan.skipped_for_clearance == 1);
        REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignPad);
    }

    SECTION("Footprint-level (clearance 0.6) inherited by pad skips unsafe teardrop") {
        const std::string with_fp_clr =
            "\t(footprint \"Test:LocalClr\" (layer \"F.Cu\") (uuid \"92000000-0000-4000-8000-000000000001\") (at 6.5 13.7)\n"
            "\t\t(clearance 0.6)\n"
            "\t\t(property \"Reference\" \"R20\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"92000000-0000-4000-8000-000000000002\"))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"92000000-0000-4000-8000-000000000003\"))\n"
            "\t)\n";
        const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(with_fp_clr)));
        REQUIRE(plan.skipped_for_clearance == 1);
        REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceForeignPad);
    }
}

TEST_CASE("Teardrops round-2 regression: scoped custom hole_clearance evaluated on foreign vias (Finding 4)",
          "[teardrops][review]") {
    // Foreign OTHER via at (6.5, 13.85) with copper diameter 0.4 mm (r=0.2) and drill 0.2 mm (r=0.1).
    // J1 teardrop upper edge at x=6.5 is at y=14.382 -> copper gap ~0.33 mm (> 0.21 mm clean),
    // drill gap ~0.43 mm (> 0.26 mm default hole clearance, but < 0.61 mm under scoped 0.6 mm rule!).
    const std::string extra =
        "\t(via (at 6.5 13.85) (size 0.4) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net \"OTHER\") "
        "(uuid \"93000000-0000-4000-8000-000000000001\"))\n";
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra));
    REQUIRE(kr::plan_teardrops(pcb).skipped_for_clearance == 0);

    kr::KiCadDesignRules rules;
    kr::KiCadDruRule r;
    r.name = "OtherViaHoleClr";
    r.condition = "A.NetName == 'OTHER'";
    kr::KiCadDruConstraint c;
    c.kind = "hole_clearance";
    c.min_um = 600.0;
    r.constraints.push_back(c);
    rules.custom_rules.push_back(r);

    const auto plan = kr::plan_teardrops(pcb, {}, &rules);
    REQUIRE(plan.skipped_for_clearance == 1);
    REQUIRE(plan.skipped[0].footprint_ref == "J1");
    REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceHole);

    // Same rule scoped to an unrelated net must NOT reject the junction.
    rules.custom_rules[0].condition = "A.NetName == 'UNRELATED'";
    REQUIRE(kr::plan_teardrops(pcb, {}, &rules).skipped_for_clearance == 0);
}

TEST_CASE("Teardrops round-2 regression: footprint-nested keepout zones enforced (Finding 5)",
          "[teardrops][review]") {
    // Footprint-nested rule area (board-absolute coordinates, matching KiCad .kicad_pcb format)
    // forbidding copper pours right beside J1's teardrop on F.Cu.
    const std::string extra =
        "\t(footprint \"Test:KeepoutFP\" (layer \"F.Cu\") (uuid \"94000000-0000-4000-8000-000000000001\") (at 7.5 13.9)\n"
        "\t\t(property \"Reference\" \"J9\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"94000000-0000-4000-8000-000000000002\"))\n"
        "\t\t(zone (layers \"F&B.Cu\") (uuid \"94000000-0000-4000-8000-000000000003\")\n"
        "\t\t\t(keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints not_allowed))\n"
        "\t\t\t(polygon (pts (xy 6.6 13.5) (xy 8.5 13.5) (xy 8.5 14.45) (xy 6.6 14.45)))\n"
        "\t\t)\n"
        "\t)\n";
    const auto plan = kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra)));
    REQUIRE(plan.skipped_for_clearance == 1);
    REQUIRE(plan.skipped[0].footprint_ref == "J1");
    REQUIRE(plan.skipped[0].reason == kr::TeardropSkipReason::ClearanceKeepout);
}

TEST_CASE("Teardrops use the cutouts of keepouts and of teardrop zones without a fill", "[teardrops][zone_cutouts]") {
    const std::string outer = "(polygon (pts (xy -90 -90) (xy 190 -90) (xy 190 190) (xy -90 190)))";
    const std::string cutout = "(polygon (pts (xy -80 -80) (xy 180 -80) (xy 180 180) (xy -80 180)))";
    const std::string keepout = "(zone (layers \"F&B.Cu\") (uuid \"94000000-0000-4000-8000-000000000013\")"
                                "(keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour not_allowed)"
                                " (footprints allowed)) ";
    const std::string part = "(footprint \"Test:K\" (layer \"F.Cu\") (uuid \"94000000-0000-4000-8000-000000000011\")"
                             " (at 7.5 13.9) (property \"Reference\" \"J9\") ";
    const auto skipped = [](const std::string& extra) {
        return kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra))).skipped_for_clearance;
    };
    const auto none = skipped("");
    CHECK(skipped(keepout + outer + ")") > none);
    CHECK(skipped(keepout + outer + cutout + ")") == none);
    CHECK(skipped(part + keepout + outer + "))") > none);
    CHECK(skipped(part + keepout + outer + cutout + "))") == none);

    // A teardrop zone that KiCad did not fill yet counts as a teardrop only where it has copper.
    const std::string teardrop = "(zone (net \"SIG\") (layers \"F&B.Cu\") (name \"$teardrop_padvia$\")"
                                 " (uuid \"94000000-0000-4000-8000-000000000014\") ";
    const auto existing = [](const std::string& extra) {
        return kr::plan_teardrops(kr::read_kicad_pcb(make_synthetic_teardrop_board_v10(extra))).skipped_existing;
    };
    CHECK(existing("") == 0);
    CHECK(existing(teardrop + outer + ")") > 0);
    CHECK(existing(teardrop + outer + cutout + ")") == 0);
}

TEST_CASE("Decoupling round-2 regression: intermediate same-net PTH pad layer transition (Finding 6)",
          "[teardrops][decoupling][review]") {
    // +3V3 routes on F.Cu from U1:1 (10, 10) down 6 mm to intermediate connector PTH pad J1:1 (10, 16),
    // switches to B.Cu through J1:1 (NO via!), and continues 3 mm right + 6 mm up to B.Cu C1:1 (13, 10).
    // Euclidean distance = 3 mm, routed copper path through J1:1 barrel = 15 mm (> 10 mm limit)!
    const std::string raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\") (generator_version \"10.0\")\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(net 0 \"\") (net 1 \"GND\") (net 2 \"+3V3\")\n"
        "\t(footprint \"Pkg:QFN4\" (layer \"F.Cu\") (uuid \"95000000-0000-4000-8000-000000000001\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"95000000-0000-4000-8000-000000000002\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"+3V3\") (uuid \"95000000-0000-4000-8000-000000000003\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"95000000-0000-4000-8000-000000000004\"))\n"
        "\t\t(pad \"3\" smd rect (at 2 2) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"95000000-0000-4000-8000-000000000005\"))\n"
        "\t\t(pad \"4\" smd rect (at 2 0) (size 0.6 0.6) (layers \"F.Cu\") (net \"GND\") (uuid \"95000000-0000-4000-8000-000000000006\"))\n"
        "\t)\n"
        "\t(footprint \"Conn:PTH1\" (layer \"F.Cu\") (uuid \"95000000-0000-4000-8000-000000000010\") (at 10 16)\n"
        "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"95000000-0000-4000-8000-000000000011\"))\n"
        "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\" \"*.Mask\") (net \"+3V3\") (uuid \"95000000-0000-4000-8000-000000000012\"))\n"
        "\t)\n"
        "\t(footprint \"Cap:0402\" (layer \"B.Cu\") (uuid \"95000000-0000-4000-8000-000000000020\") (at 13 10)\n"
        "\t\t(property \"Reference\" \"C1\" (at 0 0 0) (layer \"B.SilkS\") (uuid \"95000000-0000-4000-8000-000000000021\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.6) (layers \"B.Cu\") (net \"+3V3\") (uuid \"95000000-0000-4000-8000-000000000022\"))\n"
        "\t\t(pad \"2\" smd rect (at 1 0) (size 0.6 0.6) (layers \"B.Cu\") (net \"GND\") (uuid \"95000000-0000-4000-8000-000000000023\"))\n"
        "\t)\n"
        "\t(segment (start 10 10) (end 10 16) (width 0.25) (layer \"F.Cu\") (net \"+3V3\") (uuid \"95000000-0000-4000-8000-000000000030\"))\n"
        "\t(segment (start 10 16) (end 13 16) (width 0.25) (layer \"B.Cu\") (net \"+3V3\") (uuid \"95000000-0000-4000-8000-000000000031\"))\n"
        "\t(segment (start 13 16) (end 13 10) (width 0.25) (layer \"B.Cu\") (net \"+3V3\") (uuid \"95000000-0000-4000-8000-000000000032\"))\n"
        ")\n";
    const auto rep = kr::audit_decoupling_proximity(kr::read_kicad_pcb(raw));
    REQUIRE_FALSE(rep.passed());
    REQUIRE(rep.findings.size() == 1);
    CHECK(rep.findings[0].distance_basis == "routed_copper");
    CHECK(rep.findings[0].nearest_cap_ref == "C1");
    REQUIRE(rep.findings[0].routed_distance_um.has_value());
    CHECK(*rep.findings[0].routed_distance_um == Approx(15000.0));
}

TEST_CASE("Teardrop option types and safe limits", "[862][teardrops]") {
    using namespace kr;
    for (const auto& spec : teardrop_parity_option_specs()) {
        CAPTURE(spec.plan_key);
        std::string value = spec.type.substr(0, spec.type.find('|'));
        if (spec.type == "number") value = spec.plan_key.ends_with("_um") ? "500" : "1";
        if (spec.type == "boolean") value = "false";
        if (spec.type == "integer") value = "5";
        if (spec.type == "string_list") value = "SIG;GND";
        if (spec.type == "box") value = "-100:0:10000:20000";
        CHECK_NOTHROW(parse_teardrop_options(spec.plan_key + "=" + value));
    }
    for (const auto* bad : {"bad", "bad=1", "style=wrong", "allow_on_high_speed=1", "width_mm=3x",
                            "region_bbox_um=0:1:2", "region_bbox_um=1:0:0:1", "curved_edge_steps=3.1",
                            "net_allowlist=A;", "net_allowlist=;B", "max_width_mm=-1", "min_clearance_um=1"})
        CHECK_THROWS_AS(parse_teardrop_options(bad), std::invalid_argument);
    const auto opt = parse_teardrop_options("style=SolidRegion,sizing=AbsoluteDimension,length_mm=50mil,"
                                             "width_mm=1.2mm,max_width_mm=0.7,max_length_mm=0.3,net_allowlist=SIG");
    const auto raw = make_synthetic_teardrop_board_v10();
    auto preview = preview_teardrops(raw, opt);
    REQUIRE(preview.added == 4);
    for (const auto& j : preview.junctions) {
        CHECK(j.length_um <= 300);
        CHECK(j.left_width_um <= 350);
    }
    auto blocked = parse_teardrop_options("operation=Update,min_width_mm=5,max_width_mm=6");
    auto unchanged = preview_teardrops(preview.after, blocked);
    CHECK(unchanged.after == preview.after);
    CHECK(unchanged.removed == 0);
    auto pcb = read_kicad_pcb(raw);
    KiCadEditSet protection;
    protection.upsert_properties.push_back(encode_protected_nets_property({{"clock", "line", {"SIG"}, {}}}));
    CHECK(preview_teardrops(pcb.write_with_edits(protection)).added == 0);
    DiffPairIntent pair;
    pair.name = "data";
    pair.net_p = "SIG";
    pair.net_n = "OTHER";
    protection.upsert_properties = {encode_pair_intent_property(pair)};
    CHECK(preview_teardrops(pcb.write_with_edits(protection)).added == 0);
    protection.upsert_properties = {{"hyperroute.length_matched_nets", "broken"}};
    CHECK_THROWS(preview_teardrops(pcb.write_with_edits(protection)));
}

TEST_CASE("The audit records each teardrop target and refusal", "[862][teardrops]") {
    using namespace kr;
    TeardropParityPreview preview;
    for (int i = 0; i <= static_cast<int>(TeardropParitySkipReason::ClearanceGraphicCopper); ++i) {
        TeardropParityJunction j{};
        j.target = static_cast<TeardropTarget>(i % 4);
        j.skip = static_cast<TeardropParitySkipReason>(i);
        preview.junctions.push_back(j);
    }
    const auto report = teardrop_report(preview, {});
    REQUIRE(report.skipped.size() == preview.junctions.size());
    CHECK(report.skipped_for_clearance == 8);
    CHECK(report.skipped_existing == 1);
    CHECK(std::string(teardrop_anchor_kind_name(report.skipped[2].anchor_kind)) == "tee");
    CHECK(std::string(teardrop_anchor_kind_name(report.skipped[3].anchor_kind)) == "width_change");
}

TEST_CASE("A job overrides project geometry and a local pad overrides the job", "[862][teardrops]") {
    using namespace kr;
    auto options = parse_teardrop_options("best_length_ratio=0.3,curved_edges=yes,curved_edge_steps=6");
    options.project_json = R"({"board":{"design_settings":{"teardrop_parameters":[
        {"td_target_name":"td_round_shape","td_length_ratio":0.1,"td_curve_segcount":0}]}}})";
    std::string raw = make_synthetic_teardrop_board_v10();
    auto planned = preview_teardrops(raw, options);
    REQUIRE(planned.added == 4);
    CHECK(planned.junctions.front().length_um == Approx(480));
    raw.insert(raw.find("(size 1.6 1.6)"), "(teardrops (best_length_ratio 0.2)) ");
    const auto local = preview_teardrops(raw, options);
    CHECK(local.junctions.front().length_um == Approx(320));
    KiCadDesignRules rules;
    rules.netclass_assignments = {{"SIG", {"Fast"}}};
    KiCadDruRule guard;
    guard.condition = "A.NetClass == 'Fast'";
    KiCadDruConstraint constraint;
    constraint.kind = "skew";
    guard.constraints.push_back(constraint);
    rules.custom_rules.push_back(guard);
    CHECK(preview_teardrops(raw, options, &rules).after == raw);
    rules.custom_rules.front().condition = "A.NetName == 'S*'";
    CHECK(preview_teardrops(raw, options, &rules).after == raw);
    rules.custom_rules.front().condition = "A.NetName == 'OTHER'";
    CHECK(preview_teardrops(raw, options, &rules).added == 4);
    auto malformed = preview_teardrops(raw, parse_teardrop_options("style=track")).after;
    const auto side = malformed.find("(segment ", raw.size() - 4);
    REQUIRE(side != std::string::npos);
    malformed.replace(malformed.find("(net \"SIG\")", side), 11, "(net \"GND\")");
    CHECK_THROWS(preview_teardrops(malformed, parse_teardrop_options("operation=remove")));
}
