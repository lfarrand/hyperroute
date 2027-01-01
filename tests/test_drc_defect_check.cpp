// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/board_audit.hpp"
#include "kr/drc_defect_check.hpp"
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace kr;
namespace fs = std::filesystem;

namespace {

std::string make_coupon_pcb(const std::string& extra_body = "",
                            const std::string& setup_block = "",
                            bool include_outline = true) {
    std::string out = "(kicad_pcb (version 20260206) (generator \"hyperroute\")\n";
    if (!setup_block.empty()) {
        out += "  (setup " + setup_block + ")\n";
    }
    out +=
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"A\")\n"
        "  (net 2 \"B\")\n"
        "  (net 3 \"C\")\n";
    if (include_outline) {
        out += "  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default)) "
               "(fill no) (layer \"Edge.Cuts\"))\n";
    }
    out +=
        "  (footprint \"Land\" (layer \"F.Cu\") (at 5 6) (property \"Reference\" \"J0\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) "
        "(layers \"*.Cu\" \"*.Mask\") (net 1 \"A\") (uuid \"p0\")))\n"
        "  (footprint \"Land\" (layer \"F.Cu\") (at 35 6) (property \"Reference\" \"J1\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) "
        "(layers \"*.Cu\" \"*.Mask\") (net 1 \"A\") (uuid \"p1\")))\n"
        "  (footprint \"Land\" (layer \"F.Cu\") (at 10 13) (property \"Reference\" \"J2\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) "
        "(layers \"*.Cu\" \"*.Mask\") (net 2 \"B\") (uuid \"p2\")))\n"
        "  (footprint \"Land\" (layer \"F.Cu\") (at 30 13) (property \"Reference\" \"J3\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) "
        "(layers \"*.Cu\" \"*.Mask\") (net 2 \"B\") (uuid \"p3\")))\n"
        "  (footprint \"Land\" (layer \"F.Cu\") (at 10 24) (property \"Reference\" \"J4\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) "
        "(layers \"*.Cu\" \"*.Mask\") (net 3 \"C\") (uuid \"p4\")))\n"
        "  (footprint \"Land\" (layer \"F.Cu\") (at 30 24) (property \"Reference\" \"J5\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) "
        "(layers \"*.Cu\" \"*.Mask\") (net 3 \"C\") (uuid \"p5\")))\n"
        "  (segment (start 5 6) (end 35 6) (width 0.5) (layer \"F.Cu\") (net 1) (uuid \"seg-a\"))\n"
        "  (segment (start 10 13) (end 30 13) (width 0.5) (layer \"F.Cu\") (net 2) (uuid \"seg-b\"))\n"
        "  (via (at 20 13) (size 1.2) (drill 0.5) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"via-b\"))\n"
        "  (segment (start 20 13) (end 24 13) (width 0.5) (layer \"B.Cu\") (net 2) (uuid \"seg-b-back\"))\n"
        "  (via (at 24 13) (size 1.2) (drill 0.5) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"via-b2\"))\n"
        "  (zone (net 3) (net_name \"C\") (layer \"B.Cu\") (uuid \"zone-c\")\n"
        "    (connect_pads (clearance 0.3))\n"
        "    (min_thickness 0.2)\n"
        "    (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.4))\n"
        "    (polygon (pts (xy 3 20) (xy 37 20) (xy 37 27) (xy 3 27)))\n"
        "    (filled_polygon (layer \"B.Cu\") (pts (xy 3 20) (xy 37 20) (xy 37 27) (xy 3 27))))\n";
    out += extra_body;
    out += ")\n";
    return out;
}

bool has_row(const std::vector<PhysicalDrcRow>& rows,
             const std::string& drc_type,
             const std::string& uuid_a,
             const std::string& uuid_b = "") {
    for (const auto& r : rows) {
        if (r.drc_type != drc_type) continue;
        bool found_a = uuid_a.empty();
        bool found_b = uuid_b.empty();
        for (const auto& it : r.items) {
            if (!uuid_a.empty() && it.uuid == uuid_a) found_a = true;
            if (!uuid_b.empty() && it.uuid == uuid_b) found_b = true;
        }
        if (found_a && found_b) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("board_audit detects short dangling stub off wide host track", "[drc_defect_check][board_audit]") {
    const std::string pcb_text =
        "(kicad_pcb (version 20260206) (generator \"hyperroute\")\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"A\")\n"
        "  (gr_rect (start 0 0) (end 40 20) (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n"
        "  (footprint \"Land\" (layer \"F.Cu\") (at 5 10) (property \"Reference\" \"J0\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) (layers \"*.Cu\" \"*.Mask\") (net 1 \"A\") (uuid \"p0\")))\n"
        "  (footprint \"Land\" (layer \"F.Cu\") (at 35 10) (property \"Reference\" \"J1\")\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) (layers \"*.Cu\" \"*.Mask\") (net 1 \"A\") (uuid \"p1\")))\n"
        "  (segment (start 5 10) (end 35 10) (width 0.6) (layer \"F.Cu\") (net 1) (uuid \"wide-host\"))\n"
        "  (segment (start 20 10) (end 20 10.35) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"short-stub\"))\n"
        "  (segment (start 5 10) (end 5.3 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"inside-pad\"))\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(pcb_text, UnknownBoardToken::Preserve);
    const HygieneAuditReport rep = audit_board_hygiene(pcb);
    bool found_stub = false;
    bool found_inside_pad = false;
    for (const auto& f : rep.findings) {
        if (f.kind != HygieneKind::OrphanStub) continue;
        if (f.element_uuid == "short-stub") found_stub = true;
        if (f.element_uuid == "inside-pad") found_inside_pad = true;
    }
    CHECK(found_stub);
    CHECK_FALSE(found_inside_pad);
}

TEST_CASE("board_audit flags netless floating via and tracks exact solder-mask bridges", "[drc_defect_check][board_audit]") {
    const std::string pcb_text =
        "(kicad_pcb (version 20260206) (generator \"hyperroute\")\n"
        "  (setup (solder_mask_min_width 0))\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"A\")\n"
        "  (net 2 \"B\")\n"
        "  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n"
        "  (segment (start 5 5) (end 10 5) (width 0.4) (layer \"F.Cu\") (net 0) (uuid \"netless-seg\"))\n"
        "  (via (at 7 5) (size 1.0) (drill 0.5) (layers \"F.Cu\" \"B.Cu\") (net 0) (uuid \"netless-via\"))\n"
        "  (footprint \"Jumper\" (layer \"B.Cu\") (at 20 8) (property \"Reference\" \"JP1\")\n"
        "    (attr allow_soldermask_bridges)\n"
        "    (fp_rect (start -1.2 0.7) (end 1.2 -0.7) (stroke (width 0) (type default)) (fill yes) (layer \"B.Mask\"))\n"
        "    (pad \"1\" smd roundrect (at -0.6 0) (size 0.8 1.0) (roundrect_rratio 0.25) (layers \"B.Cu\" \"B.Mask\") (net 1 \"A\") (solder_mask_margin 0.3) (uuid \"jp-1\"))\n"
        "    (pad \"2\" smd roundrect (at 0.6 0) (size 0.8 1.0) (roundrect_rratio 0.25) (layers \"B.Cu\" \"B.Mask\") (net 2 \"B\") (uuid \"jp-2\")))\n"
        "  (footprint \"U1\" (layer \"F.Cu\") (at 10 20) (property \"Reference\" \"U1\")\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\") (net 1 \"A\") (solder_mask_margin 0.25) (uuid \"u1-1\"))\n"
        "    (pad \"2\" smd rect (at 1.4 0) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\") (net 2 \"B\") (uuid \"u1-2\"))\n"
        "    (pad \"3\" smd rect (at 0 1.4) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\") (net 1 \"A\") (uuid \"u1-3\")))\n"
        "  (footprint \"U2\" (layer \"F.Cu\") (at 25 20) (property \"Reference\" \"U2\")\n"
        "    (fp_rect (start -1.0 -0.5) (end 2.5 0.5) (stroke (width 0) (type default)) (fill yes) (layer \"F.Mask\"))\n"
        "    (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Mask\") (net 1 \"A\") (uuid \"u2-1\"))\n"
        "    (pad \"2\" smd rect (at 1.6 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Mask\") (net 2 \"B\") (uuid \"u2-2\")))\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(pcb_text, UnknownBoardToken::Preserve);
    HygieneAuditOptions opt;
    opt.use_board_mask_min_width = true;
    opt.check_silkscreen_text_height = false;
    opt.check_silkscreen_line_width = false;
    opt.check_silkscreen_under_body = false;
    opt.check_silkscreen_reading_directions = false;
    const HygieneAuditReport rep = audit_board_hygiene(pcb, nullptr, opt);

    bool saw_netless_via = false;
    bool saw_jp_bridge = false;
    bool saw_u1_diff_bridge = false;
    bool saw_u1_same_bridge = false;
    bool saw_u2_graphic_bridge = false;
    for (const auto& f : rep.findings) {
        if (f.kind == HygieneKind::DanglingVia && f.element_uuid == "netless-via") saw_netless_via = true;
        if (f.kind == HygieneKind::SolderMaskHazard) {
            if (f.element_uuid == "jp-1" || f.element_uuid == "jp-2" || f.reference.starts_with("JP1:")) {
                saw_jp_bridge = true;
            }
            if ((f.element_uuid == "u1-1" && f.partner_uuid == "u1-2") ||
                (f.element_uuid == "u1-2" && f.partner_uuid == "u1-1")) {
                saw_u1_diff_bridge = true;
            }
            if ((f.element_uuid == "u1-1" && f.partner_uuid == "u1-3") ||
                (f.element_uuid == "u1-3" && f.partner_uuid == "u1-1")) {
                saw_u1_same_bridge = true;
            }
            if (f.reference.starts_with("U2:")) {
                saw_u2_graphic_bridge = true;
            }
        }
    }
    CHECK(saw_netless_via);
    CHECK_FALSE(saw_jp_bridge);
    CHECK_FALSE(saw_u1_diff_bridge);  // gap 0.4 mm - 0.25 mm = 0.15 mm > 0 mm min width
    CHECK_FALSE(saw_u1_same_bridge);  // same net never bridges
    CHECK(saw_u2_graphic_bridge);

    // Raising board_solder_mask_min_width_um to 200 um catches the 150 um dam between u1-1 and u1-2.
    opt.board_solder_mask_min_width_um = 200.0;
    const HygieneAuditReport rep_strict = audit_board_hygiene(pcb, nullptr, opt);
    bool caught_u1_strict = std::any_of(rep_strict.findings.begin(), rep_strict.findings.end(), [](const HygieneFinding& f) {
        return f.kind == HygieneKind::SolderMaskHazard &&
               ((f.element_uuid == "u1-1" && f.partner_uuid == "u1-2") ||
                (f.element_uuid == "u1-2" && f.partner_uuid == "u1-1"));
    });
    CHECK(caught_u1_strict);

    // Ignoring solder_mask_bridge suppresses all bridge hazards.
    opt.ignore_solder_mask_bridge = true;
    const HygieneAuditReport rep_ignored = audit_board_hygiene(pcb, nullptr, opt);
    CHECK(std::none_of(rep_ignored.findings.begin(), rep_ignored.findings.end(), [](const HygieneFinding& f) {
        return f.kind == HygieneKind::SolderMaskHazard;
    }));
}

TEST_CASE("check_board_physical_drc clean board passes with zone refill and verify_routes", "[drc_defect_check]") {
    const PhysicalDrcReport rep = check_board_physical_drc(make_coupon_pcb());
    CHECK(rep.ok);
    CHECK(rep.zones_refilled);
    CHECK(rep.verify_routes_ran);
    CHECK(rep.verify_routes_foreign_violations == 0);
    CHECK(rep.violations.empty());
    CHECK(rep.unconnected_items.empty());
}

TEST_CASE("check_board_physical_drc catches all seeded physical defect classes", "[drc_defect_check]") {
    SECTION("cut_track and padless_island emit unconnected_items") {
        std::string pcb = make_coupon_pcb(
            "  (segment (start 2 15) (end 3 15) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"island-a\"))\n");
        const auto pos = pcb.find("(end 35 6)");
        REQUIRE(pos != std::string::npos);
        pcb.replace(pos, 10, "(end 18 6)");
        const PhysicalDrcReport rep = check_board_physical_drc(pcb);
        CHECK(has_row(rep.unconnected_items, "unconnected_items", "seg-a", "p1"));
        CHECK(has_row(rep.unconnected_items, "unconnected_items", "island-a"));
        // Deduplication: island-a has two dangling ends but emits one track_dangling row.
        const auto dangling_count = std::count_if(rep.violations.begin(), rep.violations.end(), [](const PhysicalDrcRow& r) {
            return r.drc_type == "track_dangling" && !r.items.empty() && r.items[0].uuid == "island-a";
        });
        CHECK(dangling_count == 1);
    }

    SECTION("floating_via and dangling_stub emit via_dangling and track_dangling") {
        const std::string extra =
            "  (via (at 20 3) (size 1.0) (drill 0.5) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"float-v\"))\n"
            "  (segment (start 15 6) (end 15 8) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"stub-a\"))\n";
        const PhysicalDrcReport rep = check_board_physical_drc(make_coupon_pcb(extra));
        CHECK(has_row(rep.violations, "via_dangling", "float-v"));
        CHECK(has_row(rep.violations, "track_dangling", "stub-a"));
        CHECK(has_row(rep.unconnected_items, "unconnected_items", "float-v"));
    }

    SECTION("crossing_short, track_touch_short, pad_short, via_short, clearance, and zone_short") {
        const std::string extra =
            "  (segment (start 15 6) (end 15 15) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"cross-ab\"))\n"
            "  (segment (start 5 6) (end 10 13) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"pad-ab\"))\n"
            "  (segment (start 20 6) (end 20 13) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"via-ab\"))\n"
            "  (segment (start 10 13) (end 10 24) (width 0.25) (layer \"B.Cu\") (net 2) (uuid \"zone-bc\"))\n"
            "  (arc (start 26 24) (mid 27 25) (end 28 24) (width 0.25) (layer \"B.Cu\") (net 2) (uuid \"arc-bc\"))\n";
        const std::string dru = "(version 1)\n(rule \"wide-zone\" (constraint clearance (min 0.8mm)))\n";
        const PhysicalDrcReport rep = check_board_physical_drc(make_coupon_pcb(extra), std::nullopt, dru);
        CHECK(has_row(rep.violations, "tracks_crossing", "cross-ab", "seg-b"));
        CHECK(has_row(rep.violations, "shorting_items", "pad-ab", "p2"));
        CHECK(has_row(rep.violations, "shorting_items", "via-ab", "via-b"));
        CHECK(has_row(rep.violations, "shorting_items", "zone-bc", "p4"));
        CHECK(std::any_of(rep.violations.begin(), rep.violations.end(), [](const PhysicalDrcRow& r) {
            return r.source == "refilled_zone" &&
                   (has_row({r}, "clearance", "zone-c", "zone-bc") ||
                    has_row({r}, "clearance", "zone-c", "arc-bc"));
        }));
    }

    SECTION("verify_routes detects foreign short without arcs") {
        const std::string extra =
            "  (segment (start 15 6) (end 15 15) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"cross-ab\"))\n";
        const PhysicalDrcReport rep = check_board_physical_drc(make_coupon_pcb(extra));
        CHECK(rep.verify_routes_ran);
        CHECK(rep.verify_routes_foreign_violations > 0);
        CHECK(has_row(rep.violations, "tracks_crossing", "cross-ab", "seg-b"));
    }

    SECTION("board without outline still checks clearances and connectivity cleanly") {
        const std::string extra =
            "  (segment (start 15 6) (end 15 15) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"cross-ab\"))\n";
        const PhysicalDrcReport rep = check_board_physical_drc(make_coupon_pcb(extra, "", false));
        CHECK_FALSE(rep.verify_routes_ran);
        CHECK(has_row(rep.violations, "tracks_crossing", "cross-ab", "seg-b"));
    }
}

TEST_CASE("check_board_physical_drc_file loads project and dru companions and formats JSON", "[drc_defect_check]") {
    const fs::path dir = fs::temp_directory_path() / "kr_test_drc_defect_check";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path pcb_path = dir / "board.kicad_pcb";
    const fs::path pro_path = dir / "board.kicad_pro";
    const fs::path dru_path = dir / "board.kicad_dru";

    const std::string extra =
        "  (footprint \"U1\" (layer \"F.Cu\") (at 18 16) (property \"Reference\" \"U1\")\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\") (net 1 \"A\") (solder_mask_margin 0.2) (uuid \"m1\"))\n"
        "    (pad \"2\" smd rect (at 1.3 0) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\") (net 2 \"B\") (uuid \"m2\")))\n";
    {
        std::ofstream f(pcb_path, std::ios::binary);
        f << make_coupon_pcb(extra);
    }
    {
        std::ofstream f(pro_path, std::ios::binary);
        f << R"({"board":{"design_settings":{"rules":{"solder_mask_min_width":0.25},"rule_severities":{"solder_mask_bridge":"error"}}}})";
    }
    {
        std::ofstream f(dru_path, std::ios::binary);
        f << "(version 1)\n(rule \"wide\" (constraint clearance (min 0.4mm)))\n";
    }

    const PhysicalDrcReport rep = check_board_physical_drc_file(pcb_path.string());
    CHECK(has_row(rep.violations, "solder_mask_bridge", "m1", "m2"));

    // Verify JSON formatting including special characters, -0, and non-finite coordinates.
    PhysicalDrcReport synthetic = rep;
    synthetic.problems.push_back("quote\"slash\\nl\ncr\rtab\tctrl\x01");
    PhysicalDrcRow weird;
    weird.drc_type = "clearance";
    weird.severity = "error";
    weird.layer = "F.Cu";
    weird.source = "local_clearance";
    weird.detail = "edge";
    weird.items.push_back({"u0", "d0", -0.0, std::numeric_limits<double>::quiet_NaN()});
    synthetic.violations.push_back(std::move(weird));
    const std::string json = physical_drc_report_to_json(synthetic);
    CHECK(json.find("\"schema_version\":1") != std::string::npos);
    CHECK(json.find("\"coordinate_units\":\"mm\"") != std::string::npos);
    CHECK(json.find("\\\"slash\\\\nl\\ncr\\rtab\\tctrl\\u0001") != std::string::npos);
    CHECK(json.find("\"x\":0,\"y\":0") != std::string::npos);

    // Project rule_severities = ignore suppresses solder_mask_bridge.
    {
        std::ofstream f(pro_path, std::ios::binary);
        f << R"({"board":{"design_settings":{"rules":{"solder_mask_min_width":0.25},"rule_severities":{"solder_mask_bridge":"ignore"}}}})";
    }
    const PhysicalDrcReport rep_ignored = check_board_physical_drc_file(pcb_path.string());
    CHECK_FALSE(has_row(rep_ignored.violations, "solder_mask_bridge", "m1", "m2"));

    fs::remove_all(dir);
}
